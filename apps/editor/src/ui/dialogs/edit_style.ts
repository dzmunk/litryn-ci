// The Edit Style dialog (the workspace design's Edit Style…): one named style's own options by
// section, in STYLE_SECTIONS' order (Character to Baseline grid), each with a
// mark saying where its value comes from. A field commits on Enter or leaving it (a choice when
// chosen), one Undo step each, and every paragraph and story naming the style follows; Reset in
// the mark's menu removes the style's own value, so its base style's applies again. A field whose
// value as written reads a shared value or computes has the link glyph Properties for text has
// (shared_links.ts): it shows the value given, and a commit there asks what the typed value
// changes, Change for All Readers or Use Fixed Value (written on this style). Document, the first
// entry, is `\document`'s own options (LANGUAGE §6), the style every other builds on; it has the
// fields of those `\document` takes.
import { say } from '../../messages/say';
import type { ReleaseLanguage } from '../../edits/languages';
import { languageList } from '../properties/language_list';
import { commandOptions } from '../../edits/command_options';
import { emptyText, STYLE_FIELDS, STYLE_SECTIONS, type StyleField } from '../../edits/style_fields';
import { DOCUMENT_STYLE } from '../../edits/styles';
import { dialog } from '../kit/dialog';
import { checkField } from '../kit/check_field';
import { make, uid } from '../kit/dom';
import { type KitField, showRead, textField } from '../kit/field';
import { type KitProvenance, provenance } from '../kit/provenance';
import { panelSection } from '../kit/section';
import type { KitChoice } from '../kit/dropdown';
import { type KitSelectField, selectField } from '../kit/select_field';
import type { UiContext } from '../shell/context';
import {
    committer,
    type Marked,
    type Refusal,
    refusal,
    showValue,
} from '../properties/field_commit';
import { expressionAt, type LinkMark, linkMark } from '../properties/shared_links';
import { amountsField } from '../properties/protrusion_amounts';
import { type InsetSides, insetSides } from '../properties/inset_sides';
import { type StyleFacts, type StyleView, sameStyleView, styleView } from './style_facts';

type Field = KitField<HTMLInputElement | KitChoice> & {
    value?: string;
    setChoices?: KitSelectField['setChoices'];
    setInForce?: KitSelectField['setInForce'];
};
interface Bound {
    readonly spec: StyleField;
    readonly field: Field;
    readonly origin: KitProvenance;
    readonly link: LinkMark;
}
type Act = (
    command: 'style.set' | 'style.reset' | 'value.set' | 'value.fix' | 'value.show-source',
    spec: StyleField,
    field: Marked,
    arg?: Record<string, string>,
) => void;

/** A field's link glyph: its choices run through `act` as Properties' do, on this style. */
function linkFor(spec: StyleField, field: Field, act: Act) {
    return linkMark(spec.name, spec.label, {
        all: (typed, value) => act('value.set', spec, field, { value, expression: typed }),
        fixed: (typed) => act('style.set', spec, field, { value: typed }),
        replace: () => act('value.fix', spec, field),
        source: () => act('value.show-source', spec, field),
    });
}

/** A field's control: a choice when chosen, any other when committed. */
function control(spec: StyleField, commit: (value: string) => void): Field {
    if (spec.kind === 'check')
        return checkField({ label: spec.label, test: 'edit-style.field', onChange: commit });
    if (spec.kind === 'amounts')
        return amountsField({ label: spec.label, test: 'edit-style.field', onCommit: commit });
    if (spec.choices)
        return selectField({
            label: spec.label,
            test: 'edit-style.field',
            choices: [...spec.choices],
            placeholder: emptyText(spec),
            onChange: commit,
        });
    return textField({
        label: spec.label,
        test: 'edit-style.field',
        placeholder: emptyText(spec),
        onCommit: commit,
    });
}

/** Every field with its mark, appended to its section's body; Language offers the release's
 * languages (edits/languages.ts). */
