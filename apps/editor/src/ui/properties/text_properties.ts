// Properties for text (the workspace design's Properties): with the page's caret in a
// paragraph, the style bar (style_bar.ts) names the paragraph's style, gives it another and
// counts the fields written on the paragraph itself. The sections are named for the task, in
// STYLE_SECTIONS' order: Character, Underline and strike, Scale and slant, OpenType and Language
// hold its text properties; Paragraph its alignment, direction, indents, leading and space; Keeps
// and breaks, Columns: span and split, Drop cap (an Enabled switch) and First line their fields;
// Hyphenation (Enabled is `hyphenate`) its limits and "Better spacing ↔ Fewer hyphens";
// Justification its ranges, optical margins, balance and at its foot "Better spacing ↔ Fewer
// lines"; Paragraph rules and box its fill, stroke, rules, corner, inset (whole or by side) and
// width; Baseline grid its alignment to the grid. Each is written on that paragraph (LANGUAGE §6).
// Character and Paragraph open first; the others open as the person last left them. In a list's
// item, List holds the list's marker, marker gap and numbering, written on the list
// (list_fields.ts). A field reading a shared value or written as
// an expression shows a link glyph and the value it gives; its menu replaces the expression with
// that value or shows it in Source, and committing a field reading a value asks whether to change
// the value for every reader (shared_links.ts). A field commits on Enter or leaving it (a choice
// when chosen), one Undo step each; a refusal shows under the field that failed. A section's
// count is how many of its fields the paragraph writes itself.
import { hooked, make, setHidden } from '../kit/dom';
import { type KitSection, panelSection } from '../kit/section';
import { STYLE_FIELDS, STYLE_SECTIONS } from '../../edits/style_fields';
import { DOCUMENT_STYLE } from '../../edits/styles';
import { INSET_SIDES } from '../../edits/stroke_parts';
import type { UiContext } from '../shell/context';
import { textBarred } from '../shell/text_fields_shown';
import { type Commit, committer, type Marked, type Refusal, refusal } from './field_commit';
import { listFields, showListKind } from './list_fields';
import { countedFields, showCounted } from './counted_fields';
import { boxSwitch, dropCapSwitch, hyphenationSwitch } from './enabled_fields';
import { ownFields } from './own_fields';
import {
    type Bound,
    type FieldActions,
    hyphenationFields,
    justificationFields,
    paragraphFields,
    showField,
} from './paragraph_fields';
import { type ParagraphFacts, type TextFacts, sameText, textFacts } from './paragraph_facts';
import { expressionAt, type LinkMark, linkMark } from './shared_links';
import { styleBar } from './style_bar';
import { composerField } from './composer_field';
import { swatchesOf } from './swatches';
import type { Swatch } from '../kit/colour_well';

interface TextProperties {
    readonly root: HTMLElement;
    destroy(): void;
}

/** The sections: the style fields' (one hook, keyed by title, and one refusal line hook), then
 * List and Numbering, which stand only in a list or a numbered element. */
const SECTIONS = [
    ...STYLE_SECTIONS.map((title) => ({
        title,
        hook: { test: 'paragraph.section' },
        line: { test: 'paragraph.error' },
    })),
    {
        title: 'List',
        hook: { test: 'paragraph.list' },
        line: { test: 'paragraph.list-error' },
    },
    {
        title: 'Numbering',
        hook: { test: 'paragraph.numbering' },
        line: { test: 'paragraph.numbering-error' },
    },
] as const;

/** The sections with an Enabled switch, and its hook. */
const SWITCHES: Readonly<Record<string, { test: string }>> = {
    'Drop cap': { test: 'paragraph.drop-cap' },
    'Paragraph rules and box': { test: 'paragraph.box' },
    Hyphenation: { test: 'paragraph.hyphenation' },
};

/** The sections open until the person closes them. */
const OPEN = new Set(['Character', 'Paragraph']);

const fieldNamed = (name: string) => STYLE_FIELDS.find((f) => f.name === name);
/** The section a field is in. */
const sectionFor = (name: string) =>
    name.startsWith('list.')
        ? 'List'
        : name.startsWith('counted.')
          ? 'Numbering'
          : (fieldNamed(name)?.section ?? 'Paragraph');

/** Commits and resets through the paragraph commands, for the paragraph shown; a refusal
 * shows on its section's line, keyed by the field that failed. A field reading a shared value
 * asks first, with its link's menu. */
