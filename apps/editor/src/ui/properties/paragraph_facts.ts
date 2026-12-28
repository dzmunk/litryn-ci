// The typography of the page's text selection as Properties for text shows it (LANGUAGE §6,
// TEXT_COMPOSITION "Source scopes and checked edits"): its paragraph style, and each paragraph
// field's value and where it comes from, read for the selection at the current revision and
// publication, and its text properties, paragraph fields and box options as written where they
// come from (paragraph_written.ts), and the options of the list round it (list_fields.ts). A
// field is written on the one paragraph the caret is in, a list's on that list.
import { nameableStyle, styleSource } from '../../edits/styles';
import { say } from '../../messages/say';
import type { EditorState, ParagraphReading } from '../../state/slices';
import type { WrittenOption } from '../../protocol';
import type { Origin } from '../kit/provenance';
import { type CompositionField, compositionValues } from './composition_facts';
import { type ListFacts, listFacts } from './list_fields';
import { type CountedFacts, countedFacts } from './counted_fields';
import { type Computed, type Link, linksOf } from './shared_links';
import { SEVERAL, selectedFields, writtenFields } from './paragraph_written';
import { styleName } from './frame_facts';

/** A field Properties writes on the caret's paragraph, by the name its intention takes. */
export type ParagraphField = Exclude<CompositionField, 'language'> | 'direction';

interface FieldOrigin {
    origin: Origin;
    /** Where the value lives: "the style Body", "this paragraph". */
    source: string;
}

export interface ParagraphFacts {
    /** The document, revision, publication and selection the values were read for. */
    key: string;
    document: string;
    revision: string;
    paragraphs: number;
    /** The paragraphs' style by name, '' for none, null when they differ. */
    style: string | null;
    /** The named styles a paragraph can take, in declaration order. */
    styles: readonly string[];
    /** Each field's value as its field spells it, by its name (a composition field's, or an
     * option's); '' where the paragraphs differ. */
    values: Record<string, string>;
    mixed: ReadonlySet<string>;
    origins: Record<string, FieldOrigin>;
    /** The fields the paragraph writes itself (its own scope's), each as written. */
    own: readonly WrittenOption[];
    /** The list round the paragraph, its fields among `values` and `origins`; null in none. */
    list: ListFacts | null;
    /** The numbered element round the paragraph, its fields among `values` and `origins`; null
     * in none. */
    counted: CountedFacts | null;
    /** The fields whose values as written read shared values, by name. */
    links: Readonly<Record<string, Link>>;
    /** Each field written as an expression, by name: the expression as written, where it
     * starts, and the value it gives, which Replace with Fixed Value writes. */
    computed: Readonly<Record<string, Computed>>;
    /** Its own scope's `indent-after` (LANGUAGE §4) as the publication resolved it; null where it
     * takes none (it is no heading or block). */
    indentAfter: boolean | null;
    /** What the text resolves to where nothing round it writes a field, by name, as the field
     * spells it; shown muted in an empty field. */
    effective: Readonly<Record<string, string>>;
    /** No switch where the box belongs to the table or the selection spans paragraphs. */
    boxPainted: boolean | undefined;
    /** What a text property set in the toolbar is for, as its tooltip says it: the words
     * selected, the text typed next at the page's caret, or the paragraph. */
    use: string;
    /** Why the fields cannot be written now, or ''. */
    blocked: string;
    /** The paragraph's settings break a rule; a field written or reset may repair them. */
    invalid: boolean;
}

/** What Properties for text shows: the settings, or why there are none. */
export type TextFacts = { kind: 'ready'; facts: ParagraphFacts } | { kind: 'note'; text: string };

const SUPPLIERS: Record<number, (style: string) => FieldOrigin> = {
    0: () => ({ origin: 'default', source: "the engine's default" }),
    1: () => ({ origin: 'inherited', source: 'the document' }),
    3: (style) => ({ origin: 'inherited', source: styleSource(style) }),
    4: () => ({ origin: 'overridden', source: 'this paragraph' }),
    5: () => ({ origin: 'inherited', source: 'an enclosing block' }),
};

/** The style a reading names, by its place among the graph's styles (1 the first). */
function namedStyles(state: EditorState) {
    const read = state.model.publishing;
    if (!read || read.key.document !== state.session.document) return [];
    return read.graph.styles.map((s) => s.id).filter(nameableStyle);
}

/** Each field written as an expression, by name, with the value it gives. */
function computedOf(
    { given }: ParagraphReading,
    starts: Readonly<Record<string, number>>,
    texts: Readonly<Record<string, string>>,
) {
    const computed: Record<string, Computed> = {};
    for (const [name, start] of Object.entries(starts)) {
        const value = given[start];
        if (value) computed[name] = { written: texts[name] ?? '', start, ...value };
    }
    return computed;
}

/** What the words selected, else the paragraphs, resolve to, by name, and the fields they differ
 * in: a text property is the words', the rest the paragraphs'. */
function resolvedOf({ text, effective, differ }: ParagraphReading) {
    const words = new Set([...(text?.mixed ?? []), ...Object.keys(text?.effective ?? {})]);
    const paragraphs = Object.entries(withDefaultLeading(effective));
    return {
        effective: {
            ...Object.fromEntries(paragraphs.filter(([name]) => !words.has(name))),
            ...text?.effective,
        },
        differ: [...(text?.mixed ?? []), ...differ.filter((name) => !words.has(name))],
    };
}

/** The leading in force where nothing writes one: the default 1.2em of the paragraph's own size
 * (LANGUAGE §4), in points, so the field shows it and its arrows step from it, never from 0. */
