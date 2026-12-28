// Keys typed on the page while the session completes the pages an edit left pending (PUBLISHING
// "Pending pages"): each waits for the page the completion brings, none is refused.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { completing } from '../testing/held_completion';

test('text typed while pending pages complete lands at the page that brings, in order', async () => {
    const c = await completing();
    c.type('a');
    c.type('b');
    c.type('', 2);
    c.type('c');
    assert.deepEqual([c.landed, c.messages], [[], []]);
    await c.end();
    assert.deepEqual(c.landed, ['ab', 'action 2', 'c']);
    assert.deepEqual(c.messages, []);
});

test('a deletion by word takes the word the text then holds, each one its own', async () => {
    const c = await completing();
    c.type('a');
    c.bridge.pending(c.win, 'word', 2);
    c.bridge.pending(c.win, 'word', 2);
    c.bridge.pending(c.win, 'word', 3);
    c.type('', 3);
    c.type('b');
    await c.end();
    assert.deepEqual(c.landed, [
        'a',
        'action 2 by word at 2',
        'action 2 by word at 3',
        'action 3 by word at 4',
        'action 3',
        'b',
    ]);
    assert.deepEqual(c.messages, []);
});

test('text typed over a range while pending pages complete replaces the range', async () => {
    const c = await completing();
    c.shown.range = true;
    c.type('q');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['over the range: q'], []]);
});

test('an edit made during a reading lands though other work takes the session as it ends', async () => {
    for (const [text, action, range, done] of [
        ['', 2, false, 'action 2'],
        ['', 1, false, 'action 1'],
        ['q', 0, false, 'q'],
        ['q', 0, true, 'over the range: q'],
    ] as const) {
        const c = await completing(undefined, true);
        c.shown.range = range;
        const read = c.read();
        c.type(text, action);
        c.type('b');
        await read;
        assert.deepEqual([c.landed, c.messages], [[done, 'b'], []]);
    }
});

test('an edit waiting for a reading to end is among what has not been sent', async () => {
    const c = await completing(undefined, true);
    const { continuation } = c.input;
    const read = c.read();
    c.type('q');
    c.type('b');
    assert.deepEqual(continuation.unsent, { text: 'qb', keys: false });
    // A Save made meanwhile leaves it in Problems until it lands.
    continuation.leftOut(continuation.unsent, 'd');
    const problems = () => continuation.shown({ unanswered: null, document: 'd' });
    assert.deepEqual(problems(), { text: 'qb', keys: false, notYet: true });
    await read;
    assert.deepEqual([c.landed, continuation.unsent.text, problems()], [['q', 'b'], '', null]);
});

test('keys waiting for an edit land though a reading and other work follow it', async () => {
    const c = await completing(undefined, true);
    c.type('a');
    c.type('', 2);
    c.type('c');
    // Files are read for recovery at one revision: refused once an edit has made another.
    for (let i = 0; i < 6; ++i) await c.read().catch(() => {});
    assert.deepEqual([c.landed, c.messages], [['a', 'action 2', 'c'], []]);
});
