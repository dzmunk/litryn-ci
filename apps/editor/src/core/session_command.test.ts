import { test } from 'node:test';
import assert from 'node:assert/strict';
import { command } from './session_command';
import { behindGiven, give } from './session_given';
import { ChangeRefused, changePublishing } from './session_publishing';
import { pump } from './session_queue';
import { inSlot } from './session_slot';
import { type Session, disconnect } from './session_state';
import { say } from '../messages/say';

Object.assign(globalThis, { window: globalThis, location: { href: 'http://editor.test/' } });

/** The page, holding a caret or none, as the session has it. */
const publicationOf = (page: { active: boolean; caret: boolean }) => ({
    installedUrl: 'http://editor.test/page',
    frame: {
        contentWindow: {
            litrynPreview: {
                isActive: () => page.active,
                observe: () => ({}),
                selectionState: () => ({ nativeSelection: page.caret ? {} : null }),
            },
        },
    },
    retire: () => void (page.active = page.caret = false),
    pendingPages: () => null,
    pendingNear: () => false,
    selecting: () => false,
    base: () => null,
    upToDate: () => false,
});

/** What the worker answers at `revision`: a step to undo and one to redo. */
const snapshot = (revision: number) => ({
    document: 'd',
    revision: String(revision),
    highWater: '0',
    status: 0,
    committed: true,
    cursor: 5,
    steps: 9,
    postSelection: { from: 0, to: 0 },
    problems: [],
});

/** An idle session over a page that holds a caret or none, which each command that changes the
 * document takes away with the page it replaces; `answer` answers the request in flight, `sent`
 * holds what each was. */
function session(caret: boolean) {
    const page = { active: true, caret },
        told: string[] = [],
        sent: unknown[] = [],
        answers: ((next: object) => void)[] = [];
    const state = {
        current: snapshot(1),
        changing: 0,
        pending: [],
        behind: [],
        given: [],
        givenWaiters: [],
        wantedRender: false,
        completion: { timer: 0, waiting: false, failed: null, held: () => false },
        renderSchedule: {
            pending: false,
            request: () => void (state.wantedRender = true),
            consume() {},
        },
        barrierWaiters: [],
        queryWaiters: [],
    };
    const deps = {
        source: { ready: false, composing: false, reveal() {}, position() {} },
        input: {
            onPage: true,
            active: false,
            interrupt() {},
            refreshFormats: async () => {},
            paragraphSet: () => void told.push('paragraph set'),
            formatsOver: (revision: string, stays: boolean, kept: boolean) =>
                void told.push(
                    `at ${revision}${stays ? ' what is chosen' : ''}${kept ? ' formats kept' : ''}`,
                ),
        },
        declarations: () => 'readable',
        publication: publicationOf(page),
        events: { emit: (name: string) => void told.push(name) },
        post(route: string, body: { kind?: string }) {
            sent.push(body.kind ?? route);
            return new Promise((resolve) => answers.push(resolve));
        },
        // Typing's reply; the render it carries is none.
        exchange: () =>
            new Promise((resolve) => answers.push((reply) => resolve({ reply, rendered: null }))),
        checkpoint() {},
        message() {},
        status() {},
        stageTiming: {},
    };
    return {
        s: { state, deps } as unknown as Session,
        told,
        sent,
        async answer(revision: number, history: object = {}) {
            answers.shift()!({ ...snapshot(revision), ...history });
            await new Promise((next) => setTimeout(next, 0));
        },
    };
}

test('a refused publishing change leaves the message to the command or its field', async () => {
    const { s, answer, sent } = session(false);
    const messages: string[] = [];
    s.deps.message = (text) => void messages.push(text);
    const refused = assert.rejects(
        changePublishing(s, { kind: 'page-create', pageId: 'q' }, 'd', '1'),
        ChangeRefused,
    );
    await new Promise((next) => setTimeout(next, 0));
    assert.deepEqual(sent, ['page-create']);
    await answer(1, { status: 1, committed: false });
    await refused;
    assert.deepEqual(messages, []);
    assert.equal(s.state.changing, 0);
});

