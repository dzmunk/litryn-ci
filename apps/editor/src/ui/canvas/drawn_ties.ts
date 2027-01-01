// What a line being drawn is tied to, shown while it is drawn (the Line tool): the object under its
// start and the one under its end (line_target.ts).
import { STEPS } from '../../edits/geometry';
import type { Installation } from './installation';
import { lineTargets, showTargets, targetAt, targetsOf } from './line_target';

/** Where a drag is on a page, in a gesture's steps. */
export type Point = { x: number; y: number };
/** The page a line is drawn on, and what a line may go to there, read when its first point is asked
 * for; none for another tool, or in text. */
export interface Ground {
    page: number;
    targets?: ReturnType<typeof lineTargets>;
}

export const inches = ({ x, y }: Point) => ({ x: x / STEPS, y: y / STEPS });

/** What a line from `start` to `end` is tied to on the page, or with no `end` what it would start
 * at; `shown` there. Null for another tool, and in text. */
export function lineTies(
    inst: Installation,
    s: Ground,
    start: Point,
    end: Point | null,
    pixel: number,
    shown = true,
) {
    if (inst.context.tool !== 'line' || inst.context.graph.pages[s.page]?.flow != null) return null;
    s.targets ??= lineTargets(inst, s.page, null);
    if (!s.targets.length) return null;
    const at = inches(start);
    const ties = end
        ? targetsOf(s.targets, at, inches(end), pixel)
        : { from: targetAt(s.targets, at, pixel), to: null };
    if (shown) showTargets(inst, s.page, ties, pixel);
    return ties;
}
