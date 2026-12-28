// The workspace frame: the workspace, whether it shows rulers, the theme and the caret's settings the
// store names, written on the page's body and root, where the regions' layout reads them. Write hides
// the tools rail and Properties' layout sections; Design shows them; Review adds the problems under
// the canvas. The page keeps its place as the workspace changes the pane round it.
import './frame.css';
import { rulersShown } from '../../state/workspace_state';
import { keepMiddle } from '../canvas/pinch';
import type { UiContext } from './context';

export function createWorkspaceFrame(ui: UiContext, body: HTMLElement, root: HTMLElement) {
    const unwatch = [
        ui.store.watch(
            (s) => s.workspace.workspace,
            (name) => {
                // The first of the change's watchers: the others change the panes after it.
                const frame = body.querySelector<HTMLIFrameElement>('#native-frame');
                if (frame && body.dataset.workspace) keepMiddle(frame);
                body.dataset.workspace = name;
            },
        ),
        // The notice over the pages stands under the top ruler, which is laid out later.
        ui.store.watch(
            (s) => rulersShown(s.workspace),
            (shown) => void body.toggleAttribute('data-rulers', shown),
        ),
        // View › Steady Caret: Source's caret (its theme) and the page's (which hears the event)
        // stop blinking. Typing (core/typing_rest.ts) holds both solid until it rests.
        ui.store.watch(
            (s) => s.workspace.steadyCaret,
            (steady) => {
                if (steady) root.dataset.caret = 'steady';
                else root.removeAttribute('data-caret');
                window.dispatchEvent(new Event('litryn-caret'));
            },
        ),
        // View › Animate Caret off: no glide, and a blink without a fade.
        ui.store.watch(
            (s) => s.workspace.animateCaret,
            (animate) => {
                if (animate) root.removeAttribute('data-caret-motion');
                else root.dataset.caretMotion = 'off';
                window.dispatchEvent(new Event('litryn-caret'));
            },
        ),
        // System leaves the choice to the system's preference (tokens.css).
        ui.store.watch(
            (s) => s.workspace.theme,
            (theme) => {
                if (theme === 'system') root.removeAttribute('data-theme');
                else root.dataset.theme = theme;
            },
        ),
    ];
    return { destroy: () => unwatch.forEach((stop) => stop()) };
}
