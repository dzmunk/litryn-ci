// An object keeps part of itself on its page, enough to see and press it (EDITOR_APP "Objects stay
// on their page"). A drag or an arrow key with Select moves it at most so far that a quarter inch
// of it, or all of it where it is smaller, stays within the page across and down; a move back
// toward the page is taken as asked. A value typed in Properties or Source is written as typed:
// Problems names an object of a page's own it puts wholly off its page (4005), and its Bring onto
// Page moves it the least way that puts it whole on its page, written as a drag of it writes.
import {
    cropWorld,
    fittingGroup,
    moveWorld,
    objectKey,
    STEPS,
    worldOf,
    type Matrix,
} from './geometry';
import { objectChange, translation, type CanvasChoice, type CanvasObject } from './object_change';
import { refusal } from '../messages/say';
import type { ExactInches, Gesture, PublishingChange, PublishingState } from '../protocol';

/** How much of an object, in inches, a move leaves on its page across and down. */
export const KEPT_ON_PAGE = 1 / 4;

export type Extent = { x: number; y: number; width: number; height: number };
type Point = { x: number; y: number };
type Size = { width: number; height: number };

/** The bounds on its page of `box` drawn under `m` (none: the page's own coordinates): its four
 * corners mapped, a box written with a negative width or height (a line's run) included. */
export function pageExtent(box: Extent, m: Matrix | null): Extent {
    const corners = [
        [box.x, box.y],
        [box.x + box.width, box.y],
        [box.x, box.y + box.height],
        [box.x + box.width, box.y + box.height],
    ].map(([x, y]) =>
        m ? { x: m.a * x! + m.c * y! + m.e, y: m.b * x! + m.d * y! + m.f } : { x: x!, y: y! },
    );
    const xs = corners.map((p) => p.x),
        ys = corners.map((p) => p.y);
    const x = Math.min(...xs),
        y = Math.min(...ys);
    return { x, y, width: Math.max(...xs) - x, height: Math.max(...ys) - y };
}

/** How far, in inches on the page, an object standing at `extent` on a page of `size` may move of
 * the `travel` asked: on each axis no farther than leaves KEPT_ON_PAGE of it (all of it where it
 * or the page is smaller) on the page. One standing farther off already goes on toward the page
 * and no farther away. */
export function keptTravel(extent: Extent, size: Size, travel: Point) {
    const axis = (start: number, length: number, page: number, asked: number) => {
        const kept = Math.min(KEPT_ON_PAGE, length, page);
        const least = Math.min(0, kept - start - length),
            most = Math.max(0, page - kept - start);
        return Math.min(most, Math.max(least, asked));
    };
    return {
        x: axis(extent.x, extent.width, size.width, travel.x),
        y: axis(extent.y, extent.height, size.height, travel.y),
    };
}

/** Where on a page of `size` an object of `extent`'s size lands, its top left asked at `at`: as near
 * as keeps KEPT_ON_PAGE of it (all of it where it or the page is smaller) on the page. */
export function keptOn(extent: Extent, size: Size, at: Point): Point {
    const axis = (start: number, length: number, page: number) => {
        const kept = Math.min(KEPT_ON_PAGE, length, page);
        return Math.min(page - kept, Math.max(kept - length, start));
    };
    return { x: axis(at.x, extent.width, size.width), y: axis(at.y, extent.height, size.height) };
}

/** Where a move that started at `from` and reaches `to` on the page stops: as far as keptTravel
 * lets the object at `extent` go. */
export function keptPoint(extent: Extent, size: Size, from: Point, to: Point): Point {
    const t = keptTravel(extent, size, { x: to.x - from.x, y: to.y - from.y });
    return { x: from.x + t.x, y: from.y + t.y };
}

/** Half a hundredth of an inch, the smallest step a length is written in: a place nearer than this
 * is the same place written, whatever its unit. */
const SAME_PLACE = STEPS / 200;

/** An arrow's steps (`dx`, `dy`), in the coordinates `m` maps onto the page (only its turn and scale
 * count), cut to what keptTravel lets the object at `extent` move, never past it, and how they are
 * written: whole steps of the length's unit, or, cut, as a drag that far, since the edge is where
 * it then goes. */
export function keptSteps(
    extent: Extent,
    size: Size,
    m: Matrix | null,
    dx: number,
    dy: number,
): { dx: number; dy: number; given: Gesture } {
    const [a, b, c, d] = m ? [m.a, m.b, m.c, m.d] : [1, 0, 0, 1];
    const asked = { x: (a * dx + c * dy) / STEPS, y: (b * dx + d * dy) / STEPS };
    const kept = keptTravel(extent, size, asked);
    if (kept.x === asked.x && kept.y === asked.y) return { dx, dy, given: 'nudged' };
    const left = (v: number) => (Math.abs(v) < SAME_PLACE ? 0 : Math.trunc(v));
    const { x, y } = local(a, b, c, d, kept);
    return { dx: left(x * STEPS), dy: left(y * STEPS), given: 'dragged' };
}

