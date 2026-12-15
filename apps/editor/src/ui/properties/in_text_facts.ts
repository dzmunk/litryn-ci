// The selected object written in text as Properties shows it (EDITOR_APP "Objects in text"): its
// anchor, and the options it writes itself as written, with which fields apply to it: a place for
// one standing free, a size for one its own options size (a shape drawn directly, an image, a
// group's image), paints for a shape, a wrap for one standing off its line. A document's colours
// are its paints' swatches.
import { shownTextObjects, textObjectKey } from '../../commands/text_object_choice';
import type { EditorState } from '../../state/slices';
import type { Swatch } from '../kit/colour_well';
import { swatchesOf } from './swatches';

export interface InTextFacts {
    /** `story figure`. */
    key: string;
    /** As `anchor:` reads: `inline` when unwritten. */
    anchor: string;
    /** Each option it writes, as written; one written otherwise than as text is absent. */
    written: Readonly<Record<string, string>>;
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
export function inTextFacts(state: EditorState): InTextFacts | null {
    const subject = state.selection.subject;
    if (subject.kind !== 'in-text') return null;
    const o = shownTextObjects(state)?.find((each) => textObjectKey(each) === subject.key);
    if (!o) return null;
    const written = Object.fromEntries(
        o.options.flatMap(([name, value]) => (value === null ? [] : [[name, value]])),
    );
    const anchor = written.anchor ?? 'inline';
    return {
        key: subject.key,
        anchor,
        written,
        place: o.free,
        size: o.sized,
        fill: FILLED.has(o.command),
        stroke: STROKED.has(o.command),
        outline: o.outlined ? 'black' : null,
        wrap: anchor !== 'inline',
        swatches: swatchesOf(state),
    };
}

export const sameInText = (a: InTextFacts | null, b: InTextFacts | null) =>
    a === b || (!!a && !!b && JSON.stringify(a) === JSON.stringify(b));
