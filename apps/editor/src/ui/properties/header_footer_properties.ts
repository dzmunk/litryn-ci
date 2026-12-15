// Properties' Header and footer section with nothing selected (LANGUAGE "Headers and footers"):
// the document's header and footer, or the current page's paginate's or page's own. A field holds
// the text between the braces; empty, the value is inherited, shown greyed as its placeholder.
// "Different first page" and "Different left and right pages" split the fields by page. Each
// field commits on Enter or leaving it, one Undo step; a refusal shows under the section.
import { make } from '../kit/dom';
import { type KitTextField, textField } from '../kit/field';
import { panelSection } from '../kit/section';
import { selectField } from '../kit/select_field';
import { switchControl } from '../kit/switch';
import type { UiContext } from '../shell/context';
import type { MarginSlot } from '../../protocol';
import { type Commit, committer, type Marked, refusal, showValue } from './field_commit';
import {
    type HeaderFooterFacts,
    type MarginField,
    type MarginOwner,
    headerFooterFacts,
    inherited,
    sameHeaderFooter,
} from './header_footer_facts';

const FIELDS: readonly MarginField[] = ['header', 'footer'];
/** The rows of a field: the value alone, or its keys by page. */
const ROWS = [
    { slot: 0, label: '' },
    { slot: 1, label: 'first page' },
    { slot: 2, label: 'left pages' },
    { slot: 3, label: 'right pages' },
    { slot: 4, label: 'other pages' },
] as const;

// Each field's hook, written whole for the app's hook map.
const HOOKS = {
    header: { test: 'header-footer.header' },
    footer: { test: 'header-footer.footer' },
};

const textOf = (slot: MarginSlot | undefined) => (slot && slot !== 'none' ? slot.text : '');

/** The slots a field writes when its rows are split as the switches say: first, sides. */
function split(value: MarginSlot[], first: boolean, sides: boolean): MarginSlot[] {
    const whole = value[0] ?? value[4] ?? value[3] ?? value[2] ?? null;
    if (!first && !sides) return [whole, null, null, null, null];
    const out: MarginSlot[] = [null, null, null, null, null];
    if (first) out[1] = value[1] ?? 'none';
    if (sides) {
        out[2] = value[2] ?? whole;
        out[3] = value[3] ?? whole;
    } else out[4] = whole ?? 'none';
    return out;
}

/** Which split an owner writes: by first page, by side, as a record of keys. */
function splitOf(now: MarginOwner) {
    const at = (name: MarginField) => now[name] ?? [];
    const keyed = FIELDS.some((name) => at(name)[0] === null && at(name).some((s) => s));
    return {
        onFirst: keyed && FIELDS.some((name) => at(name)[1] !== null),
        onSides: keyed && FIELDS.some((name) => at(name)[2] !== null || at(name)[3] !== null),
    };
}

/** Whether a slot's row shows under that split. */
function rowShown(slot: number, onFirst: boolean, onSides: boolean) {
    if (slot === 0) return !onFirst && !onSides;
    if (slot === 1) return onFirst;
    if (slot === 2 || slot === 3) return onSides;
    return onFirst && !onSides;
}

/** The section's state: the facts, the owner chosen, and its writer. */
type Section = {
    facts: HeaderFooterFacts | null;
    target: number;
    owner(): MarginOwner | null;
    own(name: MarginField): MarginSlot[];
    write(field: Marked, name: MarginField, slots: MarginSlot[]): void;
};

function sectionState(ui: UiContext, error: ReturnType<typeof refusal>): Section {
    const commit: Commit = committer(ui);
    const state: Section = {
        facts: null,
        target: 0,
        owner: () => state.facts?.owners[state.target] ?? null,
        own: (name) => state.owner()?.[name] ?? [null, null, null, null, null],
        write(field, name, slots) {
            const now = state.owner();
            if (now)
                commit(field, 'page.set-margin-text', { owner: now.id, field: name, slots }, error);
        },
    };
    return state;
}

