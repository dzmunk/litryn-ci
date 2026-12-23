import { test } from 'node:test';
import assert from 'node:assert/strict';
import { command } from './session_command';
import type { Session } from './session_state';

Object.assign(globalThis, { window: globalThis });

/** An idle session over a page that holds a caret or none, which each command that changes the
 * document takes away with the page it replaces; `answer` answers the command in flight. */
function session(caret: boolean) {
    const page = { active: true, caret },
        told: string[] = [],
        answers: ((next: object) => void)[] = [];
    const snapshot = (revision: number) => ({
        document: 'd',
        revision: String(revision),
        highWater: '0',
        status: 0,
        committed: true,
        cursor: 5,
        steps: 9,
        postSelection: { from: 0, to: 0 },
    });
    const state = {
        current: snapshot(1),
        pending: [],
        following: [],
        ahead: [],
        historyWaiting: 0,
        completion: { timer: 0, waiting: false, failed: null, held: () => false },
        renderSchedule: { pending: false, request() {} },
        barrierWaiters: [],
        queryWaiters: [],
    };
    const deps = {
        source: { ready: false, composing: false, reveal() {}, position() {} },
        input: { onPage: true, active: false, refreshFormats: async () => {}, paragraphSet() {} },
        publication: {
            frame: {
                contentWindow: {
                    litrynPreview: {
                        isActive: () => page.active,
                        selectionState: () => ({ nativeSelection: page.caret ? {} : null }),
                    },
                },
            },
            retire: () => void (page.active = page.caret = false),
            pendingPages: () => null,
            upToDate: () => false,
        },
        events: { emit: (name: string) => void told.push(name) },
        post: () => new Promise((resolve) => answers.push(resolve)),
        checkpoint() {},
        message() {},
        status() {},
        stageTiming: {},
    };
    return {
        s: { state, deps } as unknown as Session,
        told,
        async answer(revision: number) {
            answers.shift()!(snapshot(revision));
            await new Promise((next) => setTimeout(next, 0));
        },
    };
}

test('Undo pressed again while the page is being replaced keeps the keyboard on it', async () => {
    const { s, told, answer } = session(true);
    const first = command(s, 'undo');
    // The first took the page's caret with the page: the second is given on it all the same.
    const second = command(s, 'undo');
    await answer(2);
    await answer(3);
    await Promise.all([first, second]);
    assert.deepEqual(told, []);
});

test('Undo on a page with no caret leaves the keyboard to Source', async () => {
    const { s, told, answer } = session(false);
    const undone = [command(s, 'undo'), command(s, 'undo')];
    await answer(2);
    await answer(3);
    await Promise.all(undone);
    assert.deepEqual(told, ['focus-source', 'focus-source']);
});
