import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { createEvents } from '../../state/events';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from './context';
import { createStatusBar } from './status_bar';

// The status bar over a registry that records what it runs and shows the zoom's keys as the View
// menu does.
function statusBar(root: HTMLElement) {
    const { store } = createStore(initialState());
    const ran: string[] = [];
    const keys: Record<string, string> = { 'view.zoom-in': 'Ctrl++', 'view.zoom-out': 'Ctrl+-' };
    const commands = {
        run: (id: string) => ran.push(id),
        title: () => '',
        disabled: () => '',
        present: (id: string) => ({ shortcut: keys[id] ?? '' }),
    };
    const ui = { store, events: createEvents(), commands } as unknown as UiContext;
    const bar = createStatusBar(ui);
    root.append(bar.root);
    const part = (test: string) => bar.root.querySelector<HTMLElement>(`[data-test="${test}"]`)!;
    return { bar, ran, part };
}

test('the status bar steps the pages from arrows beside the page, shown while there are pages', (root) => {
    const { bar, ran, part } = statusBar(root);
    try {
        const stepper = part('status.page').parentElement!;
        assert.equal(getComputedStyle(stepper).display, 'none', 'no pages, no arrows');
        part('status.page').textContent = 'Page 2 of 3';
        assert.equal(getComputedStyle(stepper).display, 'flex', 'shown with pages');
        assert.equal(
            [...stepper.children]
                .map((e) => e.getAttribute('aria-label') ?? e.textContent)
                .join('|'),
            'Previous Page|Page 2 of 3|Next Page',
            'the page between its arrows',
        );
        part('status.previous-page').click();
        part('status.next-page').click();
        assert.equal(ran.join(), 'view.previous-page,view.next-page', 'each runs its command');
    } finally {
        bar.destroy();
        bar.root.remove();
    }
});

test('the zoom names the keys that step it in its tooltip', (root) => {
    const { bar, part } = statusBar(root);
    try {
        assert.equal(
            part('view.zoom').dataset.tooltip,
            'Zoom (Ctrl++, Ctrl+-)',
            'the keys of Zoom In and Zoom Out',
        );
    } finally {
        bar.destroy();
        bar.root.remove();
    }
});
