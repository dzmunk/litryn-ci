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

test('text typed over a range while pending pages complete replaces the range', async () => {
    const c = await completing();
    c.shown.range = true;
    c.type('q');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['over the range: q'], []]);
});
