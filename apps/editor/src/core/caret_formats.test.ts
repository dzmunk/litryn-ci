// Formats turned on or off at the page's caret (EDITOR_APP "Formats at a caret"): they go with the
// next text typed there and are dropped by anything else; nothing is written before text is typed.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { completing } from '../testing/held_completion';
import { commandsOver } from '../testing/page_commands';

const STRONG = 1,
    EMPHASIS = 2,
    SUBSCRIPT = 16;

test('Strong at a caret writes nothing and goes with the next text, once', async () => {
    const c = await completing(commandsOver, true);
    assert.deepEqual(await c.commands.run('format.strong'), { kind: 'ok' });
    assert.deepEqual(c.landed, []);
    c.type('x');
    await c.end();
    c.type('y');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [[`x in formats ${STRONG}`, 'y'], []]);
});

test('formats add up, and one turned twice is as it was', async () => {
    const c = await completing(commandsOver, true);
    await c.commands.run('format.strong');
    await c.commands.run('format.emphasis');
    await c.commands.run('format.underline');
    await c.commands.run('format.underline');
    c.type('x');
    await c.end();
    assert.deepEqual(c.landed, [`x in formats ${STRONG | EMPHASIS}`]);
});

test('a script turned on takes the place of the other', async () => {
    const c = await completing(commandsOver, true);
    await c.commands.run('format.superscript');
    await c.commands.run('format.subscript');
    c.type('x');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [[`x in formats ${SUBSCRIPT}`], []]);
});

test('a caret that goes elsewhere drops them, and they do not come back with it', async () => {
    const c = await completing(commandsOver, true);
    await c.commands.run('format.strong');
    c.shown.caret = 4;
    c.bridge.selection(c.win, true);
    c.shown.caret = 0;
    c.bridge.selection(c.win, true);
    c.type('x');
    await c.end();
    assert.deepEqual(c.landed, ['x']);
});

test('a setting of the paragraph keeps them for the text typed there after it', async () => {
    // The setting has made a revision, and the page put the caret back in the paragraph.
    const set = async () => {
        const c = await completing(commandsOver, true);
        await c.commands.run('format.strong');
        c.shown.revision += 1;
        c.setAt('its paragraph');
        c.input.formatsOver(String(c.shown.revision));
        return c;
    };
    const typed = await set();
    typed.type('x');
    await typed.end();
    assert.deepEqual(typed.landed, [`x in formats ${STRONG} at its paragraph`]);
    // Shown there by the page itself, they are that caret's.
    const shown = await set();
    shown.bridge.selection(shown.win, false);
    shown.bridge.selection(shown.win, true);
    shown.type('x');
    await shown.end();
    assert.equal(shown.landed.at(-1), `x in formats ${STRONG} at its paragraph`);
    // The person goes elsewhere before anything is typed.
    const left = await set();
    left.shown.set = '';
    left.shown.caret = 4;
    left.bridge.selection(left.win, true);
    left.type('x');
    await left.end();
    assert.equal(left.landed.at(-1), 'x at its paragraph');
});

test('a deletion at the caret takes none, and drops them', async () => {
    const c = await completing(commandsOver, true);
    await c.commands.run('format.strong');
    c.type('', 2);
    await c.end();
    c.type('x');
    await c.end();
    assert.deepEqual(c.landed, ['action 2', 'x']);
});

test('composed text takes them; a paste of two lines takes none', async () => {
    for (const [text, landed] of [
        ['é', `é in formats ${STRONG}`],
        ['a\nb', 'a\nb'],
    ] as const) {
        const c = await completing(commandsOver, true);
        await c.commands.run('format.strong');
        void c.bridge.submit(c.win, c.target(), 0, text, false);
        await c.end();
        assert.deepEqual([c.landed, c.messages], [[landed], []]);
    }
});

test('Strong between two letters typed while pages complete goes with the second', async () => {
    const c = await completing(commandsOver);
    c.type('a');
    void c.commands.run('format.strong');
    c.type('b');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['a', `b in formats ${STRONG}`], []]);
});

test('a standing caret is read once, and not while an object is chosen', async () => {
    const c = await completing(commandsOver, true);
    const stands = async () => {
        c.bridge.selection(c.win, true);
        await new Promise((resolve) => setTimeout(resolve, 200));
        return c.reads();
    };
    c.chosen.object = true;
    assert.equal(await stands(), 0);
    c.chosen.object = false;
    const read = await stands();
    assert.equal(read > 0, true);
    await c.input.refreshFormats();
    await new Promise((resolve) => setTimeout(resolve, 200));
    assert.equal(c.reads(), read);
    // Chosen while the caret's wait runs.
    c.shown.caret = 4;
    c.bridge.selection(c.win, true);
    c.chosen.object = true;
    await new Promise((resolve) => setTimeout(resolve, 200));
    assert.equal(c.reads(), read);
});

test('a range read before is read again once another one was being read', async () => {
    const c = await completing(commandsOver, true);
    const choose = async (range: boolean, caret: number) => {
        c.shown.range = range;
        c.shown.caret = caret;
        c.bridge.selection(c.win, true);
        await Promise.resolve();
    };
    // A range read, then a caret, which shows what was read last.
    await choose(true, 4);
    await new Promise((resolve) => setTimeout(resolve, 20));
    assert.equal(c.formats.shown, 'ready');
    await choose(false, 4);
    // A range being read when the person goes back to the first, as Shift+arrows do.
    await choose(true, 5);
    assert.equal(c.formats.shown, 'busy');
    await choose(true, 4);
    await new Promise((resolve) => setTimeout(resolve, 200));
    assert.equal(c.formats.shown, 'ready');
});

test('a format read the session put off is made once it is free, never dropped', async () => {
    // A page installed while the session reads (its panels' reads after a new page frame), or a
    // format command pressed then, asks for its states: they are read when the read ends, and
    // the ask settles only then, so the command acts on them rather than being refused.
    const c = await completing(commandsOver, true);
    const release = c.holding();
    await new Promise((resolve) => setTimeout(resolve, 0));
    let settled = false;
    const asked = c.input.refreshFormats(true).then(() => (settled = true));
    await new Promise((resolve) => setTimeout(resolve, 20));
    assert.equal(c.reads(), 0, 'nothing is read while the session reads');
    assert.equal(settled, false, 'the ask waits for the read');
    release();
    await asked;
    const read = c.reads();
    assert.equal(read > 0, true, 'read once the session is free, before the ask settles');
    await c.input.refreshFormats(true);
    assert.equal(c.reads(), read, 'and not again for the same selection');
});

test('Emphasis at a caret pressed while a read holds the session goes with the next text, whatever reads next', async () => {
    const c = await completing(commandsOver, true);
    // A panel reads the page; the command waits for it, and behind the command another read waits
    // (the standing caret's own format states). The other takes the session as the first ends,
    // before the command reads the states it needs.
    const first = c.holding();
    const made = c.commands.run('format.emphasis');
    c.type('b');
    await new Promise((resolve) => setTimeout(resolve, 0));
    const second = c.holding();
    first();
    await new Promise((resolve) => setTimeout(resolve, 20));
    second();
    assert.deepEqual(await made, { kind: 'ok' });
    await c.end();
    assert.deepEqual([c.landed, c.messages], [[`b in formats ${EMPHASIS}`], []]);
});