function bindFields(
    sections: Map<string, HTMLElement>,
    act: Act,
    languages: () => readonly ReleaseLanguage[],
    shown: () => StyleFacts | null,
    sides: InsetSides,
    edit: (style: string) => void,
): Bound[] {
    return STYLE_FIELDS.map((spec) => {
        // A field reading a value writes nothing at once: it shows its value again, and its
        // glyph asks what the typed value changes.
        const field: Field = control(spec, (value) => {
            if (!link.link()) return act('style.set', spec, field, { value });
            const given = shown()?.values[spec.name] ?? '';
            if (field.value !== undefined) field.value = given;
            else field.control.value = given;
            link.ask(field.element, value);
        });
        const link = linkFor(spec, field, act);
        field.element.dataset.testKey = spec.name;
        field.row.append(link.element);
        const origin = provenance(field, {
            label: spec.label,
            test: 'edit-style.origin',
            from: { origin: 'default', source: "the document's or the engine's" },
            onEdit: edit,
            resetTest: 'edit-style.reset',
            onReset: () => act('style.reset', spec, field),
        });
        origin.dataset.testKey = spec.name;
        if (spec.name === 'font-family' || spec.name === 'math-font') {
            const list = make('datalist');
            list.id = uid('families');
            if (spec.name === 'font-family') list.dataset.test = 'typography.font-families';
            else list.dataset.test = 'edit-style.maths-families';
            field.control.setAttribute('list', list.id);
            field.row.append(list);
        }
        if (spec.name === 'language') field.row.append(languageList(field.control, languages));
        sections.get(spec.section)!.append(field.element);
        sides.add(spec.name, field);
        return { spec, field, origin, link };
    });
}

/** Whether the style has the field: `\document` takes the options that inherit (LANGUAGE "The
 * document style"), any other style every one. */
const has = (style: string, { name }: StyleField) =>
    style !== DOCUMENT_STYLE || commandOptions.document!.includes(name.split('.')[0]!);

/** Whether the style has a field of the section. */
const shows = (style: string, section: string | undefined) =>
    STYLE_FIELDS.some((spec) => spec.section === section && has(style, spec));

/** Shows one field's value and mark; a field being edited keeps its text. */
function showBound(bound: Bound, facts: StyleFacts | null, style: string, sides: InsetSides) {
    const { field, spec } = bound;
    // The inset shows the side chosen.
    field.element.hidden = !has(style, spec) || sides.hides(spec.name);
    field.setDisabled(facts ? facts.blocked : say('properties.reading'));
    if (!facts) return bound.link.set(undefined);
    if (spec.name === 'first-line-style') {
        const names = [
            { value: '', label: 'None' },
            ...facts.named.map((n) => ({ value: n, label: n })),
        ];
        field.setChoices?.(names);
    }
    const list = field.control instanceof HTMLInputElement ? field.control.list : null;
    if (list) {
        const families = spec.name === 'math-font' ? facts.maths : facts.families;
        const now = [...list.options].map((o) => o.value).join('\n');
        if (now !== families.join('\n'))
            list.replaceChildren(
                ...families.map((family) => {
                    const option = make('option');
                    option.value = family;
                    return option;
                }),
            );
    }
    const external = facts.external[spec.name];
    if (field.control instanceof HTMLInputElement && field.control.type === 'text')
        field.control.placeholder = external ?? emptyText(spec) ?? '';
    else field.setInForce?.(external ?? '');
    const value = facts.values[spec.name] ?? '';
    if (field.value !== undefined) showValue(field as Field & { value: string }, value);
    // A checkbox holds no typing in progress: it shows the value read even while focused.
    else if (
        document.activeElement !== field.control ||
        (field.control instanceof HTMLInputElement && field.control.type === 'checkbox')
    )
        showRead(field.control, () => void (field.control.value = value));
    bound.origin.set(facts.origins[spec.name]!);
    bound.link.set(facts.links[spec.name], facts.computed[spec.name]);
}

