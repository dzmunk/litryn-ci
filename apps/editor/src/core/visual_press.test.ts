// A press on the page while what was typed before it lands (EDITOR_APP "One keyboard owner", "A
// press that meets pending work"): it waits its turn, what is typed after it lands where it put the
// caret, and only the last counts. Meanwhile the canvas holds it (testing/held_presses.ts): where
// its pointer came up is where its selection reaches, still down it drags on, and Escape, another
// tool or ten seconds give it up.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { say } from '../messages/say';
import { completing } from '../testing/held_completion';
import { heldPresses } from '../testing/held_presses';
import { commandsOver } from '../testing/page_commands';
import { VisualContinuation } from './visual_continuation';

test('a press at the event limit needs a move it can replace', () => {
    const queue = new VisualContinuation(undefined, 8);
    assert(queue.begin('document', '1'));
    const move = { key: 'press', shift: false, unit: false, press: {} };
    for (let i = 1; i < queue.maxEntries; i++) assert(queue.append('x'));
    assert(queue.appendMove(move));
    assert(!queue.appendMove({ ...move, shift: true }));
    assert(queue.appendMove(move));
    assert.equal(queue.pending, queue.maxEntries);
    assert.equal(queue.takeCommand()?.text, 'x'.repeat(queue.maxEntries - 1));
    assert.equal(queue.takeCommand()?.move?.press, move.press);
    for (let i = 0; i < queue.maxEntries; i++) assert(queue.append('x'));
    assert(!queue.appendMove(move));
    assert(!queue.append('y'));
    queue.interrupt();
    assert.equal(queue.recovery, 'x'.repeat(queue.maxEntries));
});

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

test('a press behind text typed in Source is taken on the page that brings, with what is typed next', async () => {
    const c = await completing();
    c.press('there');
    c.type('a');
    // The reply that is held is that text's: the page it brings shows a later revision.
    c.shown.revision++;
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['a at there'], []]);
});

test('a press during typing after Undo follows the edit at the caret', async () => {
    const c = await completing(commandsOver, true);
    const followed: boolean[] = [];
    c.win.litrynPreview!.carryPresses = (_token, _presses, anywhere) => {
        followed.push(!!anywhere);
    };
    await c.commands.run('edit.undo');
    await c.rest();
    c.type(' wrapped');
    c.press('second');
    c.type('X');
    await c.rest();
    assert.deepEqual(followed, [false]);
    assert.deepEqual(c.landed, ['undo', ' wrapped', 'X at second']);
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

test('a right click for the text menu undoes no caret key or press before it', async () => {
    const c = await completing();
    const preview = c.win.litrynPreview!,
        moveCaret = preview.moveCaret!,
        taken: string[] = [];
    preview.moveCaret = (token, move) => {
        taken.push(move.key);
        return moveCaret(token, move);
    };
    c.type('a');
    c.press('here');
    c.bridge.pending(c.win, 'move', { key: 'ArrowLeft', shift: true, unit: false });
    c.bridge.pending(c.win, 'move', {
        key: 'press',
        shift: false,
        unit: false,
        menu: true,
        press: { on: 'there', pointer: 1, client: [0, 0], down: false },
    });
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['a'], []]);
    assert.deepEqual(taken, ['press', 'ArrowLeft', 'press']);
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

test('a press on text that has gone says so, and typing goes on at the caret', async () => {
    const c = await completing();
    c.type('a');
    c.press('gone', false, true);
    await c.end();
    const again = say('input.press-again');
    assert.deepEqual([c.landed, c.messages, c.shown.at], [['a'], [again], '']);
    c.type('b');
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['a', 'b'], [again]]);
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

test('a press released elsewhere while it waits selects up to where its pointer came up', async () => {
    const c = await completing();
    const held = heldPresses(c.input);
    c.type('a');
    c.press('here', false, false, true);
    assert.equal(held.waiting, true, 'held, busy, at once');
    c.shown.under = 'there';
    held.moved(true);
    c.type('b');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['a', 'over the range: b at here to there'], []]);
    assert.deepEqual(held.ended, ['taken']);
});

test('a press still down at its turn drags on, from where its pointer went meanwhile', async () => {
    const c = await completing();
    const held = heldPresses(c.input);
    c.type('a');
    c.press('here', false, false, true);
    c.shown.under = 'further';
    held.moved();
    await c.end();
    assert.deepEqual([c.landed, c.shown.at], [['a'], 'here to further']);
    c.shown.under = 'the end';
    held.carrier!.move(2, 2);
    assert.equal(c.shown.at, 'here to the end');
    c.shown.under = 'last';
    held.carrier!.end(3, 3);
    assert.deepEqual([c.shown.at, c.shown.range, c.messages], ['here to last', true, []]);
});

/** The editor goes on with what it can. */
const moment = () => new Promise((resolve) => setTimeout(resolve, 30));

test('a press where the canvas has yet to draw waits for it in its turn: the text’s, it places the caret', async () => {
    const c = await completing(undefined, true);
    const held = heldPresses(c.input);
    assert.equal(c.bridge.carries(c.win), false, 'the page takes its own presses');
    held.undrawn = true;
    assert.equal(c.bridge.carries(c.win), true, 'but hands this one over');
    c.press('there');
    c.type('b');
    await moment();
    assert.deepEqual([c.landed, held.asked > 0], [[], true], 'the canvas is asked to draw');
    held.drew('text');
    await c.rest();
    assert.deepEqual([c.landed, c.messages, held.ended], [['b at there'], [], ['taken']]);
});

