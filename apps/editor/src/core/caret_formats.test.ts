// What is chosen at the page's caret for the text typed next (EDITOR_APP "Formats at a caret"): it is
// shown at once, goes with that text in the order chosen, and is dropped by anything else; nothing
// is written before text is typed.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { completing } from '../testing/held_completion';
import { commandsOver } from '../testing/page_commands';
import { beginsLine } from './caret_formats';

const caret = () => completing(commandsOver, true);
type Caret = Awaited<ReturnType<typeof caret>>;
const typed = async (c: Caret, text = 'x') => {
    c.type(text);
    await c.end();
    return c.landed;
};
const set = (c: Caret, field: string, value: string) =>
    c.commands.run('text.set', { field, value, document: 'd' });

test('Strong at a caret shows at once, writes nothing and goes with the next text, once', async () => {
    const c = await caret();
    assert.deepEqual(await c.commands.run('format.strong'), { kind: 'ok' });
    assert.deepEqual([c.formats.pressed, c.landed], [['strong'], []]);
    await typed(c);
    await typed(c, 'y');
    assert.deepEqual([c.landed, c.messages], [['x in strong', 'y'], []]);
});

test('formats add up in the order chosen, and one turned twice is as it was', async () => {
    const c = await caret();
    await c.commands.run('format.emphasis');
    await c.commands.run('format.strong');
    await c.commands.run('format.underline');
    assert.deepEqual(c.formats.pressed, ['strong', 'emphasis', 'underline']);
    await c.commands.run('format.underline');
    assert.deepEqual(await typed(c), ['x in emphasis, strong']);
});

test('a script turned on takes the place of the other', async () => {
    const c = await caret();
    await c.commands.run('format.superscript');
    await c.commands.run('format.subscript');
    assert.deepEqual([await typed(c), c.messages], [['x in subscript'], []]);
});

test('a size and a colour chosen in the toolbar go with the marks, each value the last chosen', async () => {
    const c = await caret();
    for (const [field, value] of [
        ['font-size', '20pt'],
        ['color', 'red'],
        ['font-size', '24pt'],
        ['tracking', '0.05em'],
    ] as const)
        assert.deepEqual(await set(c, field, value), { kind: 'ok' });
    await c.commands.run('format.strong');
    // An empty field takes the value chosen away.
    await set(c, 'tracking', '');
    assert.deepEqual(c.landed, []);
    assert.deepEqual(await typed(c), ['x in color red, font-size 24pt, strong']);
});

test('a weight takes the place of Strong, and Strong of a weight', async () => {
    const c = await caret();
    await c.commands.run('format.strong');
    await set(c, 'font-weight', '300');
    assert.deepEqual(c.input.caret()!.chosen.length, 1);
    await c.commands.run('format.strong');
    assert.deepEqual(await typed(c), ['x in strong']);
});

test('in a paragraph without text a size is the paragraph’s own, one chosen before it excepted', async () => {
    const c = await caret();
    c.text.empty = true;
    await c.commands.run('format.strong');
    await set(c, 'font-size', '20pt');
    assert.deepEqual(c.landed, ['paragraph-fields']);
    const kept = await caret();
    await set(kept, 'font-size', '20pt');
    kept.text.empty = true;
    await set(kept, 'font-size', '24pt');
    assert.deepEqual(await typed(kept), ['x in font-size 24pt']);
});

test('what the text there cannot take is refused in words, and what was chosen stays', async () => {
    const c = await caret();
    await c.commands.run('format.strong');
    c.text.refused = 10;
    const refused = await set(c, 'font-size', '20pt');
    assert.match((refused as { reason: string }).reason, /^A comment is in the way/);
    c.text.refused = 1;
    await c.commands.run('format.emphasis');
    assert.deepEqual(c.messages, ['Text typed here cannot take this format.']);
    c.text.refused = 0;
    assert.deepEqual(c.formats.pressed, ['strong']);
    assert.deepEqual(await typed(c), ['x in strong']);
});

