// The canvas's view (View menu, status bar): the zoom and its steps, Fit Page and Fit Width,
// Previous and Next Page, which scroll the canvas to a page's top, and its rulers. Ctrl++ and Ctrl+-
// step the zoom from anywhere in the editor, the keypad's keys too; Ctrl+= (with Shift or not) zooms
// in where no caret is, being Subscript (Superscript) in text.
import { documentCommand as command } from './document_commands';
import type { CommandSpec, ZoomChoice } from './registry';

const application = 'application' as const;
/** The canvas scales the zoom menu offers, which Zoom In and Zoom Out step through; the first
 * and last bound every zoom (10% to 800%), a pinch's and a fit's too (zoomBounded). */
export const ZOOM_SCALES = [0.1, 0.25, 0.5, 0.75, 1, 1.25, 1.5, 2, 3, 4, 6, 8] as const;
/** The commands on the keys a browser zooms itself with (Ctrl++, Ctrl+-, Ctrl+0): they act in the
 * document's name too, which takes every other key as typed, so the browser never zooms the
 * editor. */
export const ZOOM_COMMANDS: ReadonlySet<string> = new Set([
    'view.zoom-in',
    'view.zoom-out',
    'view.fit-page',
    'view.actual-size',
]);
const zoomStep = (
    id: string,
    label: string,
    spec: { menuTest: string; keys: readonly string[] },
    direction: 1 | -1,
): CommandSpec => ({
    id,
    label,
    scope: application,
    shows: false,
    ...spec,
    run: (context) => {
        const now = context.state().workspace.zoom;
        const next =
            direction > 0
                ? ZOOM_SCALES.find((scale) => scale > now + 1e-6)
                : [...ZOOM_SCALES].reverse().find((scale) => scale < now - 1e-6);
        if (next !== undefined) context.zoom(next);
    },
});
/** A View item each workspace keeps on or off for itself. */
export const ofWorkspace = (
    spec: { label: string; menuTest: string },
    name: 'rulers' | 'wrapSource',
): CommandSpec => ({
    ...spec,
    id: spec.menuTest,
    scope: application,
    shows: false,
    checked: ({ workspace }) => workspace[name][workspace.workspace],
    run: (context) => {
        const { workspace, [name]: each } = context.state().workspace;
        context.workspace.set({ [name]: { ...each, [workspace]: !each[workspace] } });
    },
});
export const canvasViewSpecs: readonly CommandSpec[] = [
    {
        id: 'view.zoom',
        label: 'Zoom',
        scope: application,
        shows: false,
        run: (context, value) => context.zoom(value as ZoomChoice),
    },
    zoomStep(
        'view.zoom-in',
        'Zoom In',
        { menuTest: 'menu.zoom-in', keys: ['Ctrl++', 'Ctrl+=', 'Ctrl+Shift+='] },
        1,
    ),
    zoomStep('view.zoom-out', 'Zoom Out', { menuTest: 'menu.zoom-out', keys: ['Ctrl+-'] }, -1),
    {
        id: 'view.actual-size',
        label: '100%',
        menuTest: 'menu.actual-size',
        scope: application,
        shows: false,
        keys: ['Ctrl+Alt+0'],
        run: (context) => context.zoom(1),
    },
    {
        id: 'view.previous-page',
        label: 'Previous Page',
        scope: application,
        shows: false,
        menuTest: 'menu.previous-page',
        run: (context) => context.stepPage(-1),
    },
    {
        id: 'view.next-page',
        label: 'Next Page',
        scope: application,
        shows: false,
        menuTest: 'menu.next-page',
        run: (context) => context.stepPage(1),
    },
    {
        id: 'view.fit-page',
        label: 'Fit Page',
        scope: application,
        shows: false,
        keys: ['Ctrl+0'],
        checked: (state) => state.workspace.fit === 'page',
        run: (context) => context.zoom('page'),
    },
    command(
        'view.fit-width',
        'Fit Width',
        (context) => {
            context.zoom('width');
            context.services.focusEditor();
        },
        { shows: false, checked: (state) => state.workspace.fit === 'width' },
    ),
    // No key: the browsers keep Ctrl+R.
    ofWorkspace({ label: 'Rulers', menuTest: 'view.rulers' }, 'rulers'),
];
