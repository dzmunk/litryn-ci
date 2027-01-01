// The way a line goes (LANGUAGE §5 "Lines with right angles"): its points as native painted it, a
// rounded corner as the corner it rounds, and the places along it a drag of its label or of its
// first turn gives.
export type Point = { x: number; y: number };

/** The points of a painted line `d` (`M`, `L` and `C` with their numbers between spaces), from
 * `start` to `end`: an arrowhead or a label leaves out a part of the line, not of its way. */
export function wayPoints(d: string, start: Point, end: Point): Point[] {
    const words = d.split(' ').filter(Boolean);
    const points: Point[] = [];
    const read = (at: number) => ({ x: Number(words[at]), y: Number(words[at + 1]) });
    for (let at = 0; at < words.length; ) {
        const verb = words[at++];
        if (verb === 'C') {
            const from = points.at(-1)!,
                toward = read(at),
                to = read(at + 4);
            const level = Math.abs(toward.y - from.y) < Math.abs(toward.x - from.x);
            points.push(level ? { x: to.x, y: from.y } : { x: from.x, y: to.y }, to);
            at += 6;
        } else if (verb === 'M' || verb === 'L') {
            points.push(read(at));
            at += 2;
        }
    }
    const way = [start, ...points.slice(1, -1), end];
    return way.filter((p, i) => !i || i === way.length - 1 || turns(way[i - 1]!, p, way[i + 1]!));
}

/** Whether the way turns at `p`, between `a` and `b`. */
const turns = (a: Point, p: Point, b: Point) =>
    Math.abs((p.x - a.x) * (b.y - p.y) - (p.y - a.y) * (b.x - p.x)) > 1e-6;

const apart = (a: Point, b: Point) => Math.hypot(b.x - a.x, b.y - a.y);

/** The place of `way` nearest `at`: how far along it is, as a share of its length, and where. */
export function nearestOn(way: readonly Point[], at: Point) {
    let before = 0;
    let best = { far: Infinity, went: 0, at: way[0]! };
    for (let k = 1; k < way.length; ++k) {
        const [a, b] = [way[k - 1]!, way[k]!];
        const length = apart(a, b);
        const along = length
            ? ((at.x - a.x) * (b.x - a.x) + (at.y - a.y) * (b.y - a.y)) / (length * length)
            : 0;
        const share = Math.min(1, Math.max(0, along));
        const p = { x: a.x + (b.x - a.x) * share, y: a.y + (b.y - a.y) * share };
        if (apart(p, at) < best.far)
            best = { far: apart(p, at), went: before + length * share, at: p };
        before += length;
    }
    return { share: before ? best.went / before : 0, at: best.at };
}

/** A share of a line as its `label-at` spells it: whole percents. */
export const shareText = (share: number) => `${Math.round(share * 100)}%`;

/** The piece of `way` a drag moves sideways, the one after its first turn: its middle, the way it
 * goes on, and how far from the line's start it turns. None on a way of fewer than three pieces,
 * whose turn its ends decide. */
export function movablePiece(way: readonly Point[]) {
    if (way.length < 4) return null;
    const [start, a, b] = [way[0]!, way[1]!, way[2]!];
    const length = apart(start, a);
    return {
        middle: { x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 },
        toward: { x: (a.x - start.x) / length, y: (a.y - start.y) / length },
        length,
    };
}

/** `way` with that piece `by` farther from the start. */
export function movedPiece(way: readonly Point[], by: number): Point[] {
    const { toward } = movablePiece(way)!;
    const moved = (p: Point) => ({ x: p.x + toward.x * by, y: p.y + toward.y * by });
    return way.map((p, k) => (k === 1 || k === 2 ? moved(p) : p));
}

/** `way` as an SVG path's data. */
export const wayData = (way: readonly Point[]) =>
    `M${way.map(({ x, y }) => `${x} ${y}`).join('L')}`;
