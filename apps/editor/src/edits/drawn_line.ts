// A line drawn with the Line tool, as the drawing tool hands it over (ui/canvas/draw_tool.ts
// lineProposal): the box it swept and the run it took, in 1/64 inch. On a page a line runs any way;
// in text the engine writes it running down and right only, and one drawn otherwise is turned to
// the run drawn afterwards (edits/line_group.ts, object.line-in-group).
import type { LineMove } from './line_group.ts';

/** The span of `after` an edit of `before` wrote: from the first byte they differ at to the last. */
export function writtenSpan(before: string, after: string) {
    let start = 0;
    while (start < before.length && before[start] === after[start]) ++start;
    let tail = 0;
    while (
        tail < before.length - start &&
        before[before.length - 1 - tail] === after[after.length - 1 - tail]
    )
        ++tail;
    return { start, end: after.length - tail };
}

/** A line drawn in text across, up or left, as the move from the box the engine wrote it in
 * (`bounds`: x, y, width, height, then the run dx, dy drawn, in 1/64 inch) to the run drawn. */
export function drawnLineMove(bounds: readonly number[]): LineMove {
    const [x, y, width, height, dx, dy] = bounds.map((n) => n / 64) as number[];
    const from = { x: dx! < 0 ? x! - dx! : x!, y: dy! < 0 ? y! - dy! : y! };
    return {
        sx: from.x - x!,
        sy: from.y - y!,
        ex: from.x + dx! - (x! + width!),
        ey: from.y + dy! - (y! + height!),
    };
}

/** A line drawn on a page, which runs any way: from where the drag began (x, y of the box it
 * swept, in 1/64 inch) as far as it went (the run dx, dy). */
export function pageLineBox(bounds: readonly number[]) {
    const [x, y, , , dx, dy] = bounds as [number, number, number, number, number, number];
    return [x + (dx < 0 ? -dx : 0), y + (dy < 0 ? -dy : 0), dx, dy];
}
