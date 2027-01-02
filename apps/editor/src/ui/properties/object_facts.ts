// What Properties shows for the selected object (LANGUAGE §5), from the publishing graph the
// selection was read on: for a text frame its position and size, columns, text inset and
// alignment, story, fill and stroke (by edge, with its corners) and its shape or the path its
// text runs along. Each value is spelled as its field shows it and writes it back.
import { FRAME_FIELDS } from '../../../host/protocol_constants.mjs';
import { frameTexts } from '../../edits/pages';
import { evenGap, type WrapGap } from '../../edits/text_wrap';
import { editableFrame, paintChoices, paintValue, pointsText } from '../../edits/object_fields';
import { say } from '../../messages/say';
import type { BoxCorner, BoxEdge, BoxValues, FrameField, PublishingState } from '../../protocol';
import type { EditorState } from '../../state/slices';
import type { Choice } from '../kit/segmented';

type Frame = PublishingState['frames'][number];
export const EDGES: readonly BoxEdge[] = ['top', 'right', 'bottom', 'left'];
export const CORNERS: readonly BoxCorner[] = [
    'top-left',
    'top-right',
    'bottom-right',
    'bottom-left',
];

/** One edge of a box's stroke as its Edge fields show it. */
interface EdgeFacts {
    paint: string;
    width: string;
    /** A line's name, edited at its \let. */
    named: boolean;
    /** The line in force, which the box does not write: shown muted. */
    inForce?: boolean;
}

/** A box's fill and stroke, corners and edges. */
export interface BoxFacts {
    paints: Choice[];
    fill: string;
    stroke: string;
    /** The whole stroke's width, and why it is not the box's to change here ('' where it is). */
    strokeWidth: string;
    widthOff: string;
    /** Why the Stroke choice is off: stroked by edge, or a line's name. */
    strokeOff: string;
    /** All corners' radius ('' when written per corner), then each corner's. */
    corner: string;
    corners: string[];
    edges: Record<BoxEdge, EdgeFacts>;
    /** The options it takes from its object style, which a change here makes its own. */
    fromStyle: BoxValues['fromStyle'];
}

export interface FrameFacts {
    kind: 'frame';
    key: string;
    document: string;
    lengths: Record<FrameField, string>;
    /** Its inset at each edge, or the one length of all four. */
    inset: WrapGap;
    /** Auto-size: its height (and with up its y) derive from its text. */
    grow: 'down' | 'up' | null;
    /** Auto-size: its width derives from its text. */
    wide: boolean;
    /** A shape gives its size: width and height are not its own to change. */
    shaped: boolean;
    columns: string;
    balance: boolean;
    verticalAlign: string;
    /** `ascent`, `cap-height`, `x-height`, `leading` or `length`, with the length in points. */
    firstBaseline: string;
    firstBaselineLength: string;
    story: string;
    /** Its story's thread of written frames, in order, each with its page (from 1), and this
     * frame's place in it. */
    thread: { id: string; page: number; here: boolean }[];
    shapes: Choice[];
    shape: string;
    /** Its text runs along a path: path side, align and effect apply, alignment in its box does
     * not. */
    along: boolean;
    pathSide: string;
    pathAlign: string;
    pathEffect: string;
    box: BoxFacts | null;
}

/** Why a stroke written as `form` is not one paint and width to set: a line's name, or by edge. */
export function strokeElsewhere(form: BoxValues['strokeForm']) {
    if (form === 'named') return say('properties.named-line');
    return form === 'edges' ? say('properties.stroke-by-edge') : '';
}

const corners = (box: BoxValues | undefined) =>
    CORNERS.map((_, k) => (box?.radii ? pointsText(box.radii[k]!) : '0'));

/** A box's paints, stroke, corners and edges. */
export function boxFacts(graph: PublishingState, box: BoxValues | undefined): BoxFacts | null {
    if (!box) return null;
    const whole = box.stroke.kind !== 'none';
    const edge = (name: BoxEdge): EdgeFacts => {
        const own = box.edges?.find((e) => e.edge === name);
        if (box.edges)
            return {
                paint: paintValue(graph, own?.paint),
                width: own?.width ? pointsText(own.width) : '1',
                named: own?.form === 'named',
            };
        return whole
            ? {
                  paint: paintValue(graph, box.stroke),
                  width: box.strokeWidth ? pointsText(box.strokeWidth) : '1',
                  named: box.strokeForm === 'named',
              }
            : { paint: 'none', width: '1', named: false };
    };
    const strokeOff = strokeElsewhere(box.strokeForm);
    return {
        paints: paintChoices(graph),
        fill: paintValue(graph, box.fill),
        stroke: paintValue(graph, box.stroke),
        strokeWidth: box.strokeWidth ? pointsText(box.strokeWidth) : '1',
        widthOff: strokeOff || (whole ? '' : say('properties.no-stroke')),
        strokeOff,
        corner:
            box.corner === 'record'
                ? ''
                : box.radius && box.corner === 'length'
                  ? pointsText(box.radius)
                  : '0',
        corners: corners(box),
        edges: Object.fromEntries(EDGES.map((e) => [e, edge(e)])) as Record<BoxEdge, EdgeFacts>,
        fromStyle: box.fromStyle,
    };
}

