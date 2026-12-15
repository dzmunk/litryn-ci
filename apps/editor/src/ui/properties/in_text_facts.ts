// The selected object written in text as Properties shows it (EDITOR_APP "Objects in text"): its
// anchor, and the options it writes itself as written, with which fields apply to it: a place for
// one standing free, a size for one its own options size (a shape drawn directly, an image, a
// group's image), paints for a shape, a wrap for one standing off its line. A document's colours
// are its paints' swatches.
import { shownTextObjects, textObjectKey } from '../../commands/text_object_choice';
import { paintOf, releaseColours } from '../../edits/paint_values';
import type { EditorState } from '../../state/slices';
import type { Swatch } from '../kit/colour_well';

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
    wrap: boolean;
    swatches: readonly Swatch[];
}

const FILLED = new Set(['rectangle', 'ellipse', 'polygon', 'path']);
const STROKED = new Set([...FILLED, 'line']);

/** The built-in colours, then the document's own colours and gradients by name. */
function swatchesOf(state: EditorState): Swatch[] {
    const graph = state.model.publishing?.graph;
    const paper = graph?.paper ? `#${graph.paper.rgb.toString(16).padStart(6, '0')}` : '#fff';
    const own = (graph?.values ?? []).flatMap((v) => {
        const colour = paintOf(v.spelled);
        return colour ? [{ name: v.id, colour }] : [];
    });
    return [
        { name: 'black', colour: '#000' },
        { name: 'white', colour: '#fff' },
        { name: 'paper', colour: paper },
        ...releaseColours(graph?.values ?? []).map(({ id, paint }) => ({
            name: id,
            colour: paint,
        })),
        ...own,
    ];
}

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
        wrap: anchor !== 'inline',
        swatches: swatchesOf(state),
    };
}

export const sameInText = (a: InTextFacts | null, b: InTextFacts | null) =>
    a === b || (!!a && !!b && JSON.stringify(a) === JSON.stringify(b));