/** The matrix a move of `object` is written in, onto its page: its parent's, or an image's
 * fitting group's parent's where that group is what moves (object_change.ts). */
export function moveMatrix(graph: PublishingState, object: CanvasChoice) {
    const mover = 'digest' in object ? (fittingGroup(graph, object) ?? object.node) : object.node;
    return moveWorld(graph, mover);
}

/** The key of the page's own top-level object whose call holds `from` (where Problems names it),
 * or null. */
export function offPageKey(graph: PublishingState, from: number) {
    const at = graph.nodes.findIndex(
        (n) =>
            !n.depth &&
            graph.owners[n.owner]?.kind === 'page' &&
            n.reveal.start <= from &&
            from < n.reveal.start + n.reveal.length,
    );
    return at < 0 ? null : objectKey({ id: graph.nodes[at]!.id, node: at });
}

/** The change that brings the page's own object `key` names back onto its page: moved the least way
 * that puts it whole on the page, or, larger than the page, its top left to the page's on that
 * axis. Its bounds are those of the frames, shapes and pictures it is or holds, as they write
 * them. */
export function ontoPage(graph: PublishingState, key: string): PublishingChange {
    const at = key.startsWith('#')
        ? Number(key.slice(1))
        : graph.nodes.findIndex((n) => n.id === key);
    const node = graph.nodes[at];
    const leaves: CanvasObject[] = node
        ? [...graph.frames, ...graph.graphics, ...graph.images].filter(
              (o) => o.node !== null && o.node >= at && o.node < node.end,
          )
        : [];
    const page = graph.pages[leaves[0]?.page ?? -1];
    if (!node || !page) throw refusal('canvas.onto-page-unknown');
    const extent = leaves.map((o) => leafExtent(graph, o)).reduce(union);
    const travel = {
        x: onto(extent.x, extent.width, inches(page.width)),
        y: onto(extent.y, extent.height, inches(page.height)),
    };
    if (!travel.x && !travel.y) throw refusal('canvas.on-page');
    const self = leaves.find((o) => o.node === at);
    const m = self ? moveMatrix(graph, self) : moveWorld(graph, at);
    const [a, b, c, d] = m ? [m.a, m.b, m.c, m.d] : [1, 0, 0, 1];
    // At least so far, to a whole step of its own unit, so nothing of it stays past the page's edge.
    const steps = local(a, b, c, d, travel);
    const whole = (v: number) => Math.sign(v) * Math.max(1, Math.floor(Math.abs(v * STEPS) + 1e-6));
    const dx = whole(steps.x),
        dy = whole(steps.y);
    const move = self ? objectChange(self, graph, dx, dy, false) : translation(key, dx, dy);
    return { ...move, given: 'reached' };
}

const inches = (q: ExactInches & { negative?: boolean }) =>
    ((q.negative ? -1 : 1) * Number(q.numerator)) / Number(q.denominator);

/** A frame's, shape's or picture's bounds on its page, from what it writes: a picture's box in
 * its crop space, a shaped frame's from its outline's start. */
function leafExtent(graph: PublishingState, o: CanvasObject) {
    if ('digest' in o) {
        const [x, y, width, height] = o.window.map(inches);
        return pageExtent({ x: x!, y: y!, width: width!, height: height! }, cropWorld(graph, o));
    }
    const [x, y, width, height] = o.lengths.map((q) => (q ? inches(q) : 0));
    const shift =
        'story' in o && o.frameShape
            ? o.frameShape.offset.map((v) => Number(BigInt(v)) / 4294967296)
            : [0, 0];
    const box = { x: x! + shift[0]!, y: y! + shift[1]!, width: width ?? 0, height: height ?? 0 };
    return pageExtent(box, worldOf(graph, o.node));
}

/** The bounds holding both `a` and `b`. */
export function union(a: Extent, b: Extent): Extent {
    const x = Math.min(a.x, b.x),
        y = Math.min(a.y, b.y);
    return {
        x,
        y,
        width: Math.max(a.x + a.width, b.x + b.width) - x,
        height: Math.max(a.y + a.height, b.y + b.height) - y,
    };
}

/** The least travel along one axis that puts `start` to `start + length` within a page of `size`;
 * one longer than the page goes to its start. */
function onto(start: number, length: number, size: number) {
    if (length >= size || start < 0) return -start;
    return start + length > size ? size - start - length : 0;
}

/** A travel on the page in the coordinates a matrix's turn and scale (a, b, c, d) map onto it. */
function local(a: number, b: number, c: number, d: number, travel: Point) {
    const det = a * d - b * c;
    if (!det) throw refusal('edits.flat-object');
    return { x: (d * travel.x - c * travel.y) / det, y: (a * travel.y - b * travel.x) / det };
}