/** A frame's shape choices: a rectangle, an ellipse, each declared outline, text along each, and
 * "Drawn in Source" for a shape written otherwise, shown but never chosen. */
function shapeFacts(graph: PublishingState, frame: Frame) {
    const shape = frame.frameShape;
    const declared = graph.shapes.filter((s) => s.id).map((s) => s.id);
    const shapes: Choice[] = [
        { value: 'rectangle', label: 'Rectangle' },
        { value: 'ellipse', label: 'Ellipse' },
        ...declared.map((id) => ({ value: id, label: id })),
        ...declared.map((id) => ({ value: 'along:' + id, label: 'Along ' + id })),
    ];
    const other = shape?.kind === 'other' || shape?.kind === 'rectangle';
    const along = shape?.kind === 'along' || shape?.kind === 'along-other';
    if (other || shape?.kind === 'along-other')
        shapes.push({ value: 'other', label: 'Drawn in Source' });
    const outline = shape?.outline != null ? declared[shape.outline] : undefined;
    const value = !shape
        ? 'rectangle'
        : shape.kind === 'named'
          ? (outline ?? 'other')
          : shape.kind === 'along'
            ? outline
                ? 'along:' + outline
                : 'other'
            : other || shape.kind === 'along-other'
              ? 'other'
              : shape.kind;
    return {
        shapes,
        shape: value,
        along,
        pathSide: shape?.bottom ? 'bottom' : 'top',
        pathAlign: shape?.align ?? 'baseline',
        pathEffect: shape?.effect ?? 'rainbow',
    };
}

/** Its story's thread of written frames, up to the first a paginate generates. */
function threadOf(graph: PublishingState, frame: Frame) {
    const thread: FrameFacts['thread'] = [];
    let at = graph.stories[frame.story]?.firstFrame ?? null;
    for (let visits = 0; at !== null && visits < graph.frames.length; visits++) {
        const f = graph.frames[at]!;
        if (f.generated) break;
        thread.push({ id: f.id, page: f.page + 1, here: f === frame });
        at = f.next;
    }
    return thread;
}

/** The selected text frame's facts; null when the subject is no frame Properties edits. */
export function frameFacts(state: EditorState): FrameFacts | null {
    const subject = state.selection.subject;
    const read = state.model.publishing;
    if (subject.kind !== 'object' || !read || read.key.document !== state.session.document)
        return null;
    const graph = read.graph;
    if (graph.outcome !== 0) return null;
    const frame = editableFrame(graph, subject.key);
    if (!frame) return null;
    const texts = frameTexts(frame, graph.pages[frame.page]);
    const lengths = Object.fromEntries(
        FRAME_FIELDS.map((name, i) => [name, texts[i] ?? '']),
    ) as FrameFacts['lengths'];
    const inset = {
        top: lengths['inset-top'],
        right: lengths['inset-right'],
        bottom: lengths['inset-bottom'],
        left: lengths['inset-left'],
    };
    return {
        kind: 'frame',
        key: subject.key,
        document: read.key.document,
        lengths,
        inset: evenGap(inset, false) ?? inset,
        grow: frame.grow,
        wide: frame.wide,
        shaped: !!frame.frameShape,
        columns: String(frame.columns),
        balance: frame.columnBalance,
        verticalAlign: frame.verticalAlign,
        firstBaseline: frame.firstBaseline,
        firstBaselineLength:
            frame.firstBaseline === 'length' ? pointsText(frame.firstBaselineLength) : '12',
        story: graph.stories[frame.story]?.id ?? '',
        thread: threadOf(graph, frame),
        ...shapeFacts(graph, frame),
        box: boxFacts(graph, frame.node !== null ? graph.nodes[frame.node]?.box : undefined),
    };
}

export const sameFrame = (a: FrameFacts | null, b: FrameFacts | null) =>
    JSON.stringify(a) === JSON.stringify(b);
