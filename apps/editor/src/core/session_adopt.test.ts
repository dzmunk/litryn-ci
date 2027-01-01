// A command's answer adopted: what Source then selects.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Text } from '@codemirror/state';
import { adopt } from './session_adopt';
import { give } from './session_given';
import { createSessionState } from './session_state';

Object.assign(globalThis, { location: { href: 'http://editor.test/' } });

/** A session over a source pane; `answer` is a command's answer that names the place 5. */
function session() {
    const text = 'one\n\ntwo',
        selected: number[][] = [];
    const snapshot = (postSelection?: object) => ({
        document: 'd',
        revision: '1',
        ackRevision: '1',
        highWater: '1',
        projection: text,
        status: 0,
        atoms: [],
        postSelection,
    });
    const s = createSessionState(
        {
            source: {
                ready: true,
                composing: false,
                doc: () => Text.of(text.split('\n')),
                position() {},
                select: (from: number, to: number) => void selected.push([from, to]),
                showAtoms() {},
                showProblems() {},
            },
            publication: { frame: { contentWindow: null }, retire() {} },
            input: { async refreshFormats() {} },
            checkpoint() {},
            status() {},
        } as never,
        () => {},
    );
    s.state.current = snapshot() as never;
    s.state.disconnected = true; // Nothing more is sent.
    return { s, selected, answer: () => adopt(s, snapshot({ from: 5, to: 5 }) as never) };
}

test('the place a command names is selected in Source unless the person moved its caret since', async () => {
    const { s, selected, answer } = session();
    const command = (run: () => void) =>
        give(
            s,
            async () => run(),
            (start) => start(),
        );
    await command(answer);
    assert.deepEqual(selected, [[5, 5]]);
    await command(() => {
        s.state.sourceMoves++;
        answer();
    });
    assert.deepEqual(selected, [[5, 5]], 'the caret stays where it was put');
    // A move made before the command was given is where it was given.
    await command(answer);
    assert.equal(selected.length, 2);
    // A move behind a later one leaves the place to the first.
    const both = [command(answer), command(answer)];
    s.state.sourceMoves++;
    await Promise.all(both);
    assert.equal(selected.length, 3, 'only what was answered before the move');
});
