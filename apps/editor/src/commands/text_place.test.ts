import assert from 'node:assert/strict';
import { test } from 'node:test';
import { say } from '../messages/say';
import type { CommandContext } from './registry';
import { dialogEdit, selectionKept } from './text_place';

test('a queued dialog answer checks its document, revision and source when its turn starts', async () => {
    for (const change of ['document', 'revision', 'text'] as const) {
        const current = { document: '1', revision: '2', text: 'a' };
        const notices: string[] = [];
        let turn: (() => Promise<void>) | undefined;
        const context = {
            notify: (message: string) => notices.push(message),
            services: {
                session: { current },
                source: { text: () => current.text },
                input: {
                    inTurn(run: () => Promise<void>, options: { onPage: boolean }) {
                        assert.equal(options.onPage, true);
                        turn = run;
                        return Promise.resolve();
                    },
                },
            },
        } as unknown as CommandContext;
        const answer = dialogEdit(context, { from: 1, to: 1, page: true });
        answer(() => {
            throw Error('an obsolete place cannot be edited');
        });
        if (!turn) throw Error('the answer must wait its turn');
        current[change] = '3';
        await turn();
        assert.deepEqual(notices, [say('editor.changed-meanwhile')], change);
    }
});

test('what a change leaves selected stays so; a page with no place for it gets a caret', async () => {
    for (const shown of [{ anchor: 34, focus: 93 }, null]) {
        const asked: string[] = [];
        const context = {
            services: {
                session: {
                    current: { document: '1', revision: '2', preview: 'current' },
                    pending: [],
                    renderSchedule: { pending: false },
                    waitSlot: async () => {},
                    ask: (run: () => Promise<unknown>) => run(),
                },
                input: { continuation: { active: false, pending: 0 } },
                source: { text: () => 'One.', selection: () => ({ from: 4, to: 4 }) },
                publication: {
                    upToDate: () => true,
                    frame: {
                        contentWindow: {
                            litrynPreview: { selectionState: () => ({ nativeSelection: shown }) },
                        },
                    },
                },
                async ask(route: string) {
                    asked.push(route);
                    return { status: 3 };
                },
            },
        } as unknown as CommandContext;
        await selectionKept(context, { from: 0, to: 4, page: true }, 'One.');
        assert.equal(asked.length > 0, !shown, JSON.stringify(asked));
    }
});
