// What was set on a paragraph with nothing typed in it goes as the caret does (EDITING "Settings
// before any text"): the session is told each place the caret comes to, before what is typed next,
// and only it says whether the setting still stands there.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { completing } from '../testing/held_completion';
import { heldPresses } from '../testing/held_presses';
import { commandsOver } from '../testing/page_commands';

/** The page, idle, its caret in the paragraph `here`, which holds what was set and no text. */
async function set() {
    const c = await completing(commandsOver, true);
    c.setAt('here');
    return c;
}

test('what was set goes once a press puts the caret elsewhere, ahead of what is typed', async () => {
    const c = await set();
    assert.equal(c.bridge.carries(c.win), true, 'the press is handed over');
    c.press('there');
    c.type('x');
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['paragraph-leave at there', 'x at there'], []]);
    assert.equal(c.bridge.carries(c.win), false, 'nothing is set any more');
});

test('a press where it was set leaves it, and the session is asked once for a place', async () => {
    const c = await set();
    c.press('here');
    await c.rest();
    c.bridge.selection(c.win, true);
    c.press('here');
    await c.rest();
    assert.deepEqual(c.landed, ['paragraph-leave at here']);
    c.type('x');
    await c.rest();
    assert.deepEqual([c.landed.slice(1), c.messages], [['x at here'], []]);
});

test('a caret key takes it away before the letter typed after it', async () => {
    const c = await set();
    c.shown.at = 'below';
    c.bridge.selection(c.win, true);
    c.type('x');
    await c.rest();
    assert.deepEqual(c.landed, ['paragraph-leave at below', 'x at below']);
});

test('text typed there keeps it: the caret may go', async () => {
    const c = await set();
    c.type('x');
    c.press('there');
    c.type('y');
    await c.rest();
    assert.deepEqual(c.landed, ['x at here', 'y at there']);
});

test('no caret in the text takes it away too, as an object chosen does', async () => {
    const c = await set();
    Object.assign(c.shown, { at: '', caretless: true });
    c.bridge.dropped(c.win);
    await c.rest();
    assert.deepEqual([c.landed, c.shown.set], [['paragraph-leave'], '']);
});

test('the editor is told of a caret that goes, whose commands then are others', async () => {
    const c = await completing(commandsOver, true);
    const { told } = c.pane;
    c.shown.caretless = true;
    c.bridge.dropped(c.win);
    assert.equal(c.pane.told, told + 1);
});

test('a press held down drags on over the page its leaving brings', async () => {
    const c = await set();
    const held = heldPresses(c.input);
    c.press('there', false, false, true);
    await c.rest();
    assert.deepEqual([c.landed, held.ended], [['paragraph-leave at there'], ['taken']]);
    c.shown.under = 'further';
    held.carrier!.move(1, 1);
    assert.equal(c.shown.at, 'there to further');
});

test('a command given after the caret left waits for that', async () => {
    const c = await set();
    c.press('there');
    const undone = c.commands.run('edit.undo');
    await c.rest();
    await undone;
    assert.deepEqual(c.landed, ['paragraph-leave at there', 'undo at there']);
});
