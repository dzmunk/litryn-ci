// What the canvas draws with from the workspace's view: View › Baseline Grid's lines and the zoom
// the pages are shown at, at which the bands round each page are drawn (page_edge.ts). A change of
// either draws the canvas again.
import type { EditorState } from '../../state/slices';
import { type Store, onChange } from '../../state/store';
import type { CanvasContext } from './installation';

/** The view the canvas draws with now. */
export function canvasView(
    store: Pick<Store<EditorState>, 'get'>,
): Pick<CanvasContext, 'gridLines' | 'zoom'> {
    const { baselineGrid, zoom } = store.get().workspace;
    return { gridLines: baselineGrid, zoom };
}

/** Runs `grid` when View › Baseline Grid is turned, the grid's screen-only lines being drawn with
 * every publication while shown, and `zoom` when the zoom changes. */
export function watchCanvasView(store: Store<EditorState>, grid: () => void, zoom: () => void) {
    onChange(store, (s) => s.workspace.baselineGrid, grid);
    onChange(store, (s) => s.workspace.zoom, zoom);
}
