// What Properties shows for a selected drawn shape (LANGUAGE §5), from the publishing graph the
// selection was read on: its place and size, its colour, its stroke's parts, its print colour, how
// text wraps it, and a rectangle's box (its stroke's paint, corners and edges). Each value is
// spelled as its field shows it and writes it back; a paint or width the shape does not write is
// the value in force, shown muted (a shape with neither a fill nor a stroke draws the default line).
import { lengthText } from '../../edits/pages';
import { paintValue, pointsText } from '../../edits/object_fields';
import { graphicOf } from '../../edits/leaf_fields';
import type { BoxPaint, PublishingState } from '../../protocol';
import type { EditorState } from '../../state/slices';
import { type BoxFacts, boxFacts } from './object_facts';

type Graphic = PublishingState['graphics'][number];

/** What the shape writes, '' when that is nothing; then the value in force, shown muted. */
interface Resolved {
    value: string;
    inForce: string;
}

/** Its stroke's parts as their fields show them, and which of them it takes. */
interface StrokeFacts {
    paint: Resolved;
    /** A rectangle's or an ellipse's whole stroke: a name or a stroke by edge is edited there. */
    paintOff: boolean;
    width: Resolved;
    dash: string;
    cap: string;
    join: string;
    position: string;
    start: string;
    end: string;
    /** Painted and written as its own record: its parts are its to change here. */
    open: boolean;
    /** A line has no inside or outside; a line, a path and a declared outline take heads. */
    positioned: boolean;
    headed: boolean;
}

export interface GraphicFacts {
    kind: 'graphic';
    key: string;
    document: string;
    shape: Graphic['shape'];
    /** A rectangle, an ellipse or a line: its lengths are its call's to change. */
    sized: boolean;
    line: boolean;
    lengths: { x: string; y: string; width: string; height: string };
    /** A line's stroke's paint, a shape's fill: by its name or as `#rrggbb`, or `none`. */
    colour: Resolved;
    stroke: StrokeFacts;
    /** Its CMYK ink's shares in percent, `80 10 0 20`; '' when its ink is not CMYK. */
    cmyk: string;
    overprint: string;
    wrap: string;
    /** Its wrap gap in points; '' when written by edge (`edges`). */
    wrapGap: string;
    wrapGapEdges: boolean;
    wrapSide: string;
    box: BoxFacts | null;
}

const hex = (rgb: readonly number[]) =>
    '#' + rgb.map((c) => c.toString(16).padStart(2, '0')).join('');

/** A value as the shape writes it, or muted where it comes from the default line or a style. */
const resolved = (text: string, written: boolean): Resolved =>
    written ? { value: text, inForce: '' } : { value: '', inForce: text };

/** A paint by its name, else its colour. No paint reads `none`, written or not. */
function paintFacts(
    graph: PublishingState,
    paint: BoxPaint,
    rgb: readonly number[],
    written: boolean,
) {
    const text = paintValue(graph, paint) || hex(rgb);
    return resolved(text, written || paint.kind === 'none');
}

/** Which parts a shape takes: a line no position; a line, a path and a declared outline heads. */
function strokeFacts(graph: PublishingState, g: Graphic): StrokeFacts {
    const s = g.stroke;
    const named = g.shape === 'shape' && !['union', 'intersect', 'subtract'].includes(g.outline);
    // A line's paint is its Colour; a stroke by edge has one to each, in its Edge fields.
    const own =
        g.shape === 'line'
            ? paintFacts(graph, g.fill, g.rgb, g.fillWritten)
            : s.form === 'edges'
              ? resolved('', true)
              : paintFacts(graph, s.paint, s.rgb, s.paintWritten);
    return {
        paint: own,
        paintOff:
            (g.shape !== 'rectangle' && g.shape !== 'ellipse') ||
            s.form === 'named' ||
            s.form === 'edges',
        width: resolved(pointsText(s.width), s.widthWritten),
        dash: s.dash,
        cap: s.cap,
        join: s.join,
        position: s.position,
        start: s.start,
        end: s.end,
        open: s.painted && s.form !== 'named' && s.form !== 'edges',
        positioned: g.shape !== 'line',
        headed: g.shape === 'line' || g.shape === 'path' || named,
    };
}

/** Its box's corners and edges: the box's own record holds no stroke, which is the shape's. */
function shapeBox(graph: PublishingState, g: Graphic) {
    const box = graph.nodes[g.node]?.box;
    const { paint, form, width, painted } = g.stroke;
    const facts = boxFacts(
        graph,
        box && { ...box, stroke: paint, strokeForm: form, strokeWidth: painted ? width : null },
    );
    // The default outline's edges are the line in force, not written ones.
    if (facts && painted && form === 'none')
        for (const edge of Object.values(facts.edges)) edge.inForce = true;
    return facts;
}

const signed = (q: { numerator: string; denominator: string; negative?: boolean }) =>
    (q.negative ? '-' : '') + lengthText(q);

/** The selected drawn shape's facts; null when the subject is no shape. */
export function graphicFacts(state: EditorState): GraphicFacts | null {
    const subject = state.selection.subject;
    const read = state.model.publishing;
    if (subject.kind !== 'object' || !read || read.key.document !== state.session.document)
        return null;
    const graph = read.graph;
    const g = graph.outcome === 0 ? graphicOf(graph, subject.key) : undefined;
    if (!g) return null;
    const [x, y, width, height] = g.lengths.map(signed);
    return {
        kind: 'graphic',
        key: subject.key,
        document: read.key.document,
        shape: g.shape,
        sized: g.shape === 'rectangle' || g.shape === 'ellipse' || g.shape === 'line',
        line: g.shape === 'line',
        lengths: { x: x ?? '', y: y ?? '', width: width ?? '', height: height ?? '' },
        colour: paintFacts(graph, g.fill, g.rgb, g.fillWritten),
        stroke: strokeFacts(graph, g),
        cmyk: g.cmyk ? g.cmyk.map((share) => String(share / 100)).join(' ') : '',
        overprint: g.overprint,
        wrap: g.wrap,
        wrapGap: g.wrapGap === 'edges' ? '' : g.wrapGap,
        wrapGapEdges: g.wrapGap === 'edges',
        wrapSide: g.wrapSide,
        box: shapeBox(graph, g),
    };
}

export const sameGraphic = (a: GraphicFacts | null, b: GraphicFacts | null) =>
    JSON.stringify(a) === JSON.stringify(b);
