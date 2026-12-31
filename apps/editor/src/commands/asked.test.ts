import assert from 'node:assert/strict';
import { test } from 'node:test';
import { say } from '../messages/say';
import { dialogTurn } from './asked';
import type { CommandContext } from './registry';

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
                        return new Promise(() => {});
                    },
                },
            },
        } as unknown as CommandContext;
        const answer = dialogTurn(context, { from: 1, to: 1, page: true });
        void answer(() => {
            throw Error('an obsolete place cannot be edited');
        });
        if (!turn) throw Error('the answer must wait its turn');
        current[change] = '3';
        await turn();
        assert.deepEqual(notices, [say('editor.changed-meanwhile')], change);
    }
});
