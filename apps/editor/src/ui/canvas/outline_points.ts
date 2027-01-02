// The painted outlines of a rectangle or an ellipse while a drag resizes it: their points move and
// their strokes keep their width, dashes and corners, as the page paints them after the release.
import type { Box } from './free_drag';

export type OutlineShape = 'rectangle' | 'ellipse';
type Axis = (value: number) => number;
/** Where a resize takes a point of the box's own space. */
type PointMap = (x: number, y: number) => readonly [number, number];
type Affine = Pick<DOMMatrixReadOnly, 'a' | 'b' | 'c' | 'd' | 'e' | 'f'>;

const FIELDS = [
    ['x', 'width'],
    ['y', 'height'],
] as const;
/** Two painted coordinates nearer than this, in inches, are one. */
const SAME = 1e-6;

const numbers = (d: string) => d.split(' ').filter((word) => word && !'MLQCZ'.includes(word));

/** The outline `d`, as native writes it (each word apart), with every point put through `at`. */
export function mappedOutline(d: string, at: PointMap) {
    let x: number | null = null;
    const words: string[] = [];
    for (const word of d.split(' ')) {
        if (!word || 'MLQCZ'.includes(word)) words.push(word);
        else if (x === null) x = Number(word);
        else {
            words.push(at(x, Number(word)).join(' '));
            x = null;
        }
    }
    return words.join(' ');
}

/** `at`, of the space `space` maps an outline's own points into, for those points. */
export function through(space: Affine, at: PointMap): PointMap {
    const { a, b, c, d, e, f } = space;
    const det = a * d - b * c;
    return (x, y) => {
        const [u, v] = at(a * x + c * y + e, b * x + d * y + f);
        return [(d * (u - e) - c * (v - f)) / det, (a * (v - f) - b * (u - e)) / det];
    };
}

// An ellipse's curve scales with its box. What stands outside it (the room an outside stroke is
// clipped to) keeps its distance.
const stretched =
    (from: number, size: number, to: number, next: number): Axis =>
    (v) =>
        v <= from
            ? v - from + to
            : v >= from + size
              ? v - from - size + to + next
              : to + ((v - from) * next) / size;

/** How far the points of a rectangle reach in from its two sides along one axis, each from its
 * nearer side; null when one stands midway (a side that is all corner). */
function reach(values: number[], from: number, size: number) {
    let [low, high] = [0, 0];
    for (const v of values) {
        const [start, end] = [v - from, from + size - v];
        if (Math.abs(start - end) < SAME) return null;
        if (start < end) low = Math.max(low, start);
        else high = Math.max(high, end);
    }
    return low + high;
}

/** Where a resize of `box` to `next` takes the points of its `outlines`, all in the box's space.
 * A rectangle's points keep their distance to their nearer side, so its corners and edges keep
 * their size; when they no longer fit, all of them shrink alike. */
export function resizedPoints(
    shape: OutlineShape,
    outlines: readonly string[],
    box: Box,
    next: Box,
): PointMap {
    const values = outlines.flatMap(numbers).map(Number);
    const reached = FIELDS.map(([at, size], k) =>
        shape === 'rectangle'
            ? reach(
                  values.filter((_, i) => i % 2 === k),
                  box[at],
                  box[size],
              )
            : null,
    );
    const fit = Math.min(
        1,
        ...FIELDS.map(([, size], k) => {
            const inside = reached[k];
            return inside ? next[size] / inside : 1;
        }),
    );
    const [x, y] = FIELDS.map(([at, size], k): Axis => {
        const [from, extent, to, grown] = [box[at], box[size], next[at], next[size]];
        if (reached[k] === null) return stretched(from, extent, to, grown);
        return (v) =>
            v - from < from + extent - v
                ? to + (v - from) * fit
                : to + grown - (from + extent - v) * fit;
    });
    return (u, v) => [x!(u), y!(v)];
}
