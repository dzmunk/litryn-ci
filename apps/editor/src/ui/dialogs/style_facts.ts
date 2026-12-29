// A named style as the Edit Style dialog shows it (LANGUAGE §6): each option's value and where
// it comes from (written in this style, from a base style, from the document, or the default),
// read at the current revision. A library's style is shown, not written. An option written as an
// expression shows the value it gives, and what it reads, as Properties for text shows one.
import { offeredFamilies, type CatalogueFamily } from '../../edits/fonts';
import { STYLE_FIELDS, type StyleField } from '../../edits/style_fields';
import {
    DOCUMENT_STYLE,
    fromStyle,
    libraryOf,
    nameableStyle,
    styleLabel,
} from '../../edits/styles';
import { boxPart, isBoxPart } from '../../edits/stroke_parts';
import { say } from '../../messages/say';
import type { CompositionState, PublishingState } from '../../protocol';
import type { EditorState, StyleReading } from '../../state/slices';
import type { ValueOrigin } from '../kit/provenance';
import { compositionValues } from '../properties/composition_facts';
import { type Computed, type Link, linksOf } from '../properties/shared_links';

export interface StyleFacts {
    /** The document, revision and style the values were read for. */
    key: string;
    document: string;
    revision: string;
    libraryGeneration?: number;
    style: string;
    /** The styles the dialog can show, in declaration order, with their labels. */
    styles: readonly { id: string; label: string }[];
    /** The named styles, which a first line can take. */
    named: readonly string[];
    /** The families a font can be chosen from: those the document declares, else the host's
     * bundled one. */
    families: readonly string[];
    /** The families a maths font can be chosen from: those with an OpenType MATH table. */
    maths: readonly string[];
    /** Why its options cannot be written here, or ''. */
    blocked: string;
    values: Record<string, string>;
    origins: Record<string, ValueOrigin>;
    /** Where to read a field set in another file. */
    external: Record<string, string>;
    /** The shared values each field's value as written reads, by field. */
    links: Readonly<Record<string, Link>>;
    /** Each field written as an expression: as written, where, and the value it gives. */
    computed: Readonly<Record<string, Computed>>;
}

/** What the dialog shows: the style's options, or why there are none to show. */
/** The style the dialog shows: its facts, or (`note`) what to say until they are read. */
export type StyleView =
    | { kind: 'ready'; facts: StyleFacts }
    | { kind: 'note'; style: string; text: string };

const DEFAULT: ValueOrigin = { origin: 'default', source: "the document's or the engine's" };
const HERE: ValueOrigin = { origin: 'overridden', source: 'this style' };
const SUPPLIERS: Record<number, ValueOrigin> = {
    0: { origin: 'default', source: "the engine's default" },
    1: fromStyle(DOCUMENT_STYLE),
    3: { origin: 'inherited', source: 'a base style' },
};

/** A written choice's spelling as its choice's value; other values as written. */
function shown(field: StyleField, text: string) {
    const compact = text.trim();
    return field.choices?.some((c) => c.value === compact) ? compact : text;
}

/** A part of the style's stroke and its rules, or a side of its inset, and the nearest of the style
 * and its bases that writes it: they merge by name (LANGUAGE "Records and lines"). */
function writtenPart(reading: StyleReading, name: string) {
    for (const [style, options] of Object.entries(reading.written)) {
        const value = boxPart(options, name);
        if (value) return { style, value };
    }
    return null;
}

/** The style writing an option, the style itself or its nearest base, and the option's value as
 * written there; null when none writes it. */
function writer(reading: StyleReading, field: StyleField) {
    for (const [style, options] of Object.entries(reading.written)) {
        const text = options[field.name];
        if (text !== undefined) return { style, text };
        if (reading.external?.[style]?.includes(field.name)) return { style, text: null };
    }
    return null;
}

/** An option's value as the style or the nearest base writing it has it, and that style. */
function writtenField(reading: StyleReading, field: StyleField) {
    if (isBoxPart(field.name)) return writtenPart(reading, field.name);
    const written = writer(reading, field);
    return (
        written && {
            style: written.style,
            value: written.text === null ? null : shown(field, written.text),
        }
    );
}

/** Each field's value as written, and each written as an expression with the value it gives. */
function expressions(reading: StyleReading) {
    const texts: Record<string, string> = {};
    const computed: Record<string, Computed> = {};
    for (const field of STYLE_FIELDS) {
        const written = isBoxPart(field.name) ? null : writer(reading, field);
        if (!written || written.text === null) continue;
        texts[field.name] = written.text;
        const start = reading.starts[written.style]?.[field.name];
        const given = start === undefined ? undefined : reading.given[start];
        if (given) computed[field.name] = { written: written.text, start: start!, ...given };
    }
    return { texts, computed };
}

