import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createTypingRest, TYPING_REST_MS } from './typing_rest';

// The root element's dataset is all the rest writes; the page's caret layer is absent.
function rest() {
    const root = { dataset: {} as Record<string, string> } as unknown as HTMLElement;
    return { root, rest: createTypingRest({ root: () => root, page: () => null }) };
}

const wait = (ms: number) => new Promise((done) => setTimeout(done, ms));

test('typing rests once, TYPING_REST_MS after the last key, for every listener', async () => {
    const { root, rest: signal } = rest();
    const heard: string[] = [];
    signal.onRest(() => heard.push('a'));
    const remove = signal.onRest(() => heard.push('b'));
    signal.typed('insert');
    assert.equal(signal.typing, true);
    assert.equal(root.dataset.typing, '');
    await wait(TYPING_REST_MS / 2);
    signal.typed('delete');
    await wait(TYPING_REST_MS / 2 + 20);
    assert.deepEqual(heard, [], 'a later key moves the rest on');
    await wait(TYPING_REST_MS / 2 + 20);
    assert.deepEqual(heard, ['a', 'b']);
    assert.equal(signal.typing, false);
    assert.equal(root.dataset.typing, undefined);
    remove();
    signal.typed('insert');
    await wait(TYPING_REST_MS + 20);
    assert.deepEqual(heard, ['a', 'b', 'a'], 'a removed listener hears no more');
});

test('a caret move rests at once while typing, and is no rest otherwise', () => {
    const { rest: signal } = rest();
    let rests = 0;
    signal.onRest(() => rests++);
    signal.typed('move');
    assert.equal(rests, 0, 'nothing was typed');
    signal.typed('insert');
    const at = signal.typedAt;
    assert.notEqual(at, 0);
    signal.typed('move');
    assert.equal(rests, 1);
    assert.equal(signal.typing, false);
    assert.equal(signal.typedAt, at, 'a move is no key typed');
    signal.commanded();
    assert.equal(signal.typedAt, 0, 'what a command set is no typing');
});
