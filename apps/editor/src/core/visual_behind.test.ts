// What the person does in Source, or gives elsewhere than on the page, among what they type there
// (EDITOR_APP "One keyboard owner"): each is answered after all that was given before it.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { commandsOver } from '../testing/page_commands';
import { completing } from '../testing/held_completion';

const pause = (ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms));

/** Something done in Source, told among what lands on the page. */
const inSource = (landed: string[], text: string) => () => void landed.push(`source ${text}`);

test('what is done in Source behind letters on the page goes on once they landed, ahead of those typed after it', async () => {
    const c = await completing(undefined, true);
    assert.equal(c.input.behind(inSource(c.landed, 'w')), false, 'nothing waits');
    c.type('a');
    c.type('b');
    assert(c.input.behind(inSource(c.landed, 'x')));
    assert(c.input.behind(inSource(c.landed, 'y')));
    c.type('c');
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['a', 'b', 'source x', 'source y', 'c'], []]);
    assert.equal(c.input.behind(inSource(c.landed, 'z')), false, 'all are answered');
});

test('letters that do not land let what was done in Source behind them go on, and only they are kept', async () => {
    const c = await completing(undefined, true);
    c.type('a');
    c.type('b');
    c.input.behind(inSource(c.landed, 'x'));
    c.input.interrupt('cancelled');
    await c.rest();
    assert.deepEqual(c.landed, ['a', 'source x']);
    assert.equal(c.input.continuation.recovery, 'b');
    assert.equal(c.messages.length, 1);
    assert.match(c.messages[0]!, /is kept/);
});

test('letters typed on the page behind a command given elsewhere wait for it', async () => {
    const c = await completing(undefined, true);
    let end = () => {};
    const change = () =>
        new Promise<void>((resolve) => (end = () => (c.landed.push('changed'), resolve())));
    c.keyboard(false);
    const made = c.input.inTurn(change);
    c.keyboard(true);
    c.type('a');
    c.input.behind(inSource(c.landed, 'x'));
    c.type('b');
    await pause(20);
    assert.deepEqual(c.landed, []);
    end();
    await made;
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['changed', 'a', 'source x', 'b'], []]);
});

test('a press on the page behind a command given elsewhere waits for it, and the letters after it go there', async () => {
    const c = await completing(undefined, true);
    let end = () => {};
    const change = () =>
        new Promise<void>((resolve) => (end = () => ((c.shown.at = 'the change'), resolve())));
    c.keyboard(false);
    const made = c.input.inTurn(change);
    c.keyboard(true);
    assert.equal(c.bridge.carries(c.win), true, 'the page hands the press over');
    c.press('the second');
    c.type('a');
    await pause(20);
    assert.deepEqual([c.landed, c.shown.at], [[], '']);
    end();
    await made;
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['a at the second'], []]);
    assert.equal(c.bridge.carries(c.win), false);
});

test('Undo given elsewhere than on the page does not wait for letters typed there after it', async () => {
    const c = await completing(commandsOver, true);
    c.keyboard(false);
    const undone = c.commands.run('edit.undo');
    c.keyboard(true);
    c.type('a');
    assert.equal((await undone).kind, 'ok');
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['undo', 'a'], []]);
});

test('a letter typed on the page while an Undo given elsewhere is answered is an edit of its own', async () => {
    const c = await completing(commandsOver, true);
    c.type('a');
    await c.rest();
    c.keyboard(false);
    const undone = [c.commands.run('edit.undo'), c.commands.run('edit.redo')];
    c.keyboard(true);
    c.type('', 2);
    c.type('b');
    await Promise.all(undone);
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['a', 'undo', 'redo', 'action 2', 'b'], []]);
});

test('letters typed on the page are one typing run whatever is typed in Source meanwhile, until a press there', async () => {
    const c = await completing(undefined, true);
    const typed = async (text: string) => {
        c.type(text);
        await c.rest();
        return c.shown.run;
    };
    const first = await typed('a'),
        inSource = c.typedInSource();
    assert(first && first !== inSource, 'the page counts its own');
    assert.equal(await typed('b'), first);
    c.bridge.pointer(c.win);
    assert(![0, first, inSource].includes(await typed('c')), 'the press starts another');
});
