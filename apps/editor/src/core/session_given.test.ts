// What the person gives the session to do and what they do in Source behind it (EDITOR_APP "One
// keyboard owner").
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { behindGiven, give } from './session_given';
import type { Session } from './session_state';

/** A session with nothing to send; `done` holds what was done, in order. */
function session() {
    const done: string[] = [];
    const s = {
        state: { sourceMoves: 0, given: [], givenWaiters: [], disconnected: true },
        deps: { status() {} },
    } as unknown as Session;
    Object.assign(s.state, {
        completion: {},
        barrierWaiters: [],
    });
    return {
        s,
        done,
        typed: (text: string) => behindGiven(s, () => void done.push(text)),
        /** Gives a command, on the page or in Source, which goes on until it is ended. */
        command(name: string, inSource = true) {
            let end = () => {};
            const run = () => {
                done.push(name);
                return new Promise<void>((resolve) => (end = resolve));
            };
            const made = give(s, run, inSource);
            return async () => {
                end();
                await made;
            };
        },
    };
}

test('what is typed in Source behind a command waits for it, ahead of the next', async () => {
    const { done, typed, command } = session();
    assert.equal(typed('w'), false, 'nothing is given');
    const strong = command('strong');
    assert(typed('x') && typed('y'));
    const centre = command('centre');
    assert(typed('z'));
    assert.deepEqual(done, ['strong'], 'a command given in Source waits its turn too');
    await strong();
    assert.deepEqual(done, ['strong', 'x', 'y', 'centre']);
    await centre();
    assert.deepEqual(done, ['strong', 'x', 'y', 'centre', 'z']);
    assert.equal(typed('w'), false, 'all are answered');
});

test('a command given on the page has its turn among the keys typed there', async () => {
    const { s, done, typed, command } = session();
    const centre = command('centre');
    typed('x');
    const strong = command('strong on the page', false);
    typed('y');
    assert.deepEqual(done, ['centre', 'strong on the page']);
    // It ends first: what was typed after it still follows what was typed before.
    await strong();
    assert.deepEqual(done.slice(2), []);
    await centre();
    assert.deepEqual(done.slice(2), ['x', 'y']);
    assert.equal(s.state.given.length, 0);
});

test('a command that fails lets what waits behind it go on', async () => {
    const { s, done, typed } = session();
    const failed = give(s, () => Promise.reject(Error('refused')), true);
    typed('x');
    await assert.rejects(failed, /refused/);
    assert.deepEqual(done, ['x']);
});