function withDefaultLeading(effective: ParagraphReading['effective']) {
    const size = effective?.['font-size'];
    if (!effective || effective.leading || !size?.endsWith('pt')) return effective ?? {};
    const points = Number(size.slice(0, -2));
    if (!Number.isFinite(points) || points <= 0) return effective;
    return { ...effective, leading: `${Math.round(points * 1.2 * 100) / 100}pt` };
}

/** The composition fields' values and where each comes from; '' and `differs` told for one the
 * paragraphs differ in. */
function compositionFacts(
    reading: ParagraphReading,
    style: string | null,
    differs: (field: string) => void,
) {
    const s = reading.state!;
    // The composer is its story's (LANGUAGE §6), read at the paragraph.
    const values = {
        ...compositionValues(s),
        direction: String(s.direction),
        composer: s.composer,
    } as Record<string, string>;
    const origins: Record<string, FieldOrigin> = {};
    const unread = { supplier: 0, mixed: false, mixedSupplier: false };
    for (const name of Object.keys(values)) {
        const field = reading.fields[name] ?? unread;
        if (field.mixed) {
            differs(name);
            values[name] = '';
        }
        origins[name] = field.mixedSupplier
            ? SEVERAL
            : (SUPPLIERS[field.supplier] ?? SUPPLIERS[0]!)(style ?? '');
    }
    return { values, origins };
}

/** The text properties, paragraph fields and box options as written: the paragraph's, and over
 * them those of the words selected. */
function writtenFacts(state: EditorState, reading: ParagraphReading, style: string | null) {
    const paragraph = writtenFields(state, reading, style);
    for (const name of reading.differ) paragraph.origins[name] = SEVERAL;
    return reading.text ? selectedFields(state, paragraph, reading.text) : paragraph;
}

function useOf({ caret, text, state }: ParagraphReading) {
    if (text && !text.empty) return say(caret ? 'text.for-typed' : 'text.for-words');
    return say(state!.paragraphs === 1 ? 'text.for-paragraph' : 'text.for-paragraphs');
}

function facts(state: EditorState, reading: ParagraphReading): ParagraphFacts {
    const s = reading.state!;
    const style = styleName(state, reading);
    const resolved = resolvedOf(reading);
    const mixed = new Set<string>(resolved.differ);
    const { values, origins } = compositionFacts(reading, style, (name) => mixed.add(name));
    const written = writtenFacts(state, reading, style);
    const after = reading.scopes[0]?.own ? (reading.scopes[0].after ?? null) : null;
    const list = listFacts(reading.list);
    const counted = countedFacts(reading.counted, reading.kinds.level);
    const texts = { ...written.written, ...list?.written, ...counted?.written };
    const starts = { ...written.starts, ...list?.starts, ...counted?.starts };
    const computed = computedOf(reading, starts, texts);
    return {
        key: [reading.document, reading.revision, reading.publication, ...reading.target].join(':'),
        document: reading.document,
        revision: reading.revision,
        paragraphs: s.paragraphs,
        style,
        styles: namedStyles(state),
        // A field written as an expression shows the value it gives.
        values: {
            ...values,
            ...written.values,
            ...(after === null ? {} : { 'indent-after': String(after) }),
            ...list?.values,
            ...counted?.values,
            ...Object.fromEntries(Object.entries(computed).map(([n, c]) => [n, c.value])),
        },
        mixed,
        origins: { ...origins, ...written.origins, ...list?.origins, ...counted?.origins },
        own: reading.scopes[0]?.own ? reading.scopes[0].fields : [],
        list,
        counted,
        indentAfter: after,
        links: linksOf(state, texts),
        computed,
        effective: resolved.effective,
        boxPainted: reading.scopes[0]?.cell || s.paragraphs !== 1 ? undefined : reading.boxPainted,
        use: useOf(reading),
        // A field acts on every paragraph selected; the style bar's actions on one alone.
        blocked: '',
        invalid: !!s.outcome,
    };
}

/** The text selection's settings as last read, the page's or Source's, or what to say instead. At
 * the page's caret the text properties are the paragraph's, or those of the text `typed` next. */
export function textFacts(state: EditorState, typed = false): TextFacts {
    const subject = state.selection.subject;
    // The last reading stands while the next is read: typing never empties or blinks the fields.
    const reading = state.model.paragraph;
    const inSource = reading?.target[0] === 'source';
    if (subject.kind !== 'text' || (!subject.page && reading && !inSource))
        return { kind: 'note', text: say('properties.caret-for-settings') };
    // While the first reading comes the fields stand empty: the status bar shows the update.
    if (!reading || reading.document !== state.session.document) return { kind: 'note', text: '' };
    if (!reading.state) return { kind: 'note', text: reading.refused };
    const shown = reading.caret && !typed ? { ...reading, text: null } : reading;
    return { kind: 'ready', facts: facts(state, shown) };
}

export const sameText = (a: TextFacts, b: TextFacts) =>
    a.kind === 'note' || b.kind === 'note'
        ? a.kind === b.kind && (a as { text: string }).text === (b as { text: string }).text
        : a.facts.key === b.facts.key &&
          a.facts.style === b.facts.style &&
          a.facts.boxPainted === b.facts.boxPainted &&
          a.facts.list?.kind === b.facts.list?.kind &&
          a.facts.counted?.of === b.facts.counted?.of &&
          a.facts.counted?.number === b.facts.counted?.number &&
          JSON.stringify([a.facts.links, a.facts.computed, a.facts.effective]) ===
              JSON.stringify([b.facts.links, b.facts.computed, b.facts.effective]) &&
          JSON.stringify(a.facts.own) === JSON.stringify(b.facts.own) &&
          JSON.stringify([a.facts.values, a.facts.origins]) ===
              JSON.stringify([b.facts.values, b.facts.origins]) &&
          a.facts.styles.join('\n') === b.facts.styles.join('\n');
