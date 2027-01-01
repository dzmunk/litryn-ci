// A line drawn with the Line tool, as the drawing tool hands it over (ui/canvas/draw_tool.ts
// lineProposal): the box it swept and the run it took, in a gesture's steps. On a page a line runs
// any way; in text one drawn other than down and right is held in a group sized to it, which the
// session writes with it (publishing.ts `createObject`).

import type { PublishingChange, SignedInches } from '../protocol';
import { grid, inches, inchesOf } from './geometry';
import { type LineEndName, readEnd } from './line_way';

/** Where a line drawn starts and ends: an object as its option spells it, or a place of the page in
 * a gesture's steps. */
export type DrawnEnds = Record<LineEndName, string | [number, number]>;

/** The objects a line drawn between `ends` is tied to. */
export const tiedTo = (ends?: DrawnEnds) =>
    Object.values(ends ?? {}).flatMap((end) =>
        typeof end === 'string' ? [readEnd(end).object] : [],
    );

type Shape = Extract<PublishingChange, { kind: 'graphic-edit' }>['shape'];

/** The change that writes the shape drawn on the page `pageId`, unpainted, so that it draws its
 * default 1pt black line (LANGUAGE §5): at the `place` swept, or for a line from or to an object
 * between its `ends`. */
export function drawnGraphic(
    pageId: string,
    shape: Shape,
    place: SignedInches[],
    ends?: DrawnEnds,
): PublishingChange {
    const end = (to: DrawnEnds['from']) =>
        typeof to === 'string'
            ? to
            : (to.map((v) => inchesOf(grid(v))) as [SignedInches, SignedInches]);
    if (ends)
        return {
            kind: 'page-tree',
            action: 'tie',
            ids: [],
            target: pageId,
            from: end(ends.from),
            to: end(ends.to),
        };
    const width = { ...inches(shape === 'line' ? '1/72' : '0'), negative: false };
    return {
        kind: 'graphic-edit',
        operation: 'create',
        graphicId: '',
        pageId,
        shape,
        lengths: [...place, width],
        rgb: [0, 0, 0],
    };
}

/** A line drawn on a page, which runs any way: from where the drag began (x, y of the box it
 * swept, in steps) as far as it went (the run dx, dy). */
export function pageLineBox(bounds: readonly number[]) {
    const [x, y, , , dx, dy] = bounds as [number, number, number, number, number, number];
    return [x + (dx < 0 ? -dx : 0), y + (dy < 0 ? -dy : 0), dx, dy];
}
