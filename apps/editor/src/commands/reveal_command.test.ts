import { test } from 'node:test';
import assert from 'node:assert/strict';
import { reveal } from './reveal_command';
import type { CommandContext } from './registry';

/** A Show on Page context over a page with `pending` pages left pending (PUBLISHING "Pending
 * pages"), whose place for the source caret is on a pending page when `onPending`. */
function setup(pending: boolean, onPending: boolean) {
    const said: string[] = [];
    const asked: string[] = [];
    let completions = 0;
    let complete = !pending;
    const page = {
        publication: 'token',
        identity: { publication: '7' },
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
