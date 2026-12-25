import assert from 'node:assert/strict';
import { test } from 'node:test';
import { say } from '../messages/say';
import type { CommandContext } from './registry';
import { dialogEdit } from './text_place';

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
