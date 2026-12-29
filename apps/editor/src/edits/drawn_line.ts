// A line drawn with the Line tool, as the drawing tool hands it over (ui/canvas/draw_tool.ts
// lineProposal): the box it swept and the run it took, in a gesture's steps. On a page a line runs
// any way; in text one drawn other than down and right is held in a group sized to it, which the
// session writes with it (publishing.ts `createObject`).

/** A line drawn on a page, which runs any way: from where the drag began (x, y of the box it
 * swept, in steps) as far as it went (the run dx, dy). */
export function pageLineBox(bounds: readonly number[]) {
    const [x, y, , , dx, dy] = bounds as [number, number, number, number, number, number];
    return [x + (dx < 0 ? -dx : 0), y + (dy < 0 ? -dy : 0), dx, dy];
}
