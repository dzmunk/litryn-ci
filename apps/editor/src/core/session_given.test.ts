// What the person gives the session to do and what they do in Source behind it (EDITOR_APP "One
// keyboard owner").
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { type How, behindGiven, give, running } from './session_given';
import { type Session, stepNext } from './session_state';

type Turn = (start: () => Promise<void | null>) => Promise<void | null>;
/** Its turn is now. */
const atOnce = <T>(start: () => Promise<T | null>) => start();
const pause = () => new Promise<void>((resolve) => setTimeout(resolve, 0));

/** A session with nothing to send; `done` holds what was done, in order. */
function session() {
    const done: string[] = [];
    const s = {
        state: { sourceMoves: 0, given: [], givenWaiters: [], disconnected: true },
        deps: {
            status() {},
            input: { onPage: true, refreshFormats: () => done.push('refreshed') },
        },
    } as unknown as Session;
    Object.assign(s.state, {
        completion: {},
        barrierWaiters: [],
    });
    return {
        s,
        done,
        /** Text typed in Source. */
        typed: (text: string) => behindGiven(s, () => void done.push(text)),
        /** Gives a command, which goes on until it is ended; `turn` starts it among the keys typed on
         * the page. */
        command(name: string, turn: Turn = atOnce, how?: How) {
            let end = () => {};
            const run = () => {
                done.push(name);
                return new Promise<void>((resolve) => (end = resolve));
            };
            const made = give(s, run, turn, how);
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

test('a command waits for its turn among the keys typed on the page, and what is given after it too', async () => {
    const { s, done, typed, command } = session();
    let begin = () => {};
    const strong = command(
        'strong on the page',
        (start) => new Promise((resolve) => (begin = () => resolve(start()))),
    );
    typed('x');
    const centre = command('centre');
    typed('y');
    assert.deepEqual(done, [], 'the one given last waits for the first');
    begin();
    await pause();
    assert.deepEqual(done, ['strong on the page']);
    await strong();
    assert.deepEqual(done, ['strong on the page', 'x', 'centre']);
    await centre();
    assert.deepEqual(done.slice(3), ['y']);
    assert.equal(s.state.given.length, 0);
});

test('a command that fails, or is never begun, lets what waits behind it go on', async () => {
    const { s, done, typed, command } = session();
    const failed = give(s, () => Promise.reject(Error('refused')), atOnce);
    typed('x');
    await assert.rejects(failed, /refused/);
    assert.deepEqual(done, ['x']);
    // What was typed on the page before it did not land: it is dropped.
    const dropped = command('dropped', async () => null);
    typed('y');
    await dropped();
    assert.deepEqual(done, ['x', 'y']);
});

test('a command given in a document another has replaced does nothing', async () => {
    const { s, done, command } = session();
    const first = command('first'),
        second = command('second');
    s.state.current = { document: 'e' } as never;
    await first();
    await second();
    assert.deepEqual(done, ['first']);
    assert.equal(s.state.given.length, 0);
});

test('an Undo holds the pages back once its turn has come, not while keys before it wait for them', async () => {
    const { s, command } = session();
    let begin = () => {};
    const undone = command(
        'undo',
        (start) => new Promise((resolve) => (begin = () => resolve(start()))),
        { step: true },
    );
    assert.equal(stepNext(s.state), false);
    begin();
    assert.equal(stepNext(s.state), true);
    await undone();
    assert.equal(stepNext(s.state), false);
});

test('a command runs in the pane it was given in, the formats of the one in use shown after it', async () => {
    const { s, done, command } = session();
    const centre = command('centre', atOnce, { page: true }),
        strong = command('strong', atOnce, { page: false });
    assert.equal(running(s)?.page, true);
    await centre();
    assert.equal(running(s)?.page, false, 'the person has gone to the page since');
    await strong();
    assert.equal(running(s), undefined);
    assert.deepEqual(done, ['centre', 'strong', 'refreshed']);
});

test('a move of the caret that waits in Source was made before the next command given', async () => {
    const { s, command } = session();
    const strong = command('strong', atOnce, { page: false });
    behindGiven(s, () => void s.state.sourceMoves++);
    const centre = command('centre');
    const next = s.state.given[1]!;
    await strong();
    assert.equal(s.state.sourceMoves, 1);
    assert.equal(next.moves, 1, 'the caret has not moved since it was given');
    await centre();
});
