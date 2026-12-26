// Commands pressed on the page take their turn among the keys typed there (EDITOR_APP "One keyboard
// owner"): what is pressed while pages complete, or while another command runs, acts in the order
// pressed, at the selection the page then shows.
import { mock, test } from 'node:test';
import assert from 'node:assert/strict';
import { clipboard, commandsOver } from '../testing/page_commands';
import { completing } from '../testing/held_completion';
import { say } from '../messages/say';

const pause = (ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms));

test('a dialog answer owns page keys through the return of its caret', async () => {
    const c = await completing(undefined, true);
    c.keyboard(false);
    c.shown.caretless = true;
    const reveal = Promise.withResolvers<void>();
    const edit = c.input.inTurn(
        async () => {
            await reveal.promise;
            c.shown.caretless = false;
        },
        { onPage: true },
    );
    c.keyboard(true);
    c.type('a');
    c.type('', 2);
    c.type('b');
    await c.input.continueVisual();
    assert.deepEqual([c.landed, c.messages], [[], []]);
    reveal.resolve();
    await edit;
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['a', 'action 2', 'b'], []]);
});

test('a dialog edit that leaves no caret keeps the waiting text for recovery', async () => {
    const c = await completing(undefined, true);
    c.shown.caretless = true;
    const edit = c.input.inTurn(async () => {}, { onPage: true });
    c.type('unsent');
    await edit;
    await c.rest();
    assert.deepEqual(c.landed, []);
    assert.equal(c.input.reason, 'no-caret');
    assert.equal(c.input.continuation.recovery, 'unsent');
});

test('a field left by a press commits before the press, the text typed after it last', async () => {
    const c = await completing(undefined, true);
    const at: string[] = [];
    const commit = () => c.input.inTurn(async () => void at.push(c.shown.at));
    c.shown.at = 'the first';
    c.keyboard(false);
    // Leaving a field fires its change while nothing has the keyboard, the page not yet.
    c.frame.focus = () => {
        c.frameReplaced();
        void commit();
        c.keyboard(true);
    };
    c.bridge.pointer(c.win);
    assert.equal(c.bridge.continuing(c.win), true, 'the press goes to the editor');
    c.press('the second');
    c.type('x');
    await c.rest();
    assert.deepEqual([at, c.landed, c.messages], [['the first'], ['x at the second'], []]);
    // Left for another control of the shell it waits for nothing.
    c.keyboard(false);
    void commit();
    assert.deepEqual([at.length, c.bridge.continuing(c.win)], [2, false]);
});

test('Strong over a selection is made before the text typed after it', async () => {
    const c = await completing(commandsOver);
    c.shown.range = true;
    void c.commands.run('format.strong');
    c.type('x');
    assert.deepEqual(c.landed, [], 'nothing lands while the completion is held');
    await c.end();
    assert.deepEqual(c.landed, ['over the range: format', 'over the range: x']);
    assert.deepEqual(c.messages, []);
});

test('Strong given in Source is made there, though the person has gone to the page since', async () => {
    const c = await completing(commandsOver);
    c.type('a');
    c.pane.page = false;
    c.keyboard(false);
    const made = c.commands.run('format.strong');
    c.pane.page = true;
    c.keyboard(true);
    c.type('b');
    await c.end();
    assert.deepEqual(await made, { kind: 'ok' });
    assert.deepEqual([c.landed, c.messages], [['a', 'format in Source', 'b'], []]);
});

test('Undo between two letters undoes the first, whether a key or the phone asks', async () => {
    for (const asks of ['key', 'input event']) {
        const c = await completing(commandsOver);
        c.type('a');
        if (asks === 'key') void c.commands.run('edit.undo');
        else c.bridge.history(c.win, false);
        c.type('b');
        await c.end();
        assert.deepEqual([asks, c.landed, c.messages], [asks, ['a', 'undo', 'b'], []]);
    }
});

test('Cut takes the selection before the text typed after it', async () => {
    const c = await completing(commandsOver);
    c.shown.range = true;
    void c.bridge.clipboard(c.win, true);
    c.type('x');
    await c.end();
    assert.deepEqual(c.landed, ['over the range: nothing', 'x']);
    assert.deepEqual([c.messages, clipboard], [[], ['cut text']]);
});

test('Copy and Cut act at once when nothing is typed before them', async () => {
    for (const cut of [false, true]) {
        const c = await completing(commandsOver, true);
        c.shown.range = true;
        clipboard.length = 0;
        await c.bridge.clipboard(c.win, cut);
        c.type('x');
        await c.end();
        assert.deepEqual(clipboard, ['cut text']);
        const typed = cut ? ['over the range: nothing', 'x'] : ['over the range: x'];
        assert.deepEqual([c.landed, c.messages], [typed, []]);
    }
});

