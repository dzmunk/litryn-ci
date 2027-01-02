import { test } from 'node:test';
import assert from 'node:assert/strict';
import { toolTurns } from './tool_turn';

/** What the editor says of typed text on its way, and what was done and said. */
function editor() {
    const turns: (() => Promise<unknown>)[] = [],
        said: string[] = [],
        chosen: string[] = [];
    const state = { pending: false, sourceComposition: false, continuation: { active: false } };
    const ports = Object.assign(state, {
        inTurn: (run: () => Promise<unknown>) =>
            new Promise((resolve) => turns.push(() => run().then(resolve))),
    }) as unknown as Parameters<typeof toolTurns>[0];
    const tools = toolTurns(ports, {
        pending: () => state.pending,
        busy: () => Error('still updating'),
        notice: (why) => said.push(why),
    });
    return { state, tools, turns, said, chosen, take: (name: string) => take(tools, chosen, name) };
}
const take = (tools: ReturnType<typeof toolTurns>, chosen: string[], name: string) =>
    tools.take(() => void chosen.push(name));

test('a tool is taken at once with nothing typed on its way', () => {
    const { take, turns, said, chosen } = editor();
    take('select');
    assert.deepEqual([chosen, said, turns.length], [['select'], [], 0]);
});

test('a tool pressed while typed text lands is taken once it has, and nothing is said', async () => {
    const { state, take, turns, said, chosen } = editor();
    Object.assign(state, { pending: true, continuation: { active: true } });
    take('select');
    assert.deepEqual([chosen, said, turns.length], [[], [], 1]);
    await turns[0]!();
    assert.deepEqual([chosen, said], [['select'], []]);
});

test('text being composed refuses a tool, and says so', () => {
    const { state, take, turns, said, chosen } = editor();
    state.pending = true;
    take('select');
    Object.assign(state, { sourceComposition: true, continuation: { active: true } });
    take('frame');
    assert.deepEqual([chosen, turns.length], [[], 0]);
    assert.deepEqual(said, ['still updating', 'still updating']);
});

test('a tool whose turn was dropped with what was typed before it says so', async () => {
    const said: string[] = [];
    const ports = {
        sourceComposition: false,
        continuation: { active: true },
        inTurn: () => Promise.resolve(null),
    } as unknown as Parameters<typeof toolTurns>[0];
    const typed = { pending: () => true, busy: () => Error(), notice: (w: string) => said.push(w) };
    toolTurns(ports, typed).take(() => said.push('taken'));
    await new Promise((done) => setTimeout(done));
    assert.equal(said.length, 1);
    assert.notEqual(said[0], 'taken');
});

test('a press on a tool leaves the keyboard on the page while typed text lands', () => {
    const { state, tools } = editor();
    const button = new EventTarget() as unknown as HTMLElement;
    tools.guard(button);
    const press = () => {
        const event = new Event('pointerdown', { cancelable: true });
        button.dispatchEvent(event);
        return event.defaultPrevented;
    };
    assert.equal(press(), false);
    state.pending = true;
    assert.equal(press(), true);
});
