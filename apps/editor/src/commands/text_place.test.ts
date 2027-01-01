import assert from 'node:assert/strict';
import { test } from 'node:test';
import { ChangeRefused } from '../core/session_publishing';
import { Refusal, say } from '../messages/say';
import type { CommandContext } from './registry';
import { selectedEdit } from './text_place';

test('only the session places the caret after an edit, even when the page has no stop', async () => {
    for (const shown of [{ anchor: 34, focus: 93 }, null]) {
        const asked: string[] = [],
            made: unknown[] = [];
        const selected = { visual: true, target: ['7'], from: 0, to: 0 };
        const context = {
            services: {
                session: {
                    current: { document: '1', revision: '2', preview: 'current' },
                    pending: [],
                    renderSchedule: { pending: false },
                    waitSlot: async () => {},
                    ask: (run: () => Promise<unknown>) => run(),
                    async changePublishing(...change: unknown[]) {
                        made.push(change);
                        return { status: 0, committed: true, revision: '3' };
                    },
                },
                input: {
                    continuation: { active: false, pending: 0 },
                    selectionCommand: () => selected,
                },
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
        const place = { from: 0, to: 4, page: true };
        await selectedEdit(context, place, (at) => ({ kind: 'link-edit', ...at, link: null }));
        assert.deepEqual(made, [[{ kind: 'link-edit', ...selected, link: null }, '1', '2']]);
        assert.deepEqual(asked, [], 'no search in the surrounding source for a new caret');
    }
});

test('a change the session refuses says why, in the words of its command where it gives no reason', async () => {
    const place = { from: 0, to: 0, page: false };
    for (const [error, otherwise, said] of [
        [new Refusal('The session’s reason'), 'The command’s', 'The session’s reason'],
        [new ChangeRefused('Refused'), 'The command’s', 'The command’s'],
        [new ChangeRefused('Refused'), undefined, 'Refused'],
        [null, 'The command’s', say('text.no-caret')],
    ] as const) {
        const notices: string[] = [];
        const context = {
            notify: (message: string) => notices.push(message),
            services: {
                session: {
                    current: { document: '1', revision: '2' },
                    changePublishing: () => Promise.reject(error),
                },
                input: {
                    selectionCommand: () =>
                        error && { visual: false, target: ['0'], from: 0, to: 0 },
                },
                source: { text: () => 'One.' },
            },
        } as unknown as CommandContext;
        const make = (at: { visual: boolean; target: string[]; from: number; to: number }) =>
            ({ kind: 'link-edit', ...at, link: null }) as const;
        assert.equal(await selectedEdit(context, place, make, otherwise), null);
        assert.deepEqual(notices, [said]);
    }
});
