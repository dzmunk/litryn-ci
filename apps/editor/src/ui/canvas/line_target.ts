// What a line's end goes to where the pointer is (EDITOR_APP "Lines between objects"): the nearest
// of an object's eight points within eight pixels of it, else the object it is inside of, which the
// line then meets at its edge; else a place. The object found is outlined, and its point marked.
import { objectKey, onPage, toLocal, worldOf } from '../../edits/geometry';
import { wayData, type Point } from '../../edits/line_path';
import { LINE_ENDS, POINTS, type LineEndName } from '../../edits/line_way';
import type { PublishingState } from '../../protocol';
import type { Installation } from './installation';
import { objectBox } from './object_box';
import { setAttributes } from './svg';

type Graphic = PublishingState['graphics'][number];

/** An object a line can go to: its name as the line's option spells it, its nine points on the
 * page in the order of POINTS, and whether a point of the page is inside its box. */
interface Candidate {
    key: string;
    points: Point[];
    holds(at: Point): boolean;
}
/** Where an end goes: `end` as the option spells it, and the point of the page it is drawn to. */
export interface LineTarget {
    end: string;
    key: string;
    at: Point;
    marked: boolean;
    points: Point[];
}

/** How near a point of an object draws the end to it, in pixels. */
const NEAR = 8;

/** What line `own`, or a new one (null), may go to on page `page`, painted last first. What one
 * group holds is there as its own objects: a line goes to a box of a chart, not to the chart. */
export function lineTargets(inst: Installation, page: number, own: Graphic | null): Candidate[] {
    const { graph } = inst.context;
    const svg = inst.pages[page]!;
    const owner = own && graph.nodes[own.node]?.owner;
    return [...graph.frames, ...graph.graphics, ...graph.images]
        .filter((object) => {
            const node = object.node === null ? undefined : graph.nodes[object.node];
            return (
                object.page === page &&
                !!node &&
                !node.label &&
                !('generated' in object && object.generated) &&
                !('shape' in object && object.shape === 'line') &&
                (owner === null || node.owner === owner)
            );
        })
        .sort((a, b) => b.paint - a.paint)
        .map((object) => {
            const { x, y, width, height, shift } = objectBox(graph, svg, object);
            const [left, top] = [x + shift[0]!, y + shift[1]!];
            const world = worldOf(graph, object.node);
            return {
                key: objectKey(object),
                points: POINTS.map((_, k) =>
                    onPage(world, {
                        x: left + (width * (k % 3)) / 2,
                        y: top + (height * Math.floor(k / 3)) / 2,
                    }),
                ),
                holds(at: Point) {
                    const p = toLocal(world, at.x, at.y);
                    return p.x >= left && p.x <= left + width && p.y >= top && p.y <= top + height;
                },
            };
        });
}

/** What the end at `at` goes to, or null for the place itself: `pixel`, a pixel in the page's
 * inches; `other`, the place of the line's other end and the object that one is tied to. A line
 * drawn over a backdrop is not tied to it: an object that both ends are inside of takes neither. */
export function targetAt(
    candidates: readonly Candidate[],
    at: Point,
    pixel: number,
    other?: { at: Point; key?: string | undefined },
): LineTarget | null {
    const open = candidates.filter(({ key }) => key !== other?.key);
    let least = NEAR * pixel;
    let found: LineTarget | null = null;
    for (const { key, points } of open)
        for (const [k, p] of points.entries()) {
            const far = Math.hypot(p.x - at.x, p.y - at.y);
            if (POINTS[k] === 'center' || far > least || (found && far === least)) continue;
            least = far;
            found = { end: `${key}.${POINTS[k]}`, key, at: p, marked: true, points };
        }
    const inside = found
        ? undefined
        : open.find((candidate) => candidate.holds(at) && !(other && candidate.holds(other.at)));
    return inside
        ? { end: inside.key, key: inside.key, at, marked: false, points: inside.points }
        : found;
}

/** What both ends of a line from `start` to `end` go to. */
export function targetsOf(
    candidates: readonly Candidate[],
    start: Point,
    end: Point,
    pixel: number,
) {
    const from = targetAt(candidates, start, pixel, { at: end });
    return { from, to: targetAt(candidates, end, pixel, { at: start, key: from?.key }) };
}

/** Outlines what each end goes to on page `page`, and marks its point where it has one. */
export function showTargets(
    inst: Installation,
    page: number,
    targets: Partial<Record<LineEndName, LineTarget | null>>,
    pixel: number,
) {
    for (const end of LINE_ENDS) {
        const target = targets[end];
        const layer = inst.take(inst.pages[page]!, `line-target/${end}`, 'g');
        setAttributes(layer, {
            'data-publishing-line-target': target?.end ?? null,
            visibility: target ? null : 'hidden',
            'pointer-events': 'none',
        });
        if (!target) continue;
        const corners = [0, 2, 8, 6].map((k) => target.points[k]!);
        setAttributes(inst.take(layer, 'outline', 'path'), {
            d: `${wayData(corners)}Z`,
            fill: '#315cc71a',
            stroke: '#315cc7',
            'stroke-width': 1.5 * pixel,
        });
        setAttributes(inst.take(layer, 'point', 'circle'), {
            cx: target.at.x,
            cy: target.at.y,
            r: 4 * pixel,
            fill: '#315cc7',
            visibility: target.marked ? null : 'hidden',
        });
    }
}