test('Ctrl+A selects the story after the text typed before it', async () => {
    const c = await completing(commandsOver);
    c.type('a');
    c.bridge.pending(c.win, 'move', { key: 'a', shift: false, unit: true });
    c.type('b');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['a', 'over the range: b'], []]);
});

test('text typed while a command runs waits for its result, with no completion about', async () => {
    const c = await completing(commandsOver, true);
    c.shown.range = true;
    const made = c.commands.run('format.strong');
    c.type('x');
    assert.deepEqual(await made, { kind: 'ok' });
    await c.end();
    assert.deepEqual(c.landed, ['over the range: format', 'over the range: x']);
    assert.deepEqual(c.messages, []);
});

test('a command whose turn never comes is not run, and is said', async () => {
    const c = await completing(commandsOver);
    c.type('a');
    const made = c.commands.run('edit.undo');
    c.input.interrupt('cancelled');
    assert.equal((await made).kind, 'refused');
    await c.end();
    assert.deepEqual(c.landed, []);
    assert.equal(c.messages.length, 1);
    assert.match(c.messages[0]!, /is kept/);
});

test('Undo pressed again while the first runs goes right after it, ahead of the letters', async () => {
    const c = await completing(commandsOver, true);
    c.holdPages();
    const step = (name: string) => async () => {
        c.landed.push(name);
        await pause(5);
        c.landed.push(`${name} answered`);
    };
    const steps = ['first', 'second'].map((name) => c.input.inTurn(step(name), { joins: true }));
    c.type('x');
    await Promise.all(steps);
    const answered = ['first', 'first answered', 'second', 'second answered'];
    assert.deepEqual(c.landed, answered, 'no page is waited for between them');
    c.showPages();
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [[...answered, 'x'], []]);
});

test('a command pressed elsewhere while only the page of what was typed is awaited runs at once', async () => {
    const c = await completing(commandsOver, true);
    c.holdPages();
    c.type('a');
    for (let i = 0; i < 40 && !c.landed.length; i++) await pause(5);
    assert.equal(c.input.continuation.pending, 0, 'what was typed has been sent');
    c.keyboard(false);
    const made = c.commands.run('edit.undo');
    for (let i = 0; i < 40 && c.landed.length < 2; i++) await pause(5);
    assert.deepEqual(c.landed, ['a', 'undo'], 'the page of the letter is not waited for');
    assert.equal((await made).kind, 'ok');
    c.showPages();
    await c.rest();
    assert.deepEqual(c.messages, []);
});

test('a command pressed elsewhere behind letters still unsent waits for them, and says so', async () => {
    const c = await completing(commandsOver);
    c.type('a');
    c.keyboard(false);
    // Ten seconds pass, on a clock of the test's own, while the letter cannot be sent.
    mock.timers.enable({ apis: ['setTimeout'] });
    const made = c.commands.run('edit.undo');
    mock.timers.tick(10000);
    mock.timers.reset();
    assert.deepEqual(c.messages, [say('input.command-waits')], 'the person is told it waits');
    await pause(30);
    assert.deepEqual(c.landed, [], 'it waits for the letter before it');
    await c.end();
    assert.equal((await made).kind, 'ok');
    assert.deepEqual(c.landed, ['a', 'undo']);
});

test('Undo pressed on the page after a letter whose page is held undoes it at once', async () => {
    const c = await completing(commandsOver, true);
    c.holdPages();
    c.type('a');
    for (let i = 0; i < 40 && !c.landed.length; i++) await pause(5);
    const made = c.commands.run('edit.undo');
    for (let i = 0; i < 40 && c.landed.length < 2; i++) await pause(5);
    assert.deepEqual(c.landed, ['a', 'undo'], 'the page of the letter is not waited for');
    assert.equal((await made).kind, 'ok');
    c.showPages();
    await c.rest();
    assert.deepEqual(c.messages, []);
});

test('Strong pressed on the page while its frame is replaced, after a letter whose page is held, waits for that page', async () => {
    const c = await completing(commandsOver, true);
    c.holdPages();
    c.type('a');
    for (let i = 0; i < 40 && !c.landed.length; i++) await pause(5);
    assert.equal(c.input.continuation.pending, 0, 'what was typed has been sent');
    await pause(20);
    c.frameReplaced();
    c.shown.range = true;
    const made = c.commands.run('format.strong');
    await pause(30);
    assert.deepEqual(c.landed, ['a'], 'the keyboard between two frames is still on the page');
    c.keyboard(true);
    c.showPages();
    await c.end();
    assert.equal((await made).kind, 'ok');
    assert.deepEqual(c.landed, ['a', 'over the range: format']);
    assert.deepEqual(c.messages, []);
});