test('a caret that goes elsewhere drops them, and they do not come back with it', async () => {
    const c = await caret();
    await c.commands.run('format.strong');
    c.shown.caret = 4;
    c.bridge.selection(c.win, true);
    c.shown.caret = 0;
    c.bridge.selection(c.win, true);
    assert.deepEqual(await typed(c), ['x']);
});

test('Escape drops them, and shows the text as it is', async () => {
    const c = await caret();
    await c.commands.run('format.strong');
    let taken = 0;
    const escape = { key: 'Escape', preventDefault: () => void taken++ } as never;
    assert.equal(c.bridge.keydown(c.win, escape), true);
    await c.rest();
    assert.deepEqual([taken, c.formats.pressed], [1, []]);
    // One pressed as it is still being chosen.
    const chosen = c.commands.run('format.emphasis');
    await new Promise((resolve) => setTimeout(resolve, 0));
    const reads = c.holding();
    assert.equal(c.bridge.keydown(c.win, escape), true);
    reads();
    assert.deepEqual(await chosen, { kind: 'ok' });
    await c.rest();
    assert.deepEqual([c.formats.pressed, c.messages], [[], []]);
    assert.deepEqual(await typed(c), ['x']);
    // With nothing chosen the page takes it.
    await c.input.refreshFormats(true);
    assert.equal(c.bridge.keydown(c.win, { key: 'Escape' } as never), false);
});

test('a page shown anew, as a scroll or a panel’s reading brings, keeps them', async () => {
    const c = await caret();
    await c.commands.run('format.strong');
    c.shown.publication += 1;
    c.setAt('');
    c.bridge.selection(c.win, false);
    await c.input.refreshFormats(true);
    assert.deepEqual(c.formats.pressed, ['strong']);
    assert.deepEqual(await typed(c), ['x in strong']);
});

test('a setting of the paragraph keeps them for the text typed there after it', async () => {
    // The setting has made a revision, and the page put the caret back in the paragraph.
    const setting = async () => {
        const c = await caret();
        await c.commands.run('format.strong');
        c.shown.revision += 1;
        c.setAt('its paragraph');
        c.input.formatsOver(String(c.shown.revision), true, false);
        return c;
    };
    assert.deepEqual(await typed(await setting()), ['x in strong at its paragraph']);
    // Shown there by the page itself, they are that caret's.
    const shown = await setting();
    shown.bridge.selection(shown.win, false);
    shown.bridge.selection(shown.win, true);
    assert.equal((await typed(shown)).at(-1), 'x in strong at its paragraph');
    // The person goes elsewhere before anything is typed.
    const left = await setting();
    left.shown.set = '';
    left.shown.caret = 4;
    left.bridge.selection(left.win, true);
    assert.equal((await typed(left)).at(-1), 'x at its paragraph');
});

test('a deletion at the caret takes none, and drops them', async () => {
    const c = await caret();
    await c.commands.run('format.strong');
    c.type('', 2);
    await c.end();
    assert.deepEqual(await typed(c), ['action 2', 'x']);
});

/** A caret with Emphasis chosen, after an edit has made a revision and kept the formats of the text
 * it took away or, where what is chosen `stays`, ended. */
async function left(stays: boolean) {
    const c = await caret();
    await c.commands.run('format.emphasis');
    made(c, stays, true);
    c.bridge.selection(c.win, false);
    await c.input.refreshFormats(true);
    return c;
}

/** An edit made there, its reply told and its page shown, the caret where it left it. */
function made(c: Caret, stays: boolean, kept: boolean) {
    c.shown.revision += 1;
    c.shown.caret += 1;
    c.setAt('');
    c.input.formatsOver(String(c.shown.revision), stays, kept);
}

