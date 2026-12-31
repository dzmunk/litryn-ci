// The shell: the menu bar, the action bar, the status bar and the workspace frame.
// The root mounts their elements into the page's regions; today's panels stay in the regions
// between them until components replace them.
import { showTooltips } from '../kit/tooltip';
import { createActionBar } from './action_bar';
import type { UiContext } from './context';
import { createWorkspaceFrame } from './frame';
import { createMenuBar } from './menu_bar';
import { createStatusBar } from './status_bar';

export function createShell(ui: UiContext, body: HTMLElement, root: HTMLElement) {
    const menuBar = createMenuBar(ui);
    const actionBar = createActionBar(ui);
    const statusBar = createStatusBar(ui);
    const frame = createWorkspaceFrame(ui, body, root);
    const tooltips = showTooltips(body.ownerDocument);
    return {
        menuBar,
        actionBar,
        statusBar,
        destroy() {
            for (const part of [menuBar, actionBar, statusBar, frame, tooltips]) part.destroy();
        },
    };
}
export type Shell = ReturnType<typeof createShell>;
