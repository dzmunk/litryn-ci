import { test } from 'node:test';
import assert from 'node:assert/strict';
import { ChangeSet, Text } from '@codemirror/state';
import { say } from '../messages/say';
import { querySourceAt } from './session_queries';
import { queueSource, sourceBarrier } from './session_queue';
import { inSlot } from './session_slot';
import { type Session, disconnect, releaseWaits } from './session_state';

// The session's timers (completion of pending pages) are the page's window's.
Object.assign(globalThis, { window: globalThis });

// A connected, idle session whose shell is never drawn again: as in a hidden tab, or while typing
// on the page defers every drawing to a frame that keeps being put off.
function session(): Session {
    const state = {
        current: { document: 'd', revision: '1' },
        busy: false,
        disconnected: false,
        pending: [],
        following: [],
        ahead: [],
        pendingBytes: 0,
        wantedRender: false,
        queryWaiters: [],
        querying: false,
        historyWaiting: 0,
        trustWaiting: 0,
        busyYields: false,
        barrierWaiters: [],
        renderSchedule: { pending: false },
        completion: {
            timer: 0,
            waiting: false,
            failed: null,
            held: () => false,
            gesture: () => false,
        },
    };
    const deps = {
        source: { composing: false },
        input: {
            active: false,
            holding: false,
            refreshFormats: async () => {},
            paragraphSet: () => {},
        },
        publication: { retire: () => {}, pendingPages: () => null, upToDate: () => true },
        message: () => {},
        status: () => {},
    };
    return { state, deps } as unknown as Session;
}

const settled = async (promise: Promise<unknown>) => {
    let done = false;
    void promise.then(
        () => (done = true),
        () => (done = true),
    );
    for (let i = 0; i < 10; i++) await new Promise((next) => setTimeout(next, 0));
    return done;
};

test('a wait for the session goes on when the query holding it ends, the shell undrawn', async () => {
    const s = session();
    let answer = () => {};
    const query = inSlot(s, () => new Promise<void>((done) => (answer = done)));
    const barrier = sourceBarrier(s);
    assert.equal(await settled(barrier), false, 'it waits while the query holds the session');
    answer();
    await query;
    assert.equal(await settled(barrier), true, 'it goes on once the session is free');
    assert.equal(s.state.barrierWaiters.length, 0);
});

test('a read that waited behind an edit is not sent once its revision is replaced', async () => {
    const s = session();
    const at = { document: 'd', revision: '1' };
    const sent: string[] = [];
    const target = Array(10).fill('0') as string[];
    Object.assign(s.deps, {
        post: async (route: string, body: { revision: string }) => {
            sent.push(`${route} ${body.revision}`);
            return {};
        },
    });
    s.state.busy = true;
    const mapped = querySourceAt(s, target, false, at.document, at.revision);
    const held = inSlot(s, async () => sent.push('held'), at);
    const unnamed = inSlot(s, async () => sent.push('unnamed'));
    const refused = [mapped, held].map((read) =>
        assert.rejects(read, { message: say('editor.changed-meanwhile') }),
    );
    assert.equal(await settled(mapped), false, 'it waits while the edit holds the session');
    s.state.current = { ...s.state.current!, revision: '2' };
    s.state.busy = false;
    releaseWaits(s);
    await Promise.all([...refused, unnamed]);
    assert.deepEqual(sent, ['unnamed'], 'no read of the replaced revision was sent');
    await querySourceAt(s, target, false, at.document, '2');
    assert.deepEqual(sent, ['unnamed', 'reveal 2'], 'a read of the current revision is');
});

test('a wait for the session goes on, refused, when the session is lost', async () => {
    const s = session();
    s.state.busy = true;
    const barrier = sourceBarrier(s);
    assert.equal(await settled(barrier), false);
    disconnect(s, 'lost');
    assert.equal(await settled(barrier), true, 'it goes on once the session is lost');
    await assert.rejects(barrier);
});

test('a wait for the session stays while work still holds it', async () => {
    const s = session();
    let answer = () => {};
    const query = inSlot(s, () => new Promise<void>((done) => (answer = done)));
    const barrier = sourceBarrier(s);
    // Source typed meanwhile is queued behind the query: the session is not free when it ends.
    (s.state.pending as unknown[]).push({});
    s.state.busy = true;
    answer();
    await query;
    assert.equal(await settled(barrier), false);
    assert.equal(s.state.barrierWaiters.length, 1);
});

test('edits past the limit of those waiting are all still kept, once, though none is sent', () => {
    const s = session();
    let said = 0;
    Object.assign(s.deps.source, { changes: (set: ChangeSet) => ({ items: [set], bytes: 1 }) });
    Object.assign(s.deps, { message: () => said++ });
    s.state.busy = true;
    for (let i = 0; i < 300; i++)
        queueSource(s, ChangeSet.of({ from: i, insert: String(i % 10) }, i));
    assert.equal(s.state.pending.length, 256);
    assert.equal(s.state.pendingBytes, 256);
    assert(s.state.disconnected);
    assert.equal(said, 1);
    const text = s.state.pending.reduce((doc, { set }) => set.apply(doc), Text.of(['']));
    assert.equal(text.toString(), Array.from({ length: 300 }, (_, i) => i % 10).join(''));
});