/** The style chooser at the dialog's head: choosing one shows it. */
function styleChooser(edit: (style: string) => void) {
    const field = selectField({
        label: 'Style',
        test: 'edit-style.style',
        choices: [],
        onChange: edit,
    });
    const show = (styles: readonly { id: string; label: string }[], style: string) => {
        const select = field.control;
        // New choices are shown with the style chosen again, even while focused.
        const replaced = field.setChoices(styles.map((s) => ({ value: s.id, label: s.label })));
        if (replaced || document.activeElement !== select) select.value = style;
    };
    return { element: field.element, show };
}

/** Runs each committed field's command for the style shown, its refusal on its section's line. */
function actions(ui: UiContext, shown: () => StyleFacts | null, lines: Map<string, Refusal>): Act {
    const commit = committer(ui, 'style');
    return (command, spec, field, given) => {
        const facts = shown();
        if (!facts) return;
        const line = lines.get(spec.section)!;
        const error: Refusal = {
            ...line,
            show(marked, text) {
                line.element.dataset.testKey = spec.name;
                line.show(marked, text);
            },
        };
        const arg = command.startsWith('value.')
            ? { document: facts.document, at: expressionAt(ui, styleView, spec.name) }
            : { style: facts.style, field: spec.name, document: facts.document };
        commit(field, command, { ...arg, ...given }, error);
    };
}

function sectionsOf() {
    const sections = new Map<string, HTMLElement>();
    const lines = new Map<string, Refusal>();
    const elements = STYLE_SECTIONS.map((title) => {
        const section = panelSection({ title, test: 'edit-style.section' });
        section.dataset.testKey = title;
        const line = make('p');
        line.dataset.test = 'edit-style.error';
        const error = refusal(line);
        section.body.append(error.element);
        sections.set(title, section.body);
        lines.set(title, error);
        return section;
    });
    return { sections, lines, elements };
}

interface EditStyle {
    readonly root: HTMLDialogElement;
    destroy(): void;
}

export function createEditStyle(ui: UiContext): EditStyle {
    let facts: StyleFacts | null = null;
    const { sections, lines, elements } = sectionsOf();
    const sides = insetSides({ test: 'edit-style.inset-side' });
    const edit = (style: string) => void ui.commands.run('style.edit', style);
    const bound = bindFields(
        sections,
        actions(ui, () => facts, lines),
        () => ui.store.get().session.languages,
        () => facts,
        sides,
        edit,
    );
    for (const [title, body] of sections) body.append(lines.get(title)!.element);
    const chooser = styleChooser(edit);
    const note = make('p', 'properties__note');
    note.dataset.test = 'edit-style.state';
    note.setAttribute('role', 'status');
    const body = make('div', 'properties');
    body.append(chooser.element, note, ...elements);
    const frame = dialog({
        title: 'Edit Style',
        test: 'edit-style.dialog',
        closeTest: 'edit-style.close',
        body: [body],
        // The close event is a task of its own: one that arrives after the dialog opened again
        // (on another style) leaves it open.
        onClose: () => {
            if (!frame.element.open && ui.store.get().workspace.editingStyle)
                void ui.commands.run('style.close-editor');
        },
    });
    const show = (view: StyleView) => {
        facts = view.kind === 'ready' ? view.facts : null;
        frame.element.dataset.revision = facts?.key ?? '';
        note.textContent = view.kind === 'note' ? view.text : view.facts.blocked;
        note.hidden = !note.textContent;
        const style = ui.store.get().workspace.editingStyle;
        chooser.show(
            facts?.styles ?? [{ id: style, label: style === DOCUMENT_STYLE ? 'Document' : style }],
            style,
        );
        for (const section of elements) section.hidden = !shows(style, section.dataset.testKey);
        for (const b of bound) showBound(b, facts, style, sides);
    };
    const unwatch = [
        ui.store.watch(styleView, show, sameStyleView),
        ui.store.watch(
            (s) => s.workspace.editingStyle,
            (style) => {
                for (const b of bound) lines.get(b.spec.section)!.clear(b.field);
                if (style) frame.open();
                else frame.close();
            },
        ),
    ];
    show(styleView(ui.store.get()));
    if (ui.store.get().workspace.editingStyle) frame.open();
    return { root: frame.element, destroy: () => unwatch.forEach((stop) => stop()) };
}