function actionsFor(
    ui: UiContext,
    shown: () => ParagraphFacts | null,
    lineOf: (name: string) => Refusal,
    linkOf: (name: string) => LinkMark | undefined,
): FieldActions & { box(field: Marked, on: boolean): void } {
    const commit: Commit = committer(ui, 'paragraph');
    const run = (command: string, name: string, field: Marked, arg: object) => {
        const facts = shown();
        if (!facts) return;
        const line = lineOf(name);
        const error: Refusal = {
            ...line,
            show(marked, text) {
                line.element.dataset.testKey = name;
                line.show(marked, text);
            },
        };
        commit(field, command, { field: name, document: facts.document, ...arg }, error);
    };
    return {
        write(name, field, value) {
            const link = linkOf(name);
            const facts = shown();
            if (!link?.link() || !facts) return run('paragraph.set', name, field, { value });
            // The field shows its value again until the person chooses.
            const kept = field as Marked & { value?: string };
            if (kept.value !== undefined) kept.value = facts.values[name] ?? '';
            else (field.control as HTMLInputElement).value = facts.values[name] ?? '';
            link.ask(field.element, value);
        },
        reset: (name, field) => run('paragraph.reset', name, field, {}),
        editStyle: (style) => void ui.commands.run('style.edit', style),
        box: (field, on) => run('paragraph.box', 'stroke', field, { on }),
    };
}

/** Each field's link glyph, before its provenance mark: Change for All Readers writes the value's
 * definition, Use Fixed Value the field. */
function linkMarks(
    ui: UiContext,
    shown: () => ParagraphFacts | null,
    bound: readonly Bound[],
    lineOf: (name: string) => Refusal,
) {
    const marks = new Map<string, LinkMark>();
    const commit: Commit = committer(ui, 'paragraph');
    for (const b of bound) {
        const label = b.origin.getAttribute('aria-label')?.split(':')[0] ?? b.name;
        const line = lineOf(b.name);
        const at = expressionAt(ui, textFacts, b.name);
        const mark = linkMark(b.name, label, {
            all: (typed, value) =>
                commit(
                    b.field,
                    'value.set',
                    { value, expression: typed, document: shown()?.document ?? '' },
                    line,
                ),
            fixed: (typed) =>
                commit(
                    b.field,
                    'paragraph.set',
                    { field: b.name, value: typed, document: shown()?.document ?? '' },
                    line,
                ),
            replace: () =>
                commit(b.field, 'value.fix', { at, document: shown()?.document ?? '' }, line),
            source: () =>
                commit(
                    b.field,
                    'value.show-source',
                    { at, document: shown()?.document ?? '' },
                    line,
                ),
        });
        b.origin.before(mark.element);
        marks.set(b.name, mark);
    }
    return marks;
}

interface View {
    bound: Bound[];
    links: ReadonlyMap<string, LinkMark>;
    note: HTMLElement;
    sections: Map<string, KitSection>;
    dropCap: ReturnType<typeof dropCapSwitch>;
    box: ReturnType<typeof boxSwitch>;
}

/** What the document gives the paragraph: its own values, where the styles leave a field empty,
 * and the swatches a paint field offers. */
type Document = { inForce: Readonly<Record<string, string>>; swatches: Swatch[] };

function show(view: View, text: TextFacts, { inForce, swatches }: Document) {
    const facts = text.kind === 'ready' ? text.facts : null;
    view.note.textContent =
        text.kind === 'note'
            ? text.text
            : facts!.invalid
              ? "This paragraph's settings break a rule: set or reset a field to repair them, or edit the source."
              : '';
    view.note.hidden = !view.note.textContent;
    const own = new Map<string, number>();
    const why = textBarred(text);
    view.dropCap(facts, why);
    view.box(facts, why);
    for (const bound of view.bound) {
        bound.field.setDisabled(why);
        if (!facts) continue;
        const origin = facts.origins[bound.name];
        const section = sectionFor(bound.name);
        // The inset counts once, whole: its sides are its parts.
        if (origin?.origin === 'overridden' && !(bound.name in INSET_SIDES))
            own.set(section, (own.get(section) ?? 0) + 1);
        if (bound.name === 'first-line-style') firstLineChoices(bound, facts);
        bound.field.setSwatches?.(swatches);
        // Only a heading or a block takes it (LANGUAGE §4).
        if (bound.name === 'indent-after') bound.field.element.hidden = facts.indentAfter === null;
        // What no one writes holds as the language has it; an element's own look has no value here.
        const unset = origin?.origin === 'default' ? fieldNamed(bound.name)?.unset : undefined;
        showField(
            bound,
            facts.values[bound.name] ?? '',
            facts.mixed.has(bound.name),
            facts.effective[bound.name] ?? inForce[bound.name] ?? unset,
        );
        view.links.get(bound.name)?.set(facts.links[bound.name], facts.computed[bound.name]);
        // A list's fields have none outside a list.
        if (origin) bound.origin.set(origin);
    }
    for (const [title, section] of view.sections) section.setOverrides(own.get(title) ?? 0);
    // List stands only for a paragraph in a list.
    setHidden(view.sections.get('List')!, !facts?.list);
    if (facts?.list) showListKind(view.bound, facts.list.kind);
    // Numbering stands only for a paragraph in a numbered element.
    const numbering = view.sections.get('Numbering')!;
    setHidden(numbering, !facts?.counted);
    if (facts?.counted) showCounted(numbering, view.bound, facts.counted, facts.styles);
}

