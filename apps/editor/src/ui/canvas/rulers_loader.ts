// The rulers' code (rulers.ts) loads once a workspace shows them: at the start half a second after
// the first pages are shown, in a moment the browser has free, so that neither the first paint nor a
// first letter typed at once waits for it. The rulers move nothing on the pages when they come.
import { loadPart } from '../../state/code_parts';
import { rulersShown } from '../../state/workspace_state';
import type { UiContext } from '../shell/context';

/** How long the first pages have the browser to themselves, in milliseconds. */
const FIRST = 500;

/** The next moment the browser has free, within a second; at once in one that does not say. */
const free = () =>
    new Promise<unknown>((run) =>
        'requestIdleCallback' in globalThis ? requestIdleCallback(run, { timeout: 1000 }) : run(0),
    );

/** Lays the rulers over the page frame in `pane` once they are shown: code that could not load is
 * loaded again when they are next turned on. */
export function rulersOnFirstUse(ui: UiContext, pane: HTMLElement) {
    let loading: Promise<void> | null = null;
    const started = new Promise((pages) =>
        ui.store.watch(
            (s) => s.publication.id !== null,
            (shown) => void (shown && setTimeout(pages, FIRST)),
        ),
    );
    const load = () =>
        loadPart(() => import('./rulers')).then(
            (part) => {
                stop();
                part.createRulers(ui, pane);
            },
            () => void (loading = null),
        );
    const stop = ui.store.watch(
        (s) => rulersShown(s.workspace),
        (wanted) => {
            if (wanted) loading ??= started.then(free).then(load);
        },
    );
}
