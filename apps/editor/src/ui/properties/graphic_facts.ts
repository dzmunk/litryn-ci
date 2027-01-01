// What Properties shows for a selected drawn shape (LANGUAGE §5), from the publishing graph the
// selection was read on: its place and size, its colour, its stroke's parts, its print colour, and
// a rectangle's box (its stroke's paint, corners and edges). Each value is spelled as its field
// shows it and writes it back; a paint or width the shape does not write is the value in force,
// shown muted (a shape with neither a fill nor a stroke draws the default line).
import { tieable } from '../../edits/line_way';
import { bareUnit, lengthTexts, measuredText, numberText } from '../../edits/pages';
import { nameableStyle } from '../../edits/styles';
import { paintValue, pointsText } from '../../edits/object_fields';
import { graphicOf } from '../../edits/leaf_fields';
import type { BoxPaint, LineEnd, PublishingState } from '../../protocol';
import { say } from '../../messages/say';
import type { EditorState } from '../../state/slices';
import type { LineFacts } from './line_rows';
import { type BoxFacts, boxFacts, strokeElsewhere } from './object_facts';

type Graphic = PublishingState['graphics'][number];

/** What the shape writes, '' when that is nothing; then the value in force, shown muted. */
interface Resolved {
    value: string;
    inForce: string;
}

/** Its stroke's parts as their fields show them, and which of them it takes. */
interface StrokeFacts {
    paint: Resolved;
    /** Why its paint is not the shape's to change here: a rectangle's or an ellipse's whole stroke
     * is, a name or a stroke by edge is edited there. */
    paintOff: string;
    width: Resolved;
    dash: string;
    cap: string;
    join: string;
    position: string;
    start: string;
    end: string;
    /** Why its parts are not its to change here: it is unpainted, or written as no record of its
     * own. */
    partsOff: string;
    /** Why it takes no position (a line has no inside or outside) or no heads (a line, a path and a
     * declared outline take them). */
    positionOff: string;
    headsOff: string;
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
    box: BoxFacts | null;
    /** How a line goes; null for any other shape. */
    way: LineFacts | null;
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
            g.shape === 'line'
                ? say('properties.line-paint')
                : strokeElsewhere(s.form) ||
                  (g.shape === 'rectangle' || g.shape === 'ellipse'
                      ? ''
                      : say('properties.set-in-source')),
        width: resolved(pointsText(s.width), s.widthWritten),
        dash: s.dash,
        cap: s.cap,
        join: s.join,
        position: s.position,
        start: s.start,
        end: s.end,
        partsOff: strokeElsewhere(s.form) || (s.painted ? '' : say('properties.no-stroke')),
        positionOff: g.shape === 'line' ? say('properties.line-sides') : '',
        headsOff:
            g.shape === 'line' || g.shape === 'path' || named ? '' : say('properties.no-ends'),
    };
}

/** The styles a label's text may take. */
export const labelStyles = (graph: PublishingState) =>
    graph.styles
        .map((s) => s.id)
        .filter(nameableStyle)
        .map((id) => ({ value: id, label: id }));

/** How line `g` goes, its label's style the one its text is set in. */
function lineFacts(graph: PublishingState, g: Graphic): LineFacts {
    const way = g.line;
    const spelled = (end: LineEnd | null | undefined) =>
        end ? `${end.object}${end.point && `.${end.point}`}` : '';
    const text = graph.frames.find((f) => f.node === g.node + 1 && graph.nodes[f.node]!.label);
    const style = text && graph.stories[text.story]?.style;
    const share = way?.label?.share;
    return {
        from: spelled(way?.from),
        to: spelled(way?.to),
        objects: tieable(graph, g),
        route: way?.route ?? 'straight',
        turnAt: lengthTexts([way?.turnAt])[0] ?? '',
        corner: way && way.corner.numerator !== '0' ? lengthTexts([way.corner])[0]! : '',
        label: way?.label
            ? {
                  at: share
                      ? `${numberText(share, 100n)}%`
                      : (lengthTexts([way.label.at])[0] ?? ''),
                  side: way.label.side,
                  style: typeof style === 'number' ? graph.styles[style]!.id : '',
                  styles: labelStyles(graph),
              }
            : null,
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

/** The lengths of `g` as its fields show them: where a line starts that goes from an object, and how
 * far one goes that is tied at either end, as they measure in its page's unit. */
function lengthsShown(graph: PublishingState, g: Graphic) {
    const written = lengthTexts(g.lengths);
    if (!g.line?.from && !g.line?.to) return written;
    const { width, height } = graph.pages[g.page]!;
    const unit = bareUnit(...lengthTexts([width, height]));
    return written.map((text, i) =>
        i < 2 && !g.line!.from ? text : measuredText(g.lengths[i]!, unit),
    );
}

/** The selected drawn shape's facts; null when the subject is no shape. */
export function graphicFacts(state: EditorState): GraphicFacts | null {
    const subject = state.selection.subject;
    const read = state.model.publishing;
    if (subject.kind !== 'object' || !read || read.key.document !== state.session.document)
        return null;
    const graph = read.graph;
    const g = graph.outcome === 0 ? graphicOf(graph, subject.key) : undefined;
    if (!g) return null;
    const [x, y, width, height] = lengthsShown(graph, g);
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
        box: shapeBox(graph, g),
        way: g.shape === 'line' ? lineFacts(graph, g) : null,
    };
}

export const sameGraphic = (a: GraphicFacts | null, b: GraphicFacts | null) =>
    JSON.stringify(a) === JSON.stringify(b);
