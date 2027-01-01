// The line chosen on a page (EDITOR_APP "Lines between objects"): a handle on each end, which a
// drag puts on an object or at a place; its label, which a drag takes along the line; and the piece
// after its first turn, which a drag moves sideways. An end at a place that goes to another is
// resized as any object's corner is (object_gestures.ts); every other drag writes an option.
import {
    grid,
    inchesOf,
    type Matrix,
    objectKey,
    onPage,
    paintedSource,
    STEPS,
    toLocal,
} from '../../edits/geometry';
import {
    movablePiece,
    movedPiece,
    nearestOn,
    type Point,
    shareText,
    wayData,
    wayPoints,
} from '../../edits/line_path';
import { labelOf, type LineEndName, lineChange, tieChange } from '../../edits/line_way';
import { bareUnit, draggedLength, lengthTexts } from '../../edits/pages';
import type { PublishingChange, PublishingState } from '../../protocol';
import type { Installation } from './installation';
import { lineTargets, showTargets, targetAt } from './line_target';
import { objectBox, type Box } from './object_box';
import { setAttributes, setStyle } from './svg';

type Graphic = PublishingState['graphics'][number];
/** What of a line a drag takes: an end, its label, or the piece after its first turn. */
export type LinePart = LineEndName | 'label' | 'turn';

/** The side of a handle, in inches. */
const SIDE = 0.1;

/** The way line `g` is painted on `page`, in the coordinates its lengths are in. */
export function lineWay(graph: PublishingState, page: SVGSVGElement, g: Graphic, box: Box) {
    const source = paintedSource(graph, 'graphic', graph.graphics.indexOf(g));
    const painted = page.querySelector(
        `path[data-graphic^="1 ${source} 1 "], path[data-graphic^="1 ${source} 3 "]`,
    );
    const start = { x: box.x, y: box.y };
    const end = { x: box.x + box.width, y: box.y + box.height };
    return wayPoints(painted?.getAttribute('d') ?? '', start, end);
}

/** Where line `g`'s label takes a press for it, asked for in its layer. */
export function labelHit(inst: Installation, g: Graphic, layer: SVGGElement) {
    const { graph } = inst.context;
    const label = labelOf(graph, g);
    if (!label) return null;
    const { x, y, width, height, shift } = objectBox(graph, inst.pages[g.page]!, label);
    const hit = inst.take(layer, 'label', 'rect');
    setAttributes(hit, {
        x: x + shift[0]!,
        y: y + shift[1]!,
        width,
        height,
        fill: 'transparent',
        stroke: 'none',
        'data-publishing-line-part': 'label',
    });
    setStyle(hit, { cursor: 'move' });
    return hit;
}

/** The part of a line a press on `on` takes, if any. */
export const linePart = (on: EventTarget | null) =>
    ((on as Element | null)?.getAttribute?.('data-publishing-line-part') ?? undefined) as
        | LinePart
        | undefined;

/** A line with its handles: what its drags draw on. */
interface Drawn {
    inst: Installation;
    line: Graphic;
    world: Matrix | null;
    /** The points it goes by, and the piece after its first turn, where it has one. */
    way: readonly Point[];
    piece: ReturnType<typeof movablePiece>;
    label: SVGRectElement | null;
    /** Draws the line along other points, its handles on it. */
    draw(along: readonly Point[]): void;
}

/** A handle for each end of a line, the far one `corner`, and for the piece after its first turn;
 * and what draws the line with them. */
function lineHandles(
    inst: Installation,
    layer: SVGGElement,
    corner: SVGRectElement,
    paths: readonly SVGPathElement[],
    piece: Drawn['piece'],
) {
    const start = inst.take(layer, 'start', 'rect');
    const turn = piece && inst.take(layer, 'turn', 'rect');
    const handles: [SVGRectElement, LinePart][] = [
        [start, 'from'],
        [corner, 'to'],
    ];
    if (turn) handles.push([turn, 'turn']);
    for (const [handle, part] of handles) {
        setAttributes(handle, {
            fill: '#fff',
            stroke: 'currentColor',
            'stroke-width': '.015625',
            'data-publishing-line-part': part,
        });
        const sideways = piece && Math.abs(piece.toward.x) > 0.5 ? 'ew-resize' : 'ns-resize';
        setStyle(handle, { cursor: part === 'turn' ? sideways : 'crosshair' });
    }
    const put = (handle: SVGRectElement, at: Point) =>
        setAttributes(handle, {
            x: at.x - SIDE / 2,
            y: at.y - SIDE / 2,
            width: SIDE,
            height: SIDE,
        });
    const draw = (along: readonly Point[]) => {
        put(start, along[0]!);
        put(corner, along.at(-1)!);
        const middle = piece && movablePiece(along)?.middle;
        if (turn) setAttributes(turn, { visibility: middle ? null : 'hidden' });
        if (turn && middle) put(turn, middle);
        for (const path of paths) setAttributes(path, { d: wayData(along) });
    };
    const remove = () => {
        start.remove();
        turn?.remove();
        setAttributes(corner, { 'data-publishing-line-part': null });
    };
    return { draw, remove };
}