test('a refused file inserted at the caret keeps its page and selection', async () => {
    const { s, sent, answer } = session(true);
    const page = s.deps.publication.frame.contentWindow!.litrynPreview!;
    const selected = () => page.isActive() && !!page.selectionState().nativeSelection;
    const refused = assert.rejects(
        changePublishing(
            s,
            {
                kind: 'image-edit',
                operation: 'insert',
                imageId: '',
                digest: 'aa'.repeat(32),
                png: 'dGV4dA==',
                visual: true,
                target: Array<string>(10).fill('1'),
                from: 0,
                to: 0,
                place: 'line',
            },
            'd',
            '1',
        ),
        ChangeRefused,
    );
    await new Promise((next) => setTimeout(next, 0));
    assert.deepEqual(sent, ['image-edit']);
    assert.equal(selected(), true);
    await answer(1, {
        status: 1,
        committed: false,
        preview: 'current',
        artifact: { url: '/page' },
    });
    await refused;
    assert.equal(selected(), true);
    assert.equal(s.state.wantedRender, false);
});

test('a refused command without a field reports its own message', async () => {
    const { s, answer } = session(false);
    const messages: string[] = [];
    s.deps.message = (text) => void messages.push(text);
    const pending = command(s, 'paragraph-kind');
    await answer(1, { status: 1, committed: false });
    await pending;
    assert.deepEqual(messages, [say('session.change-refused')]);
});

/** Undo or Redo pressed, as its command gives it. */
const press = (s: Session, kind: 'undo' | 'redo') =>
    give(
        s,
        () => command(s, kind),
        (start) => start(),
        { step: true },
    );

test('Undo pressed again while the page is being replaced keeps the keyboard on it', async () => {
    const { s, told, answer } = session(true);
    const first = press(s, 'undo');
    // The first took the page's caret with the page: the second is given on it all the same.
    const second = press(s, 'undo');
    await answer(2);
    await answer(3);
    await Promise.all([first, second]);
    assert.deepEqual(told, []);
});

test('Undo on a page with no caret leaves the keyboard to Source', async () => {
    const { s, told, answer } = session(false);
    const undone = [press(s, 'undo'), press(s, 'undo')];
    await answer(2);
    await answer(3);
    await Promise.all(undone);
    assert.deepEqual(told, ['focus-source', 'focus-source']);
});

test('Undo given in Source leaves the keyboard on the page the person goes to before its answer', async () => {
    const { s, told, answer } = session(true);
    const input = s.deps.input as { onPage: boolean };
    input.onPage = false;
    const undone = press(s, 'undo');
    input.onPage = true;
    await answer(2);
    await undone;
    assert.deepEqual(told, []);
});

test('Undo and Redo pressed while the first is answered go in the order pressed, one render after', async () => {
    const { s, sent, answer } = session(true);
    const first = press(s, 'undo'),
        redone = press(s, 'redo');
    assert.equal(s.state.given.length, 2, 'both are taken at once');
    // The first is in flight, and still one of them until it is answered. A panel's reading asked
    // for meanwhile waits for them all.
    assert.deepEqual([sent, s.state.busy], [['undo'], true]);
    let read = () => {};
    const panel = inSlot(s, () => new Promise<void>((resolve) => (read = resolve)));
    await answer(2);
    const last = press(s, 'undo');
    await answer(3);
    await answer(4);
    assert.deepEqual(sent, ['undo', 'redo', 'undo', 'render']);
    await Promise.all([first, redone, last]);
    assert.equal(s.state.given.length, 0);
    await answer(4);
    assert.equal(s.state.querying, true, 'the panel reads');
    read();
    await panel;
});

test('what is typed in Source behind a press goes on once it is answered, ahead of the next one', async () => {
    const { s, sent, answer } = session(true);
    const typed = (text: string) => behindGiven(s, () => void sent.push(text));
    assert.equal(typed('w'), false, 'nothing waits yet');
    const first = press(s, 'undo');
    assert(typed('x') && typed('y'));
    const second = press(s, 'undo');
    assert(typed('z'));
    await answer(2);
    assert.deepEqual(sent, ['undo', 'x', 'y', 'undo']);
    await answer(3);
    assert.deepEqual(sent.slice(4), ['z', 'render']);
    await Promise.all([first, second]);
    assert.equal(typed('w'), false, 'nor any longer');
});

test('Undo behind a command waits for it and what was typed since, the render it needs going', async () => {
    const { s, sent, answer } = session(true);
    let end = () => {};
    const ends = () => new Promise<void>((resolve) => (end = resolve));
    const made = give(s, ends, (start) => start());
    behindGiven(s, () => void sent.push('x'));
    const undone = press(s, 'undo');
    s.state.wantedRender = true;
    void pump(s);
    await answer(1);
    assert.deepEqual(sent, ['render'], 'it has not ended');
    s.state.wantedRender = true;
    end();
    await made;
    await answer(2);
    assert.deepEqual(sent, ['render', 'x', 'undo', 'render']);
    await undone;
});