test('the next text is in the formats of the text a deletion took, in those before what is chosen where Enter ended it', async () => {
    const deleted = await left(false);
    assert.deepEqual(deleted.formats.pressed, ['strong']);
    assert.deepEqual(await typed(deleted), ['x in kept at 2']);
    assert.equal((await typed(deleted, 'y')).at(-1), 'y', 'once');
    const entered = await left(true);
    assert.deepEqual(entered.formats.pressed, ['strong', 'emphasis']);
    assert.deepEqual(await typed(entered), ['x in kept at 2, emphasis']);
});

test('a second Enter keeps the formats the first left, and one that leaves others takes their place', async () => {
    for (const [kept, landed] of [
        [false, 'x in kept at 2, emphasis'],
        [true, 'x in kept at 3, emphasis'],
    ] as const) {
        const c = await left(true);
        made(c, true, kept);
        assert.deepEqual(await typed(c), [landed]);
    }
});

test('a mark of theirs is pressed, and taken off by its button; an arrow and Escape drop them', async () => {
    const off = await left(false);
    await off.commands.run('format.strong');
    assert.deepEqual(off.formats.pressed, []);
    assert.deepEqual(await typed(off), ['x in kept at 2, no strong']);
    const moved = await left(false);
    moved.shown.caret = 4;
    moved.bridge.selection(moved.win, true);
    assert.deepEqual(await typed(moved), ['x']);
    const escaped = await left(false);
    const escape = { key: 'Escape', preventDefault() {} } as never;
    assert.equal(escaped.bridge.keydown(escaped.win, escape), true);
    await escaped.rest();
    assert.deepEqual(escaped.formats.pressed, []);
    assert.deepEqual(await typed(escaped), ['x']);
});

test('composed text and what is pasted take them; a new line or paragraph leaves them to its text', async () => {
    for (const [action, text, source, landed] of [
        [0, 'é', undefined, 'é in strong'],
        [0, 'a\u2029b', undefined, 'a\u2029b in strong'],
        [0, 'cut', '\\emph{cut}', 'cut in strong as \\emph{cut}'],
        [0, '\n', undefined, '\n'],
        [0, '\u2029', undefined, '\u2029'],
        [1, '', undefined, 'action 1'],
    ] as const) {
        const c = await caret();
        await c.commands.run('format.strong');
        const paste = [false, false, undefined, source] as const;
        void c.bridge.submit(c.win, c.target(), action, text, ...paste);
        await c.end();
        assert.deepEqual([c.landed, c.messages], [[landed], []]);
        assert.equal(beginsLine(action, text, source), !landed.includes('strong'));
    }
    // One that ends in a paragraph's end takes them and leaves them to the paragraph after it.
    assert.deepEqual([beginsLine(0, 'a\u2029'), beginsLine(0, 'a\n')], [true, false]);
});

test('Strong between two letters typed while pages complete goes with the second', async () => {
    const c = await completing(commandsOver);
    c.type('a');
    void c.commands.run('format.strong');
    c.type('b');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['a', 'b in strong'], []]);
});

test('a size between two letters typed at once goes with the second', async () => {
    const c = await completing(commandsOver);
    c.type('a');
    void set(c, 'font-size', '20pt');
    c.type('b');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['a', 'b in font-size 20pt'], []]);
});

test('a range read before is read again once another one was being read', async () => {
    const c = await caret();
    const choose = async (range: boolean, at: number) => {
        c.shown.range = range;
        c.shown.caret = at;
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
    for (const range of [false, true]) {
        const c = await caret();
        c.shown.range = range;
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
        assert.equal(c.formats.shown, 'ready');
        await c.input.refreshFormats(true);
        assert.equal(c.reads(), read, 'and not again for the same selection');
    }
});

test('Emphasis at a caret pressed while a read holds the session goes with the next text, whatever reads next', async () => {
    const c = await caret();
    // A panel reads the page; the command waits for it, and behind the command another read waits.
    // The other takes the session as the first ends, before the command reads the caret.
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
    assert.deepEqual([c.landed, c.messages], [['b in emphasis'], []]);
});
