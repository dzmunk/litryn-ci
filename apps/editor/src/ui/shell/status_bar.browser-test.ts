import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { createEvents } from '../../state/events';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from './context';
import { createStatusBar } from './status_bar';

test('the status bar steps the pages from arrows beside the page, shown while there are pages', (root) => {
    const { store } = createStore(initialState());
    const ran: string[] = [];
    const commands = { run: (id: string) => ran.push(id), title: () => '', disabled: () => '' };
    const ui = { store, events: createEvents(), commands } as unknown as UiContext;
    const bar = createStatusBar(ui);
    root.append(bar.root);
    try {
        const part = (test: string) =>
            bar.root.querySelector<HTMLElement>(`[data-test="${test}"]`)!;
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