test('what is typed in Source behind Trust, which leaves the text as it is, does not wait for it', async () => {
    const { s, sent, answer } = session(true);
    const messages: string[] = [];
    s.deps.message = (text) => void messages.push(text);
    const typed = () => behindGiven(s, () => {});
    s.state.busy = true;
    const trusted = command(s, 'trust');
    assert.equal(typed(), false, 'while it waits its turn');
    // The source typed has landed before it: it was pressed on another.
    s.state.current = snapshot(2) as never;
    s.state.busy = false;
    void pump(s);
    assert.equal(await trusted, null);
    assert.deepEqual([sent, messages], [[], [say('session.trust-changed')]]);
    const again = command(s, 'trust');
    await new Promise((next) => setTimeout(next, 0));
    assert.deepEqual([sent, typed()], [['trust'], false], 'nor while it is answered');
    assert(!s.state.unanswered);
    await answer(2);
    await again;
});

test('a press with no step to take lets the one behind it go', async () => {
    const { s, sent, answer } = session(true);
    const presses = (['redo', 'redo', 'undo'] as const).map((kind) => press(s, kind));
    await answer(2, { cursor: 9 });
    assert.deepEqual(sent, ['redo', 'undo']);
    await answer(3);
    assert.deepEqual(
        (await Promise.all(presses)).map((made) => made?.revision),
        ['2', undefined, '3'],
    );
});

test('a change Source cannot take leaves what it shows, and what a Save of it lacks', async () => {
    const { s, sent, answer } = session(true);
    const shown = Object.assign(s.state.current!, { projection: 'one' });
    Object.assign(s.deps.source, {
        ready: true,
        applyRemote() {
            throw Error('The pane refuses it.');
        },
    });
    s.state.unjoined = null;
    const made = press(s, 'undo');
    await answer(2, { projection: 'two', patch: { from: 0, to: 3, inserted: 3 } });
    await made;
    assert.deepEqual(sent, ['undo']);
    assert.equal(s.state.current?.revision, '2');
    assert.deepEqual([s.state.unjoined, s.state.unanswered], [shown, { text: '' }]);
    assert(s.state.disconnected);
});

test('a press that waits when the connection is lost says so', async () => {
    const { s, sent } = session(true);
    const messages: string[] = [];
    s.deps.message = (text) => void messages.push(text);
    s.state.busy = true;
    const undone = press(s, 'undo');
    disconnect(s, '');
    assert.equal(await undone, null);
    assert.deepEqual([sent, messages.at(-1)], [[], say('editor.connection-lost')]);
});

/** What the page's input is told of the caret once the edit is made, `kept` as its reply says. */
async function caretTold(kind: string, extra: object = {}, kept = false) {
    const { s, told, answer } = session(true);
    const made = command(s, kind, { ...extra });
    await new Promise((next) => setTimeout(next, 0));
    await answer(2, kept ? { formatsKept: true } : {});
    await made;
    return told.filter((name) => /paragraph|^at/.test(name));
}

test('what is chosen at the caret stays over its paragraph’s setting and a new paragraph, no other edit', async () => {
    const stays = ['at 2 what is chosen'];
    assert.deepEqual(await caretTold('paragraph-fields'), ['paragraph set', ...stays]);
    assert.deepEqual(await caretTold('visual', { action: 1, text: '' }), stays);
    assert.deepEqual(await caretTold('visual', { action: 0, text: '\n' }), stays);
    assert.deepEqual(await caretTold('visual', { action: 0, text: 'x\u2029' }), stays);
    assert.deepEqual(await caretTold('visual', { action: 0, text: 'x' }), []);
    assert.deepEqual(await caretTold('visual', { action: 2, text: '' }), []);
});

test('what an edit kept for the text typed next is held at the caret, what was chosen only over a new paragraph', async () => {
    const deleted = await caretTold('visual', { action: 2, text: '' }, true);
    assert.deepEqual(deleted, ['at 2 formats kept']);
    const entered = await caretTold('visual', { action: 1, text: '' }, true);
    assert.deepEqual(entered, ['at 2 what is chosen formats kept']);
});
