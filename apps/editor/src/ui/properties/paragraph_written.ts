// The options Properties for text shows beside the composition fields (LANGUAGE §6): the caret
// paragraph's text properties, paragraph fields and box options, each with its value as written
// and where it comes from. The nearest writer wins: the paragraph's own scope, then each scope
// round it, nearest first, then the style it names and that style's bases. A box is the
// paragraph's own or its style's, with that style's bases, never an enclosing block's. The start
// and end indents an item's or a quote's are added to (LANGUAGE "Indents") are no value of theirs.
// A box's parts merge by name (LANGUAGE "Records and lines"): each part of its stroke comes from
// its nearest writer, a stroke of one line gives each edge its line, and each side of the inset
// comes from its nearest writer, one length giving every side. Values come from the
// paragraph-settings reading (the scopes' own options) and the publishing graph (the styles' own
// options), both as written.
import type { SelectedText } from '../../protocol';
import { paragraphWrites } from '../../edits/paragraph_change';
import { STYLE_FIELDS, type StyleField } from '../../edits/style_fields';
import { boxPart, isBoxPart } from '../../edits/stroke_parts';
import { styleSource } from '../../edits/styles';
import { expression } from '../../edits/value_reads';
import type { EditorState, ParagraphReading } from '../../state/slices';
import type { Origin } from '../kit/provenance';

interface FieldOrigin {
    origin: Origin;
    source: string;
}

/** The fields shown, in their sections' order. */
export const OWN_FIELDS: readonly StyleField[] = STYLE_FIELDS.filter(paragraphWrites);

const INDENTS: ReadonlySet<string> = new Set(['start-indent', 'end-indent']);

const DEFAULT: FieldOrigin = { origin: 'default', source: "the document's or the engine's" };
/** Where a value comes from that the paragraphs, or the words, do not share. */
export const SEVERAL: FieldOrigin = { origin: 'inherited', source: 'several places' };

/** A written choice's spelling as its choice's value; other values as written. */
function shown(field: StyleField, text: string) {
    const compact = text.trim();
    return field.choices?.some((c) => c.value === compact) ? compact : text;
}

/** A writer of options: a scope round the paragraph, or a style. */
interface Writer {
    options: Readonly<Record<string, string | null>>;
    /** Where each option's value starts in the source. */
    starts: Readonly<Record<string, number>>;
    origin: FieldOrigin;
    /** The paragraph's own scope, or the style it takes itself or one of that style's bases: what
     * a box comes from. */
    box: boolean;
    /** What its start and end indents come from. */
    indents: boolean;
}

/** Each writer the paragraph's options come from, nearest first. */
function writers(state: EditorState, reading: ParagraphReading, style: string | null) {
    const read = state.model.publishing;
    const graph = read?.key.document === state.session.document ? read : null;
    const styles = graph?.graph.styles ?? [];
    const out: Writer[] = [];
    const seen = new Set<string>();
    // The paragraph's own style and its bases: the styles its box merges with.
    const boxed = new Set<string>();
    for (let at = styles.findIndex((s) => s.id === style); at >= 0 && !boxed.has(styles[at]!.id); )
        (boxed.add(styles[at]!.id), (at = styles[at]!.base ?? -1));
    const chain = (name: string, indents: boolean) => {
        let at = styles.findIndex((s) => s.id === name);
        for (let depth = 0; at >= 0 && depth < 16; ++depth) {
            const declared = styles[at]!;
            if (seen.has(declared.id)) return;
            seen.add(declared.id);
            out.push({
                options: graph!.written?.[declared.id] ?? {},
                starts: Object.fromEntries(
                    Object.entries(declared.written ?? {}).map(([name, at]) => [name, at.start]),
                ),
                origin: { origin: 'inherited', source: styleSource(declared.id) },
                box: boxed.has(declared.id),
                indents,
            });
            at = declared.base ?? -1;
        }
    };
    for (const [i, scope] of reading.scopes.entries()) {
        out.push({
            options: Object.fromEntries(scope.fields),
            starts: Object.fromEntries(
                scope.fields.flatMap(([name, , start]) =>
                    start === undefined ? [] : [[name, start] as const],
                ),
            ),
            origin: scope.own
                ? { origin: 'overridden', source: 'this paragraph' }
                : { origin: 'inherited', source: 'an enclosing block' },
            box: scope.own,
            indents: i < reading.indents,
        });
        if (scope.style) chain(scope.style, i < reading.indents);
    }
    if (style) chain(style, reading.indents > reading.scopes.length);
    return out;
}

/** Each field's value and origin for the one paragraph read. */
export function writtenFields(state: EditorState, reading: ParagraphReading, style: string | null) {
    const values: Record<string, string> = {};
    const origins: Record<string, FieldOrigin> = {};
    /** Each written field's value exactly as written, for the shared values it reads, and where
     * that value starts. */
    const written: Record<string, string> = {};
    const starts: Record<string, number> = {};
    const all = writers(state, reading, style);
    for (const field of OWN_FIELDS) {
        // A part of the stroke (its width, a rule's paint or width) is read in the box's stroke,
        // a side of the inset in its inset.
        if (isBoxPart(field.name)) {
            const box = all.find((w) => w.box && boxPart(w.options, field.name) !== '');
            values[field.name] = box ? boxPart(box.options, field.name) : '';
            origins[field.name] = box ? box.origin : DEFAULT;
            continue;
        }
        const from = all.find(
            (w) =>
                (field.target !== 'box' || w.box) &&
                (!INDENTS.has(field.name) || w.indents) &&
                w.options[field.name] !== undefined,
        );
        values[field.name] = from ? shown(field, from.options[field.name] ?? '') : '';
        origins[field.name] = from?.origin ?? DEFAULT;
        if (from?.options[field.name]) written[field.name] = from.options[field.name]!;
        if (from?.starts[field.name] !== undefined) starts[field.name] = from.starts[field.name]!;
    }
    return { values, origins, written, starts };
}

type Written = ReturnType<typeof writtenFields>;

/** The style whose own option has its value at `start`, or undefined. */
function styleAt(state: EditorState, name: string, start: number | null) {
    const read = state.model.publishing;
    if (start === null || read?.key.document !== state.session.document) return undefined;
    return read.graph.styles.find((s) => s.written?.[name]?.start === start);
}

/** The paragraph's fields with the text properties something nearer the selected words, or the text
 * typed next at the caret, gives them (EDITOR_APP "Values of selected text") in place of its own;
 * one the words differ in has none. An expression chosen for the text typed next stands nowhere in
 * the source yet: the value it gives is shown. */
export function selectedFields(state: EditorState, paragraph: Written, text: SelectedText) {
    const out: Written = {
        values: { ...paragraph.values },
        origins: { ...paragraph.origins },
        written: { ...paragraph.written },
        starts: { ...paragraph.starts },
    };
    const set = (name: string, value: string | null, start: number | null, from: FieldOrigin) => {
        const field = OWN_FIELDS.find((f) => f.name === name);
        out.values[name] = value === null ? '' : field ? shown(field, value) : value;
        out.origins[name] = from;
        delete out.written[name];
        delete out.starts[name];
        if (value) out.written[name] = value;
        if (start !== null) out.starts[name] = start;
    };
    for (const name of text.mixed) set(name, null, null, SEVERAL);
    for (const [name, written, start, own] of text.given) {
        const style = own ? undefined : styleAt(state, name, start);
        const chosen = start === null && !!written && expression(written);
        set(name, (chosen && text.effective[name]) || written, start, {
            origin: own ? 'overridden' : 'inherited',
            source: style ? styleSource(style.id) : 'the selected text',
        });
    }
    return out;
}
