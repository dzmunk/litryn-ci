// Properties for text (the workspace design's Properties): with the page's caret in a
// paragraph, the style bar (style_bar.ts) names the paragraph's style, gives it another and
// counts the fields written on the paragraph itself; Character holds its text properties,
// Paragraph its alignment, direction, leading, space, indents, drop cap and split, Keeps and
// breaks its breaks and keeps, Composition its hyphenation, ranges, optical margins and
// penalties, and Paragraph box its fill, stroke, rules, corner, inset and width, each written on
// that paragraph (LANGUAGE §6); in a list's item, List holds the list's marker, marker gap and
// numbering, written on the list (list_fields.ts). A field reading a shared value or written as
// an expression shows a link glyph and the value it gives; its menu replaces the expression with
// that value or shows it in Source, and committing a field reading a value asks whether to change
// the value for every reader (shared_links.ts). A field commits on Enter or leaving it (a choice
// when chosen), one Undo step each; a refusal shows under the field that failed. A section's
// count is how many of its fields the paragraph writes itself.
import { hooked, make } from '../kit/dom';
import { keepOptions } from '../kit/steady';
import { type KitSection, panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { type Commit, committer, type Marked, type Refusal, refusal } from './field_commit';
import { listFields, showListKind } from './list_fields';
import { countedFields, showCounted } from './counted_fields';
import { ownFields, sectionOf } from './own_fields';
import {
    type Bound,
    type FieldActions,
    compositionFields,
    paragraphFields,
    showField,
} from './paragraph_fields';
import { type ParagraphFacts, type TextFacts, sameText, textFacts } from './paragraph_facts';
import { type LinkMark, linkMark } from './shared_links';
import { styleBar } from './style_bar';

interface TextProperties {
    readonly root: HTMLElement;
    destroy(): void;
}

/** The sections, each with its hook and its refusal line's. */
const SECTIONS = [
    {
        title: 'Character',
        hook: { test: 'paragraph.character' },
        line: { test: 'paragraph.character-error' },
    },
    {
        title: 'Paragraph',
        hook: { test: 'paragraph.section' },
        line: { test: 'paragraph.error' },
    },
    {
        title: 'Keeps and breaks',
        hook: { test: 'paragraph.keeps' },
        line: { test: 'paragraph.keeps-error' },
    },
    {
        title: 'Composition',
        hook: { test: 'paragraph.composition' },
        line: { test: 'paragraph.composition-error' },
    },
    {
        title: 'Paragraph box',
        hook: { test: 'paragraph.box' },
        line: { test: 'paragraph.box-error' },
    },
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

/** The section a field is in. */
const sectionFor = (name: string) =>
    name.startsWith('list.')
        ? 'List'
        : name.startsWith('counted.')
          ? 'Numbering'
          : (sectionOf(name) ??
            (name === 'align' || name === 'direction' ? 'Paragraph' : 'Composition'));

/** Commits and resets through the paragraph commands, for the paragraph shown; a refusal
 * shows on its section's line, keyed by the field that failed. A field reading a shared value
 * asks first, with its link's menu. */
function actionsFor(
    ui: UiContext,
    shown: () => ParagraphFacts | null,
    lineOf: (name: string) => Refusal,
    linkOf: (name: string) => LinkMark | undefined,
): FieldActions {
    const commit: Commit = committer(ui);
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
    const commit: Commit = committer(ui);
    for (const b of bound) {
        const label = b.origin.getAttribute('aria-label')?.split(':')[0] ?? b.name;
        const line = lineOf(b.name);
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
            replace: (computed) =>
                commit(
                    b.field,
                    'value.fix',
                    { start: computed.start, document: shown()?.document ?? '' },
                    line,
                ),
            source: (computed) =>
                commit(
                    b.field,
                    'value.show-source',
                    { from: computed.from, to: computed.to, document: shown()?.document ?? '' },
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
}

function show(view: View, text: TextFacts) {
    const facts = text.kind === 'ready' ? text.facts : null;
    view.note.textContent =
        text.kind === 'note'
            ? text.text
            : facts!.invalid
              ? "This paragraph's settings break a rule: set or reset a field to repair them, or edit the source."
              : facts!.blocked;
    view.note.hidden = !view.note.textContent;
    const own = new Map<string, number>();
    for (const bound of view.bound) {
        bound.field.setDisabled(!facts || !!facts.blocked);
        if (!facts) continue;
        if (bound.name === 'first-line-style') firstLineChoices(bound, facts);
        // Only a heading or a block takes it (LANGUAGE §4).
        if (bound.name === 'indent-after') bound.field.element.hidden = facts.indentAfter === null;
        showField(bound, facts.values[bound.name] ?? '', facts.mixed.has(bound.name));
        view.links.get(bound.name)?.set(facts.links[bound.name], facts.computed[bound.name]);
        // A list's fields have none outside a list.
        const origin = facts.origins[bound.name];
        if (!origin) continue;
        bound.origin.set(origin.origin, origin.source);
        const section = sectionFor(bound.name);
        own.set(section, (own.get(section) ?? 0) + (origin.origin === 'overridden' ? 1 : 0));
    }
    for (const [title, section] of view.sections) section.setOverrides(own.get(title) ?? 0);
    // List stands only for a paragraph in a list.
    view.sections.get('List')!.hidden = !facts?.list;
    if (facts?.list) showListKind(view.bound, facts.list.kind);
    // Numbering stands only for a paragraph in a numbered element.
    const numbering = view.sections.get('Numbering')!;
    numbering.hidden = !facts?.counted;
    if (facts?.counted) showCounted(numbering, view.bound, facts.counted, facts.styles);
}

/** The first line's style offers the document's named styles (and the one written, should no
 * style have that name); its empty choice stands only while nothing writes one. */
function firstLineChoices(bound: Bound, facts: ParagraphFacts) {
    const own = facts.values['first-line-style'] ?? '';
    const names = own && !facts.styles.includes(own) ? [...facts.styles, own] : facts.styles;
    const select = bound.field.control as HTMLSelectElement;
    keepOptions(select, [['', ''], ...names.map((n) => [n, n] as const)]);
    select.options[0]!.disabled = true;
}

/** The sections with their fields and refusal lines. */
function sectionsOf(actions: (lineOf: (name: string) => Refusal) => FieldActions) {
    const lines = new Map<string, Refusal>();
    const sections = new Map<string, KitSection>();
    const bound: Bound[] = [];
    const act = actions((name) => lines.get(sectionFor(name))!);
    for (const { title, hook, line } of SECTIONS) {
        lines.set(title, refusal(hooked(make('p'), line.test)));
        const section = panelSection({ title, test: hook.test });
        const fields =
            title === 'Paragraph'
                ? [...paragraphFields(act, bound), ...ownFields(title, act, bound)]
                : title === 'Composition'
                  ? [...compositionFields(act, bound), ...ownFields(title, act, bound)]
                  : title === 'List'
                    ? listFields(act, bound)
                    : title === 'Numbering'
                      ? countedFields(act, bound)
                      : ownFields(title, act, bound);
        section.body.append(...fields, lines.get(title)!.element);
        sections.set(title, section);
    }
    return { lines, sections, bound };
}

export function createTextProperties(ui: UiContext): TextProperties {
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
    const { lines, sections, bound } = sectionsOf((lineOf) =>
        actionsFor(ui, shown, lineOf, (name) => links.get(name)),
    );
    links = linkMarks(ui, shown, bound, (name) => lines.get(sectionFor(name))!);
    root.append(bar.element, styleError.element, note, ...sections.values());
    const view = { bound, links, note, sections };
    const unwatch = [
        ui.store.watch(
            textFacts,
            (next) => {
                facts = next.kind === 'ready' ? next.facts : null;
                root.dataset.revision = facts?.key ?? '';
                bar.show(facts);
                show(view, next);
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
