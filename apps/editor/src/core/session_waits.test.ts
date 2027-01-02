import { test } from 'node:test';
import assert from 'node:assert/strict';
import { ChangeSet, Text } from '@codemirror/state';
import { STAND_INS } from '../../host/protocol_constants.mjs';
import { say } from '../messages/say';
import {
    queryFixes,
    queryParagraph,
    queryProblems,
    querySourceAt,
    queryTypography,
} from './session_queries';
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
        pendingBytes: 0,
        wantedRender: false,
        queryWaiters: [],
        querying: false,
        given: [],
        givenWaiters: [],
        trustWaiting: 0,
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
            rested: async () => {},
            paragraphSet: () => {},
            formatsOver: () => {},
        },
        publication: {
            retire: () => {},
            pendingPages: () => null,
            pendingNear: () => false,
            selecting: () => false,
            upToDate: () => true,
        },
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
        ask: async (route: string, body: { revision: string }) => {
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

test('a problem is asked about once typing rests, only in the revision then shown', async () => {
    const answers: Record<string, string> = {
        'textDocument/codeAction': '[]',
        'litryn/problems': '[{"stands":1,"command":3,"note":"a note"}]',
    };
    const s = session();
    const resting: (() => void)[] = [];
    const sent: string[] = [];
    Object.assign(s.deps.input, {
        rested: () => new Promise<void>((rested) => resting.push(rested)),
    });
    Object.assign(s.deps, {
        ask: async (route: string, body: { revision: string; method: string }) => {
            sent.push(`${route} ${body.revision} ${body.method}`);
            return { answered: answers[body.method] };
        },
    });
    const problems = [{ key: 1, code: 2005, at: 3, length: 6, from: 3, to: 9 }];
    const replaced = queryFixes(s, problems, { document: 'd', revision: '1' });
    s.state.current = { ...s.state.current!, revision: '2' };
    const shown = queryFixes(s, problems, { document: 'd', revision: '2' });
    const told = queryProblems(s, problems, { document: 'd', revision: '2' });
    assert.equal(await settled(shown), false, 'it waits while the person types');
    assert.deepEqual(sent, [], 'no question meanwhile');
    resting.forEach((rested) => rested());
    await assert.rejects(replaced, { message: say('editor.changed-meanwhile') });
    assert.deepEqual(await shown, [[]]);
    assert.deepEqual(await told, [{ note: 'a note', command: 3, stands: STAND_INS[1] }]);
    assert.deepEqual(
        sent,
        ['language 2 textDocument/codeAction', 'language 2 litryn/problems'],
        'one question each at the rest',
    );
});

/** A host holding its paragraph answers until released, in the order asked (`hold`), and
 * answering any other question with `alone`. */
function host(s: Session, alone: object, hold = true) {
    const sent: { route: string; story?: unknown }[] = [];
    const held: ((answer: object) => void)[] = [];
    Object.assign(s.deps, {
        ask: (route: string, body: { revision: string; story?: string }) => {
            sent.push({ route, story: body.story });
            if (route !== 'paragraph-settings')
                return Promise.resolve({ document: 'd', revision: body.revision, ...alone });
            return hold ? new Promise((answer) => held.push(answer)) : Promise.resolve(paragraph());
        },
    });
    return { sent, held };
}
const paragraph = (story?: object) => ({
    document: 'd',
    revision: '1',
    status: 0,
    composition: null,
    reveal: null,
    ...(story ? { story } : {}),
});
const line = { status: 0, composition: { composer: 'line' } };
/** A paragraph's question at `revision` of the selection `target`, reading `story` besides. */
const asked = (revision: string, target: string, story: string, fresh = () => true) => ({
    document: 'd',
    revision,
    target: [target],
    caret: null,
    story,
    fresh,
});

test('a paragraph question whose selection moved on while it waited is never sent', async () => {
    const s = session();
    const { sent } = host(s, line, false);
    let moved = false;
    s.state.busy = true;
    const stale = queryParagraph(
        s,
        asked('1', 'a', 'notes', () => !moved),
    );
    moved = true;
    s.state.busy = false;
    releaseWaits(s);
    assert.equal(await stale, null);
    assert.deepEqual(sent, [], 'nothing was sent');
    // The story it would have read besides is read alone.
    const story = await queryTypography(s, { story: 'notes' }, 'd', '1');
    assert.deepEqual(story, { document: 'd', revision: '1', ...line });
    assert.deepEqual(sent, [{ route: 'story-settings', story: 'notes' }]);
});

test('a story read besides a paragraph is the Story composer’s at that revision, read once', async () => {
    const s = session();
    const { sent, held } = host(s, line);
    const first = queryParagraph(s, asked('1', 'a', 'notes'));
    held[0]!(paragraph({ status: 0, composition: { composer: 'paragraph' } }));
    await first;
    assert.deepEqual(await queryTypography(s, { story: 'notes' }, 'd', '1'), {
        document: 'd',
        revision: '1',
        status: 0,
        composition: { composer: 'paragraph' },
    });
    const again = queryParagraph(s, asked('1', 'b', 'notes'));
    held[1]!(paragraph());
    await again;
    assert.deepEqual(
        sent,
        [
            { route: 'paragraph-settings', story: 'notes' },
            { route: 'paragraph-settings', story: undefined },
        ],
        'the composer asked nothing, and the story was read once at its revision',
    );
    s.state.current = { ...s.state.current!, revision: '2' };
    void queryParagraph(s, asked('2', 'b', 'notes'));
    assert.equal(sent[2]!.story, 'notes', 'read besides again at another revision');
});

test('a story refused besides leaves the paragraph answered; one read alone is not read besides', async () => {
    const s = session();
    const { sent, held } = host(s, line);
    const refused = queryParagraph(s, asked('1', 'a', 'gone'));
    held[0]!(paragraph({ status: 9, composition: null }));
    assert.equal((await refused)?.status, 0, 'the paragraph is answered');
    const gone = await queryTypography(s, { story: 'gone' }, 'd', '1');
    assert.equal(gone.status, 9, 'the story is refused, as asked alone');
    await queryTypography(s, { story: 'notes' }, 'd', '1');
    void queryParagraph(s, asked('1', 'a', 'notes'));
    assert.deepEqual(sent, [
        { route: 'paragraph-settings', story: 'gone' },
        { route: 'story-settings', story: 'notes' },
        { route: 'paragraph-settings', story: undefined },
    ]);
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
