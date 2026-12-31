import { test } from 'node:test';
import assert from 'node:assert/strict';
import { say } from '../messages/say';
import { showDeclaration } from './declaration_command';
import type { CommandContext } from './registry';

const link = (from: number, to: number, targetUri = '') => ({
    targetUri,
    targetSelectionRange: {
        start: { line: 0, character: from },
        end: { line: 0, character: to },
    },
});

/** What is shown in Source and said, of a caret at `caret` for which the service answers `links`,
 * while `meanwhile` happens to the session. */
async function shown(
    links: ReturnType<typeof link>[] | null,
    { caret = 50, pressed = false, meanwhile = {} } = {},
) {
    const done: unknown[] = [];
    const session = {
        current: { revision: '4' },
        pending: [],
        async queryLanguage(method: string, at: () => number | null) {
            done.push(`${method} ${at()}`);
            Object.assign(session, meanwhile);
            return links;
        },
    };
    const source = {
        composing: false,
        selection: () => ({ from: caret - 4, to: caret }),
        show: (from: number, to: number) => done.push([from, to]),
        focus: () => done.push('focus'),
    };
    const notify = (text: string) => done.push(text);
    await showDeclaration(
        { services: { session, source }, notify } as unknown as CommandContext,
        pressed,
    );
    assert.equal(done.shift(), `textDocument/definition ${caret}`);
    return done;
}

test('Show Declaration selects the name where it is declared', async () => {
    assert.deepEqual(await shown([link(5, 9)]), [[5, 9], 'focus']);
    assert.deepEqual(await shown([link(5, 9)], { caret: 9 }), [[5, 9], 'focus']);
});

test('From one of several places it goes to the next, and from the last to the first', async () => {
    const faces = [link(5, 9), link(20, 24), link(40, 44)];
    assert.deepEqual(await shown(faces), [[5, 9], 'focus']);
    assert.deepEqual(await shown(faces, { caret: 9 }), [[20, 24], 'focus']);
    assert.deepEqual(await shown(faces, { caret: 40 }), [[5, 9], 'focus']);
});

test('A name of another file is said with it, and one that nothing declares, but not to a press', async () => {
    const elsewhere = [link(5, 9, 'styles/house.litryn')];
    const said = [say('reveal.declared-in', { file: 'styles/house.litryn' })];
    // The caret's place is of this text, the name's of that one.
    assert.deepEqual(await shown(elsewhere, { caret: 7 }), said);
    assert.deepEqual(await shown(elsewhere, { pressed: true }), said);
    assert.deepEqual(await shown(null), [say('reveal.no-declaration')]);
    assert.deepEqual(await shown(null, { pressed: true }), []);
});

test('An answer about a text that has changed since shows nothing', async () => {
    for (const meanwhile of [{ current: { revision: '5' } }, { current: null }, { pending: [1] }])
        assert.deepEqual(await shown([link(5, 9)], { meanwhile }), []);
});