/** A composition field's value and supplier from the style's reading. */
function compositionField(reading: StyleReading, name: string) {
    const state: CompositionState = reading.state!;
    const values: Record<string, string> = {
        ...compositionValues(state),
        direction: String(state.direction),
        composer: state.composer === 'line' ? '1' : '0',
    };
    const field = reading.fields[name];
    const origin = field?.own ? HERE : (SUPPLIERS[field?.supplier ?? 0] ?? DEFAULT);
    return { value: values[name] ?? '', origin };
}

function facts(
    state: EditorState,
    reading: StyleReading,
    graph: PublishingState | undefined,
    catalogue: readonly CatalogueFamily[],
): StyleFacts {
    const styles = graph?.styles ?? [];
    const values: Record<string, string> = {};
    const origins: Record<string, ValueOrigin> = {};
    const external: Record<string, string> = {};
    for (const field of STYLE_FIELDS) {
        if (field.target === 'composition') {
            const read = compositionField(reading, field.name);
            values[field.name] = read.value;
            origins[field.name] = read.origin;
            continue;
        }
        const read = writtenField(reading, field);
        if (read?.value === null) external[field.name] = read.style;
        values[field.name] = read?.value ?? '';
        origins[field.name] = !read
            ? DEFAULT
            : read.style === reading.style
              ? HERE
              : fromStyle(read.style, styles);
    }
    const library = libraryOf(reading.style);
    const { texts, computed } = expressions(reading);
    for (const [name, c] of Object.entries(computed))
        if (!STYLE_FIELDS.some((f) => f.name === name && f.target === 'composition'))
            values[name] = c.value;
    return {
        key: `${reading.document}:${reading.revision}:${reading.style}`,
        document: reading.document,
        revision: reading.revision,
        libraryGeneration: reading.libraryGeneration,
        style: reading.style,
        // The document's style first, written or not, then the declared ones.
        styles: [
            { id: DOCUMENT_STYLE, label: 'Document' },
            ...styles
                .filter((s) => s.id !== DOCUMENT_STYLE)
                .map((s) => ({ id: s.id, label: styleLabel(s) })),
        ],
        named: styles.map((s) => s.id).filter((id) => nameableStyle(id) && id !== reading.style),
        maths: offeredFamilies(reading.maths, catalogue, true),
        families: offeredFamilies(
            graph?.fonts.length ? [...new Set(graph.fonts.map((f) => f.family))] : ['Tinos'],
            catalogue,
            false,
        ),
        blocked: library ? say('dialogs.library-style', { library }) : '',
        values,
        origins,
        external,
        links: linksOf(state, texts),
        computed,
    };
}

/** The style the dialog shows, as last read, or what to say instead. The last reading stands
 * while the next is read, as Properties for text's does (paragraph_facts.ts `textFacts`): the
 * fields stay open after a change, and what is typed or chosen in one meanwhile is written. */
export function styleView(state: EditorState): StyleView {
    const style = state.workspace.editingStyle;
    const reading = state.model.style;
    const graph = state.model.publishing?.graph;
    if (
        !reading ||
        reading.style !== style ||
        reading.document !== state.session.document ||
        reading.libraryGeneration !== state.model.publishing?.key.libraryGeneration
    )
        return { kind: 'note', style, text: '' };
    if (!reading.state) return { kind: 'note', style, text: reading.refused };
    return { kind: 'ready', facts: facts(state, reading, graph, state.session.catalogue) };
}

/** Whether two views show the same: a note for another style is another view, so the dialog
 * shows a style chosen while the last one's reading was still to come. */
export const sameStyleView = (a: StyleView, b: StyleView) =>
    a.kind === 'note' || b.kind === 'note'
        ? a.kind === b.kind &&
          (a as { text: string }).text === (b as { text: string }).text &&
          (a as { style: string }).style === (b as { style: string }).style
        : a.facts.key === b.facts.key &&
          a.facts.libraryGeneration === b.facts.libraryGeneration &&
          a.facts.styles.map((s) => s.label).join('\n') ===
              b.facts.styles.map((s) => s.label).join('\n') &&
          a.facts.maths.join('\n') === b.facts.maths.join('\n') &&
          JSON.stringify([a.facts.links, a.facts.computed]) ===
              JSON.stringify([b.facts.links, b.facts.computed]);
