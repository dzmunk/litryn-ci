import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { createEvents } from '../../state/events';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from './context';
import { createStatusBar } from './status_bar';

// The status bar over a registry that records what it runs and shows the zoom's keys as the View
// menu does.
function statusBar(root: HTMLElement) {
    const { store, writers } = createStore(initialState());
    const ran: unknown[] = [];
    const keys: Record<string, string> = { 'view.zoom-in': 'Ctrl++', 'view.zoom-out': 'Ctrl+-' };
    const commands = {
        run: (id: string, arg?: unknown) => ran.push(...(arg === undefined ? [id] : [id, arg])),
        title: () => '',
        disabled: () => '',
        present: (id: string) => ({ shortcut: keys[id] ?? '' }),
    };
    const ui = { store, events: createEvents(), commands } as unknown as UiContext;
    const bar = createStatusBar(ui);
    root.append(bar.root);
    const part = (test: string) => bar.root.querySelector<HTMLElement>(`[data-test="${test}"]`)!;
    return { bar, ran, part, writers };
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

test('the zoom says what it follows, and the scale that gives', async (root) => {
    const { bar, ran, part, writers } = statusBar(root);
    const follow = async (now: Parameters<typeof writers.workspace.set>[0]) => {
        writers.workspace.set(now);
        await Promise.resolve();
    };
    try {
        const list = part('view.zoom') as HTMLSelectElement;
        const shows = () => list.selectedOptions[0]!.textContent;
        const pressed = () =>
            ['view.fit-page', 'view.fit-width']
                .filter((name) => part(name).getAttribute('aria-pressed') === 'true')
                .join();
        await follow({ zoom: 0.7912, fit: 'page' });
        assert.equal(shows(), 'Fit page (79%)', 'the page whole');
        assert.equal(pressed(), 'view.fit-page', 'its button');
        await follow({ fit: 'width' });
        assert.equal(shows(), 'Fit width (79%)', 'its width');
        assert.equal(pressed(), 'view.fit-width', 'its button');
        // A pinch's scale is none of the list's.
        await follow({ fit: null });
        assert.equal(shows(), '79%', 'as it is');
        assert.equal(pressed(), '', 'neither button');
        await follow({ zoom: 1 });
        assert.equal(shows(), '100%', 'one of the list’s');
        part('view.fit-page').click();
        for (const value of ['page', '2']) {
            list.value = value;
            list.dispatchEvent(new Event('change'));
        }
        assert.equal(ran.join(), 'view.fit-page,view.zoom,page,view.zoom,2', 'what each asks');
    } finally {
        bar.destroy();
        bar.root.remove();
    }
});