/** The first line's style offers the document's named styles, and the one written should no style
 * have that name. */
function firstLineChoices(bound: Bound, facts: ParagraphFacts) {
    const own = facts.values['first-line-style'] ?? '';
    const names = own && !facts.styles.includes(own) ? [...facts.styles, own] : facts.styles;
    bound.field.setChoices?.(names.map((n) => ({ value: n, label: n })));
}

/** A section's fields, by its title. */
function fieldsOf(title: string, act: FieldActions, bound: Bound[], section: KitSection) {
    switch (title) {
        case 'Paragraph':
            return [...paragraphFields(act, bound), ...ownFields(title, act, bound)];
        case 'Hyphenation':
            hyphenationSwitch(section, act, bound);
            return [...ownFields(title, act, bound), ...hyphenationFields(act, bound)];
        case 'Justification': {
            const { top, foot } = justificationFields(act, bound);
            return [...top, ...ownFields(title, act, bound), ...foot];
        }
        case 'List':
            return listFields(act, bound);
        case 'Numbering':
            return countedFields(act, bound);
        default:
            return ownFields(title, act, bound);
    }
}

/** The sections with their fields and refusal lines. */
function sectionsOf(actions: (lineOf: (name: string) => Refusal) => ReturnType<typeof actionsFor>) {
    const lines = new Map<string, Refusal>();
    const sections = new Map<string, KitSection>();
    const bound: Bound[] = [];
    const act = actions((name) => lines.get(sectionFor(name))!);
    for (const { title, hook, line } of SECTIONS) {
        lines.set(title, refusal(hooked(make('p'), line.test)));
        const enabled = SWITCHES[title];
        const section = panelSection({
            title,
            test: hook.test,
            expanded: OPEN.has(title),
            ...(enabled ? { enabled: false, enabledTest: enabled.test } : {}),
        });
        section.dataset.testKey = title;
        section.body.append(...fieldsOf(title, act, bound, section), lines.get(title)!.element);
        sections.set(title, section);
    }
    const dropCap = dropCapSwitch(sections.get('Drop cap')!, act, bound);
    const box = boxSwitch(sections.get('Paragraph rules and box')!, act.box);
    return { lines, sections, bound, dropCap, box };
}

/** `why` asks why the paragraph starts where it does, and shows the answer: both end Keeps and
 * breaks, whose settings it names. */
export function createTextProperties(
    ui: UiContext,
    why: readonly HTMLElement[] = [],
): TextProperties {
    const root = make('div', 'properties');
    root.dataset.test = 'properties.text';
    let facts: ParagraphFacts | null = null;
    const shown = () => facts;
    const note = make('p', 'properties__note');
    note.dataset.test = 'properties.text-state';
    note.setAttribute('role', 'status');
    const styleLine = make('p');
    styleLine.dataset.test = 'style-bar.error';
    const styleError = refusal(styleLine);
    const bar = styleBar(ui, shown, styleError);
    let links: ReadonlyMap<string, LinkMark> = new Map();
    const { lines, sections, bound, dropCap, box } = sectionsOf((lineOf) =>
        actionsFor(ui, shown, lineOf, (name) => links.get(name)),
    );
    links = linkMarks(ui, shown, bound, (name) => lines.get(sectionFor(name))!);
    // Composer stands above Justification's line penalty.
    const composer = composerField(ui, shown, () => lines.get('Justification')!);
    const justification = sections.get('Justification')!.body;
    justification.querySelector('[data-test-key="scoring.line-penalty"]')?.before(composer.element);
    const foot = make('div', 'properties__why');
    foot.append(...why);
    if (why.length) sections.get('Keeps and breaks')!.body.append(foot);
    root.append(bar.element, styleError.element, note, ...sections.values());
    const view = { bound, links, note, sections, dropCap, box };
    const unwatch = [
        ui.store.watch(
            textFacts,
            (next) => {
                facts = next.kind === 'ready' ? next.facts : null;
                root.dataset.revision = facts?.key ?? '';
                const barred = textBarred(next);
                bar.show(facts, barred);
                composer.show(facts, barred);
                // What the paragraph resolves to stands, muted, for a field nothing round it
                // writes; what the document writes where the publication gives none.
                const state = ui.store.get();
                const written = state.model.publishing?.written?.[DOCUMENT_STYLE];
                show(view, next, { inForce: written ?? {}, swatches: swatchesOf(state) });
            },
            sameText,
        ),
        // Another document's refusals are not this one's.
        ui.store.watch(
            (s) => s.session.document,
            () => {
                for (const b of bound) lines.get(sectionFor(b.name))!.clear(b.field);
                bar.clear();
            },
        ),
    ];
    return { root, destroy: () => unwatch.forEach((stop) => stop()) };
}
