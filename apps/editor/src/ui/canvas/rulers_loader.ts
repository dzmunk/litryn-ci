// The rulers' code (rulers.ts) loads at the first tool they stand beside, Select objects or a
// drawing tool: the first view, with the Text tool, builds nothing of theirs, and the page frame's
// pane keeps their margins either way, so nothing on the pages moves when they come.
import { loadPart } from '../../state/code_parts';
import type { UiContext } from '../shell/context';

/** Puts the rulers in `pane` once a tool that shows them is first shown, shown then for the tool
 * shown when their code has come; code that could not load is loaded again at the next such tool. */
export function rulersOnFirstUse(ui: UiContext, pane: HTMLElement) {
    let tool = '';
    let loading: Promise<void> | null = null;
    const stop = ui.events.on('tool-shown', (shown) => {
        tool = shown;
        if (loading || shown === 'text' || shown === '') return;
        loading = loadPart(() => import('./rulers')).then(
            (part) => {
                stop();
                part.createRulers(ui, pane, tool);
            },
            () => void (loading = null),
        );
    });
}
