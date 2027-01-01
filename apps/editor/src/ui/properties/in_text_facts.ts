// The selected object written in text as Properties shows it (EDITOR_APP "Objects in text"): its
// anchor, and the options it writes itself as written, a figure's picture's among them, with which
// fields apply to it: a place for one standing free, an alignment and a span for one on lines of
// its own, a size for one its own options size (a shape drawn directly, an image, a group's image;
// never a line, which runs to its end and shows how it goes), alternative text for a picture, paints for a shape. A
// document's colours are its paints' swatches.
import { generatedList, shownTextObjects, textObjectKey } from '../../commands/text_object_choice';
import { unquoted } from '../../edits/string_literal';
import type { EditorState, ModelKey, TextObject } from '../../state/slices';
import type { Swatch } from '../kit/colour_well';
import { labelStyles } from './graphic_facts';
import type { LineFacts } from './line_rows';
import { swatchesOf } from './swatches';

export interface InTextFacts {
    /** `story figure`. */
    key: string;
    owner: ModelKey;
    /** As `anchor:` reads: `inline` when unwritten. */
    anchor: string;
    /** Each option it writes, as written, but `alt` as the text it reads ('' marks decoration); one
     * written otherwise than as text is absent. */
    written: Readonly<Record<string, string>>;
    figure: boolean;
    place: boolean;
    apart: boolean;
    /** Where it stands across its column without an `align` of its own, by its styles' or none. */
    align: string;
    size: boolean;
    described: boolean;
    fill: boolean;
    stroke: boolean;
    /** The default outline's paint, in force while it writes no stroke (LANGUAGE §5). */
    outline: string | null;
    swatches: readonly Swatch[];
    /** How it goes, a line; null otherwise. */
    way: LineFacts | null;
}

const FILLED = new Set(['rectangle', 'ellipse', 'polygon', 'path']);
const STROKED = new Set([...FILLED, 'line']);
const APART = new Set(['above', 'top', 'bottom']);

/** The subject's facts, when it is an object in text read for the revision shown. */
function inTextFacts(state: EditorState): InTextFacts | null {
    const subject = state.selection.subject;
    if (subject.kind !== 'in-text') return null;
    const o = shownTextObjects(state)?.find((each) => textObjectKey(each) === subject.key);
    if (!o || generatedList(o)) return null;
    const figure = o.command === 'figure';
    // What it draws, whose own options size, describe and paint it.
    const drawn = figure ? (o.picture?.command ?? '') : o.command;
    const written = Object.fromEntries(
        [...o.options, ...(o.picture?.options ?? [])].flatMap(([name, value]) =>
            value === null ? [] : [[name, name === 'alt' ? (unquoted(value) ?? value) : value]],
        ),
    );
    const anchor = written.anchor ?? (figure ? 'above' : 'inline');
    // A line runs to its end (`to:`): it has no width or height to write.
    const size = o.sized && !!drawn && drawn !== 'line';
    return {
        key: subject.key,
        owner: state.model.textObjects!.key,
        anchor,
        written,
        figure,
        place: o.free,
        apart: APART.has(anchor),
        align: o.align,
        size,
        described: size && !FILLED.has(drawn),
        fill: FILLED.has(drawn),
        stroke: STROKED.has(drawn),
        outline: o.outlined ? 'black' : null,
        swatches: swatchesOf(state),
        way: drawn === 'line' ? wayOf(state, o, written) : null,
    };
}

/** How a line in text goes, by what it writes: it stands alone, with no object to be tied to. */
function wayOf(state: EditorState, o: TextObject, written: InTextFacts['written']): LineFacts {
    const graph = state.model.publishing?.graph;
    return {
        from: '',
        to: '',
        objects: null,
        route: written.route ?? 'straight',
        turnAt: written['turn-at'] ?? '',
        corner: written.corner ?? '',
        label: o.labelled
            ? {
                  at: written['label-at'] ?? '',
                  side: written['label-side'] ?? '',
                  style: written['label-style'] ?? '',
                  styles: graph?.outcome === 0 ? labelStyles(graph) : [],
              }
            : null,
    };
}

export const sameInText = (a: InTextFacts | null, b: InTextFacts | null) =>
    a === b || (!!a && !!b && JSON.stringify(a) === JSON.stringify(b));

// The selected object's facts, and the subject whose next reading is on its way (`waiting`): the
// parts showing it stand, in use, across that read (watchFree). A refusal, another subject or a
// document switch ends that hold.
export function inTextReading(state: EditorState) {
    const subject = state.selection.subject;
    const waiting = subject.kind === 'in-text' && !shownTextObjects(state) ? subject.key : null;
    return { facts: inTextFacts(state), waiting, document: state.session.document };
}
