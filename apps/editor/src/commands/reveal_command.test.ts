import { test } from 'node:test';
import assert from 'node:assert/strict';
import { reveal } from './reveal_command';
import type { CommandContext } from './registry';

/** A Show on Page context over a page with `pending` pages left pending (PUBLISHING "Pending
 * pages"), whose place for the source caret is on a pending page when `onPending`. */
function setup(pending: boolean, onPending: boolean, shown = '7', stopless = false) {
    const said: string[] = [];
    const asked: string[] = [];
    let completions = 0;
    let complete = !pending;
    const page = {
        publication: 'token',
        identity: { publication: shown },
        pendingPages: () => (complete ? null : { exact: 2, pages: 9 }),
        revealSelection: () => complete || !onPending,
    };
    const context = {
        services: {
            session: {
                current: { document: '1', revision: '4', preview: 'current' },
                pending: [],
                busy: false,
                wantedRender: false,
                disconnected: false,
                waitSlot: async () => {},
                ask: async <T>(run: () => Promise<T>) => run(),
                completePages: async () => {
                    completions++;
                    complete = true;
                },
                // The publication the session adopted reaches the page.
                settled: async () => {
                    asked.push('settled');
                    page.identity.publication = '7';
                },
            },
            input: {
                continuation: { active: false },
                formatKey: '',
                refreshFormats: async () => {},
            },
            source: { composing: false, selection: () => ({ from: 5, to: 5 }) },
            publication: {
                frame: { contentWindow: { litrynPreview: page } },
                upToDate: () => true,
            },
            revealSubject: () => false,
            showFormats() {},
            showSource() {},
            usePane: (pane: string) => asked.push(`pane ${pane}`),
            post: async (route: string) => {
                asked.push(route);
                // The worker finds no stop for a place on a page still pending.
                if (stopless && !complete) return { status: 3 };
                return {
                    postSelection: { from: 5, to: 5 },
                    reveal: [, , , , '7', , , '1', '5', '5'],
                };
            },
        },
        notify: (text: string) => said.push(text),
    } as unknown as CommandContext;
    return { context, said, asked, completions: () => completions };
}

test('Show on Page to an exact page completes no pending page', async () => {
    const { context, said, asked, completions } = setup(true, false);
    await reveal(context, false);
    assert.equal(completions(), 0, 'its place is on an exact page');
    assert.deepEqual(asked, ['reveal', 'pane document']);
    assert.deepEqual(said, []);
});

test('Show on Page to a pending page completes every page, then asks again', async () => {
    const { context, said, asked, completions } = setup(true, true);
    await reveal(context, false);
    assert.equal(completions(), 1);
    assert.deepEqual(asked, ['reveal', 'pane document', 'reveal', 'pane document']);
    assert.deepEqual(said, []);
});

test('Show on Page found in a publication still on its way to the page shows it once there', async () => {
    // A completion adopted as the reveal was asked: the worker answers in publication 7 while the
    // page still shows 6.
    const { context, said, asked } = setup(false, false, '6');
    await reveal(context, false);
    assert.deepEqual(asked, ['reveal', 'settled', 'pane document']);
    assert.deepEqual(said, []);
});

test('Show on Page to a place the worker finds no stop for on a pending page completes every page', async () => {
    const { context, said, asked, completions } = setup(true, true, '7', true);
    await reveal(context, false);
    assert.equal(completions(), 1, 'never "no place on the page" for a page still pending');
    assert.deepEqual(asked, ['reveal', 'reveal', 'pane document']);
    assert.deepEqual(said, []);
});