/** A field's rows: the value alone, and its keys by page. */
function marginRows(state: Section) {
    return FIELDS.flatMap((name) =>
        ROWS.map(({ slot, label }) => {
            const field: KitTextField = textField({
                label: `${name === 'header' ? 'Header' : 'Footer'}${label ? `, ${label}` : ''}`,
                ...HOOKS[name],
                onCommit: (value) => {
                    const slots = [...state.own(name)];
                    slots[slot] = slot === 0 && !value ? null : value ? { text: value } : 'none';
                    state.write(field, name, slots);
                },
            });
            field.element.dataset.testKey = String(slot);
            return { name, slot, field };
        }),
    );
}

/** The switches split each field the owner writes, or else the value it inherits. */
function splitSwitches(state: Section) {
    const toggle = (onFirst: boolean, onSides: boolean) => {
        for (const name of FIELDS) {
            const now = state.own(name);
            const shown = inherited(state.facts?.owners ?? [], state.target, name, 0);
            const base: MarginSlot[] | null = now.some((slot) => slot !== null)
                ? now
                : shown
                  ? [{ text: shown }, null, null, null, null]
                  : null;
            if (base)
                state.write(
                    { element: first, control: first },
                    name,
                    split(base, onFirst, onSides),
                );
        }
    };
    const first = switchControl({
        label: 'Different first page',
        test: 'header-footer.first-page',
        onChange: (on) => toggle(on, sides.checked === true),
    });
    const sides = switchControl({
        label: 'Different left and right pages',
        test: 'header-footer.sides',
        onChange: (on) => toggle(first.checked === true, on),
    });
    return { first, sides };
}

/** The controls a section shows. */
type Controls = {
    section: HTMLElement;
    choose: ReturnType<typeof selectField>;
    first: ReturnType<typeof switchControl>;
    sides: ReturnType<typeof switchControl>;
    fields: ReturnType<typeof marginRows>;
};

/** Shows the owner chosen: its fields split as it writes them, each placeholder inherited. */
function showSection(state: Section, { section, choose, first, sides, fields }: Controls) {
    const owners = state.facts?.owners ?? [];
    state.target = Math.min(state.target, Math.max(owners.length - 1, 0));
    choose.control.replaceChildren(
        ...owners.map((o, i) =>
            Object.assign(make('option', undefined, o.name), { value: `${i}` }),
        ),
    );
    choose.control.value = String(state.target);
    const now = state.owner();
    section.hidden = !now;
    if (!now) return;
    const { onFirst, onSides } = splitOf(now);
    first.checked = onFirst;
    sides.checked = onSides;
    first.hidden = now.kind === 'page';
    sides.hidden = !state.facts?.sides;
    for (const { name, slot, field } of fields) {
        field.element.hidden = !rowShown(slot, onFirst, onSides);
        field.setDisabled(!now[name]);
        field.control.placeholder = inherited(owners, state.target, name, slot);
        showValue(field, textOf(now[name]?.[slot]));
    }
}

export function createHeaderFooterProperties(ui: UiContext) {
    const section = panelSection({ title: 'Header and footer', test: 'properties.header-footer' });
    const root = make('div', 'properties');
    root.append(section);
    const line = make('p');
    line.dataset.test = 'header-footer.error';
    const state = sectionState(ui, refusal(line));
    const choose = selectField({
        label: 'For',
        choices: [],
        test: 'header-footer.owner',
        onChange: (value) => {
            state.target = Number(value);
            show();
        },
    });
    const { first, sides } = splitSwitches(state);
    const fields = marginRows(state);
    section.body.append(choose.element, ...fields.map((f) => f.field.element), first, sides, line);
    const show = () => showSection(state, { section, choose, first, sides, fields });
    // Insert › Header or Footer: the document's field, once its value is read.
    let wanted: MarginField | null = null;
    const focus = () => {
        const row = fields.find((f) => f.name === wanted && !f.field.element.hidden);
        if (!row || row.field.control.disabled) return;
        wanted = null;
        row.field.control.focus();
    };
    const off = ui.events.on('edit-margin-text', (name) => {
        wanted = name;
        state.target = 0;
        show();
        focus();
    });
    const unwatch = ui.store.watch(
        headerFooterFacts,
        (next) => {
            state.facts = next;
            show();
            focus();
        },
        sameHeaderFooter,
    );
    return { root, destroy: () => (off(), unwatch()) };
}