test('drawn, the object there takes such a press, and what was typed after it is kept', async () => {
    const c = await completing(undefined, true);
    const held = heldPresses(c.input);
    for (const typed of ['', 'lost']) {
        held.undrawn = true;
        c.press('there');
        if (typed) c.type(typed);
        await moment();
        assert.equal(c.input.continuation.open, true);
        held.drew('object');
        assert.equal(c.input.continuation.open, false);
        assert.equal(c.input.continuation.recovery, typed);
    }
    assert.deepEqual([c.landed, c.shown.at], [[], '']);
    assert.deepEqual(c.messages, [say('input.text-kept')]);
});

test('a press where the canvas has yet to draw is replaced by the next, and Escape or another tool ends it', async () => {
    const c = await completing(undefined, true);
    const held = heldPresses(c.input);
    held.undrawn = true;
    c.press('here');
    await moment();
    c.press('there');
    await moment();
    assert.deepEqual([held.ended, held.asked], [['replaced'], 2], 'the next has its turn at once');
    held.end('tool');
    await c.rest();
    assert.deepEqual([c.shown.at, c.input.continuation.open], ['', false]);
    c.press('there');
    await moment();
    held.end('escape');
    assert.deepEqual([c.shown.at, c.input.continuation.open, c.messages], ['', false, []]);
});

test('a press on a page whose frames have no places yet waits for them, its release known by its point alone', async () => {
    const c = await completing(undefined, true);
    const held = heldPresses(c.input);
    const preview = c.win.litrynPreview!,
        dragTo = preview.dragTo!;
    let mapped = false;
    Object.assign(preview, {
        inputReady: () => mapped,
        // The page tells the editor of the selection it made.
        dragTo(token: string, x: number, y: number) {
            dragTo(token, x, y);
            c.bridge.selection(c.win, false);
        },
    });
    assert.equal(c.bridge.carries(c.win), true, 'the page hands it over');
    c.press('there', false, false, true);
    c.shown.under = 'last';
    held.moved(true);
    c.type('b');
    await moment();
    assert.deepEqual(c.landed, []);
    mapped = true;
    c.bridge.ready(c.win);
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['over the range: b at there to last'], []]);
});

test('a press nothing takes in ten seconds is said, and what was typed after it kept', async () => {
    const c = await completing();
    const held = heldPresses(c.input);
    c.type('a');
    c.press('here');
    c.type('lost');
    held.end('late');
    assert.deepEqual(c.messages, [say('editor.still-updating')]);
    await c.end();
    assert.deepEqual([c.landed, c.shown.at], [['a'], '']);
    assert.equal(c.input.continuation.recovery, 'lost');
    assert.deepEqual(c.messages, [say('editor.still-updating'), say('input.text-kept')]);
});

test('Escape gives a waiting press up without a word of its own, what was typed kept', async () => {
    const c = await completing();
    const held = heldPresses(c.input);
    c.type('a');
    c.press('here');
    c.type('b');
    held.end('escape');
    assert.equal(c.input.continuation.open, false);
    await c.end();
    assert.equal(c.shown.at, '');
    assert.match(c.input.continuation.recovery, /b$/);
    assert.deepEqual(c.messages, [say('input.text-kept')]);
});

test('another tool gives a waiting press up quietly, nothing typed after it', async () => {
    const c = await completing();
    const held = heldPresses(c.input);
    c.type('a');
    c.press('here');
    held.end('tool');
    await c.end();
    assert.deepEqual([c.landed, c.messages, c.shown.at], [['a'], [], '']);
});

test('a newer press replaces the waiting one, and the continuation ending drops it', async () => {
    const c = await completing();
    const held = heldPresses(c.input);
    c.type('a');
    c.press('here');
    c.press('there');
    assert.deepEqual(held.ended, ['replaced']);
    c.input.interrupt('cancelled');
    assert.deepEqual([held.ended, held.waiting], [['replaced', 'dropped'], false]);
});

test('a read in flight leaves a waiting press waiting, taken once it ends', async () => {
    const c = await completing();
    const held = heldPresses(c.input);
    c.type('a');
    c.press('here');
    const go = c.holding();
    c.type('b');
    await c.end();
    assert.deepEqual([c.landed, held.waiting], [[], true]);
    go();
    await c.rest();
    assert.deepEqual([c.landed, c.messages, held.ended], [['a', 'b at here'], [], ['taken']]);
});

test('a press while an edit is in flight, nothing typed, waits for it and places the caret', async () => {
    const c = await completing();
    const held = heldPresses(c.input);
    c.press('here');
    assert.deepEqual([held.waiting, c.input.continuation.open], [true, true]);
    await c.end();
    assert.deepEqual([c.shown.at, c.messages, held.ended], ['here', [], ['taken']]);
});

test('a press on a page with no caret waits for the edit in flight, then places one', async () => {
    const c = await completing();
    const held = heldPresses(c.input);
    c.shown.caretless = true;
    c.press('there');
    assert.equal(held.waiting, true, 'held, busy, at once');
    await c.end();
    assert.deepEqual([c.shown.at, c.shown.caretless, c.messages], ['there', false, []]);
});
