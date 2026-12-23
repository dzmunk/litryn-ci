// The selected object written in text as Properties shows it (EDITOR_APP "Objects in text"): its
// anchor, and the options it writes itself as written, with which fields apply to it: a place for
// one standing free, a size for one its own options size (a shape drawn directly, an image, a
// group's image; never a line, which runs to its end), paints for a shape, a wrap for one standing
// off its line. A document's colours are its paints' swatches.
import { generatedList, shownTextObjects, textObjectKey } from '../../commands/text_object_choice';
import type { EditorState, ModelKey } from '../../state/slices';
import type { Swatch } from '../kit/colour_well';
import { swatchesOf } from './swatches';

export interface InTextFacts {
    /** `story figure`. */
    key: string;
    owner: ModelKey;
    /** As `anchor:` reads: `inline` when unwritten. */
    anchor: string;
    /** Each option it writes, as written; one written otherwise than as text is absent. */
    written: Readonly<Record<string, string>>;
    figure: boolean;
    place: boolean;
    size: boolean;
    fill: boolean;
    stroke: boolean;
    /** The default outline's paint, in force while it writes no stroke (LANGUAGE §5). */
    outline: string | null;
    wrap: boolean;
    swatches: readonly Swatch[];
}

const FILLED = new Set(['rectangle', 'ellipse', 'polygon', 'path']);
const STROKED = new Set([...FILLED, 'line']);

/** The subject's facts, when it is an object in text read for the revision shown. */
function inTextFacts(state: EditorState): InTextFacts | null {
    const subject = state.selection.subject;
    if (subject.kind !== 'in-text') return null;
    const o = shownTextObjects(state)?.find((each) => textObjectKey(each) === subject.key);
    if (!o || generatedList(o)) return null;
    const written = Object.fromEntries(
        o.options.flatMap(([name, value]) => (value === null ? [] : [[name, value]])),
    );
    const figure = o.figureFields;
    if (o.command === 'figure' && !figure) return null;
    if (figure) {
        const { ordinal: _ordinal, alt, ...fields } = figure;
        Object.assign(written, fields);
        if (alt) {
            // The authored spelling may be an expression. Show a literal as its text.
            try {
                const value: unknown = JSON.parse(alt);
                written.alt = typeof value === 'string' ? value : alt;
            } catch {
                written.alt = alt;
            }
        }
    }
    const anchor = written.anchor ?? (figure ? 'above' : 'inline');
    return {
        key: subject.key,
        owner: state.model.textObjects!.key,
        anchor,
        written,
        figure: !!figure,
        place: o.free,
        // A line runs to its end (`to:`): it has no width or height to write.
        size: !!figure || (o.sized && o.command !== 'line'),
        fill: FILLED.has(o.command),
        stroke: STROKED.has(o.command),
        outline: o.outlined ? 'black' : null,
        wrap: !figure && anchor !== 'inline',
        swatches: swatchesOf(state),
    };
}

export const sameInText = (a: InTextFacts | null, b: InTextFacts | null) =>
    a === b || (!!a && !!b && JSON.stringify(a) === JSON.stringify(b));

// Keep the selected panel in place, inert, across the read of its new options.
// A refusal, another subject or a document switch ends that hold.
export function inTextReading(state: EditorState) {
    const subject = state.selection.subject;
    const waiting = subject.kind === 'in-text' && !shownTextObjects(state) ? subject.key : null;
    return { facts: inTextFacts(state), waiting, document: state.session.document };
}
