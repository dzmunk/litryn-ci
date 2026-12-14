// A press on the page while what was typed before it lands (EDITOR_APP "One keyboard owner"): it
// waits its turn, what is typed after it lands where it put the caret, and only the last counts.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { completing } from '../testing/held_completion';
import { commandsOver } from '../testing/page_commands';

test('a press waits for what was typed before it, and what is typed next lands there', async () => {
    const c = await completing();
    c.type('a');
    c.type('b');
    c.press('there');
    c.type('c');
    assert.deepEqual(c.landed, [], 'nothing lands while the reply is held');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['ab', 'c at there'], []]);
});

test('only the last press counts, and the caret keys before it go with it', async () => {
    const c = await completing();
    c.type('a');
    c.press('here');
    c.bridge.pending(c.win, 'move', { key: 'End', shift: false, unit: false });
    c.press('there');
    c.type('b');
    c.press('last');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['a', 'b at there'], []]);
    assert.equal(c.shown.at, 'last');
});

test('a press with Shift extends from the press before it', async () => {
    const c = await completing();
    c.type('a');
    c.press('here');
    c.press('too far', true);
    c.press('there', true);
    c.type('b');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['a', 'over the range: b at there'], []]);
});

test('a press on text that has gone is dropped, and typing goes on at the caret', async () => {
    const c = await completing();
    c.type('a');
    c.press('gone', false, true);
    await c.end();
    assert.deepEqual([c.landed, c.messages, c.shown.at], [['a'], [], '']);
    c.type('b');
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['a', 'b'], []]);
});

test('what is typed after a press on text that has gone is written nowhere else, and is kept', async () => {
    const c = await completing();
    c.type('a');
    c.press('gone', false, true);
    c.type('lost');
    await c.end();
    assert.deepEqual(c.landed, ['a']);
    assert.equal(c.input.continuation.recovery, 'lost');
    assert.match(c.messages.join(), /is kept/);
});

test('a command pressed after a press takes its turn behind it', async () => {
    const c = await completing(commandsOver);
    c.type('a');
    c.press('there');
    const undone = c.commands.run('edit.undo');
    c.press('last');
    c.type('b');
    await c.end();
    await undone;
    assert.deepEqual([c.landed, c.messages], [['a', 'undo at there', 'b at last'], []]);
});
