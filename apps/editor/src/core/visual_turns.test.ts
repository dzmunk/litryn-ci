// Commands pressed on the page take their turn among the keys typed there (EDITOR_APP "One keyboard
// owner"): what is pressed while pages complete, or while another command runs, acts in the order
// pressed, at the selection the page then shows.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createRegistry, type CommandContext } from '../commands/registry';
import { commandSpecs } from '../commands/specs';
import { createEvents } from '../state/events';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import { completing } from '../testing/held_completion';

/** The editor's commands over the session and the page. */
function commandsOver(services: object, message: (text: string) => void) {
    const { store, writers } = createStore(initialState());
    const context = {
        services,
        workspace: writers.workspace,
        state: () => store.get(),
        events: createEvents(),
        notify: message,
    } as unknown as CommandContext;
    return createRegistry(commandSpecs, context, store, writers.feedback);
}

const clipboard: string[] = [];
Object.defineProperty(globalThis, 'navigator', {
    value: { clipboard: { writeText: async (text: string) => void clipboard.push(text) } },
    configurable: true,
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
    c.input.interrupt('pointer');
    assert.equal((await made).kind, 'refused');
    await c.end();
    assert.deepEqual(c.landed, []);
    assert.equal(c.messages.length, 1);
    assert.match(c.messages[0]!, /is kept/);
});

test('Undo pressed again while the first runs joins it', async () => {
    const c = await completing(commandsOver, true);
    let running = 0,
        most = 0;
    const step = async () => {
        most = Math.max(most, ++running);
        await new Promise((resolve) => setTimeout(resolve, 5));
        running--;
    };
    await Promise.all([c.input.inTurn(step, true), c.input.inTurn(step, true)]);
    assert.equal(most, 2);
});