/** The label taken to the place along the line nearest `to`, a whole percent of it. */
function followLabel({ line, way, label }: Drawn, to: Point, pixel: number) {
    const near = nearestOn(way, to);
    const box = label!.getBBox();
    setAttributes(label!, {
        transform: `translate(${near.at.x - box.x - box.width / 2} ${near.at.y - box.y - box.height / 2})`,
        stroke: 'currentColor',
        'stroke-width': pixel,
    });
    return lineChange(line, 'label-at', shareText(near.share));
}

/** The piece after the first turn taken from `was` to `to`: a round length of the page's unit. */
function followTurn(d: Drawn, was: Point, to: Point) {
    const { toward, length } = d.piece!;
    const asked = (to.x - was.x) * toward.x + (to.y - was.y) * toward.y;
    const by = Math.max(asked, SIDE / 2 - length);
    d.draw(movedPiece(d.way, by));
    const { width, height } = d.inst.context.graph.pages[d.line.page]!;
    const unit = bareUnit(...lengthTexts([width, height]));
    return lineChange(d.line, 'turn-at', draggedLength(undefined, length + by, unit));
}

/** End `part` taken to `at`, a point of the page: to the object there, of `candidates`, or to that
 * place; null for an end at a place going to another. */
function followEnd(
    { inst, line, world, way, draw }: Drawn,
    part: LineEndName,
    at: Point,
    pixel: number,
    candidates: ReturnType<typeof lineTargets>,
) {
    const ends = { from: way[0]!, to: way.at(-1)! };
    const other = part === 'from' ? 'to' : 'from';
    const target = targetAt(candidates, at, pixel, {
        at: onPage(world, ends[other]),
        key: line.line?.[other]?.object,
    });
    showTargets(inst, line.page, { [part]: target }, pixel);
    const { x, y } = target ? toLocal(world, target.at.x, target.at.y) : toLocal(world, at.x, at.y);
    draw(part === 'from' ? [{ x, y }, ends.to] : [ends.from, { x, y }]);
    if (!target && part === 'to' && !line.line?.to) return null;
    const place = (v: number) => inchesOf(grid(Math.round(v * STEPS)));
    return tieChange([objectKey(line)], part, target?.end ?? [place(x), place(y)]);
}

export function lineEnds(
    inst: Installation,
    line: Graphic,
    layer: SVGGElement,
    box: Box,
    world: Matrix | null,
    corner: SVGRectElement,
    paths: readonly SVGPathElement[],
) {
    const way = lineWay(inst.context.graph, inst.pages[line.page]!, line, box);
    const piece = movablePiece(way);
    const { draw, remove } = lineHandles(inst, layer, corner, paths, piece);
    const label = layer.querySelector<SVGRectElement>('[data-publishing-line-part="label"]');
    const drawn: Drawn = { inst, line, world, way, piece, label, draw };
    draw(way);
    let candidates: ReturnType<typeof lineTargets> | null = null;
    return {
        /** Takes `part` to `at`, a point of the page, from `from`: drawn there, and the change that
         * puts it there; null where none of its own does. */
        follow(part: LinePart, from: Point, at: Point, pixel: number) {
            const to = toLocal(world, at.x, at.y);
            // What a drag gives is always a length or a share the line takes.
            if (part === 'label') return followLabel(drawn, to, pixel) as PublishingChange;
            if (part === 'turn')
                return followTurn(drawn, toLocal(world, from.x, from.y), to) as PublishingChange;
            candidates ??= lineTargets(inst, line.page, line);
            return followEnd(drawn, part, at, pixel, candidates);
        },
        /** Draws the line where it stands, moved by (dx, dy) steps, nothing shown under its ends. */
        rest(dx = 0, dy = 0) {
            candidates = null;
            showTargets(inst, line.page, {}, 1);
            if (label) setAttributes(label, { transform: null, stroke: 'none' });
            draw(way.map(({ x, y }) => ({ x: x + dx / STEPS, y: y + dy / STEPS })));
        },
        remove() {
            showTargets(inst, line.page, {}, 1);
            remove();
        },
    };
}
export type LineEnds = ReturnType<typeof lineEnds>;
