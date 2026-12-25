// Source typed while what was typed on the page before it still lands (EDITOR_APP "One keyboard
// owner"): shown at once, sent after it, and never written over by it.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { ChangeSet, Text } from '@codemirror/state';
import { adopt } from './session_adopt';
import { queueSource } from './session_queue';
import { createSessionState } from './session_state';
import { give, note } from './session_given';
import { follow, followed, touches, typedOver } from './source_following';
import { continueVisual } from './visual_continue';
import { createVisualInputState } from './visual_input_state';
import { pendingInput } from './visual_pending';

Object.assign(globalThis, {
    window: globalThis,
    document: {},
    location: { href: 'http://editor.test/' },
});
const pause = (ms = 0) => new Promise<void>((resolve) => setTimeout(resolve, ms));

/** A document: what the source pane shows and what the worker holds. */
function shownDocument(text: string) {
    const pane = { text },
        held = { revision: 1, text };
    const apply = (set: ChangeSet) =>
        (pane.text = set.apply(Text.of(pane.text.split('\n'))).toString());
    const snapshot = (patch?: object) => ({
        document: 'd',
        revision: String(held.revision),
        ackRevision: String(held.revision),
        highWater: String(held.revision),
        projection: held.text,
        preview: 'current',
        status: 0,
        committed: !!patch,
        patch,
        source: '',
        atoms: [],
    });
    return { pane, held, apply, snapshot, selected: [] as number[][] };
}
type Shown = ReturnType<typeof shownDocument>;

/** The source pane, as the session uses it. */
const sourcePane = ({ pane, apply, selected }: Shown) => ({
    ready: true,
    composing: false,
    text: () => pane.text,
    position() {},
    applyRemote: apply,
    select: (from: number, to: number) => void selected.push([from, to]),
    showAtoms() {},
    showProblems() {},
    changes(set: ChangeSet) {
        const items: object[] = [];
        set.iterChanges((from, to, _a, _b, insert) =>
            items.push({ from, to, insert: insert.toString() }),
        );
        return { items, bytes: items.length };
    },
});

type Body = Record<string, unknown>;

/** The session over that document, each source edit it sends kept in `sent` and never answered; the
 * page's caret stands at `caret`, and `waits` says whether what is typed there still lands. */
function heldSession(shown: Shown, sent: Body[], caret: number, waits: () => boolean) {
    const post = (route: string, body: Body): Promise<unknown> => {
        if (route === 'reveal')
            return Promise.resolve({
                ...shown.snapshot(),
                postSelection: { from: caret, to: caret },
            });
        sent.push(body);
        return new Promise(() => {});
    };
    const s = createSessionState(
        {
            source: sourcePane(shown),
            publication: {
                frame: { contentWindow: null },
                retire() {},
                upToDate: () => true,
                pendingPages: () => null,
                base: () => null,
            },
            input: {
                get active() {
                    return waits();
                },
                get open() {
                    return waits();
                },
                onPage: true,
                interrupt() {},
                async refreshFormats() {},
            },
            stageTiming: {},
            checkpoint() {},
            status() {},
            message() {},
            exchange: (body: Body) => post('command', body),
            post,
            ask: post,
        } as never,
        () => {},
    );
    s.state.current = shown.snapshot() as never;
    return s;
}

/** The page's input over the session, a letter landing at `caret` once `gate.open` lets it. */
function pageInput(shown: Shown, s: ReturnType<typeof createSessionState>, caret: number) {
    const landed: string[] = [],
        messages: string[] = [],
        gate: { open?: () => void } = {};
    const { held, snapshot } = shown;
    const litrynPreview = {
        publication: 'p',
        identity: { revision: '1' },
        isActive: () => true,
        selectionState: () => ({ nativeSelection: { collapsed: true } }),
        commandSelection: () => ['target'],
        focusInput: () => true,
    };
    const session = {
        get current() {
            return s.state.current;
        },
        get following() {
            return s.state.following;
        },
        busy: false,
        pending: [],
        querying: false,
        sourceBoundary: 0,
        settled: async () => {},
        waitSlot: async () => {},
        follow: () => follow(s),
        typedOver: (target: string[]) => typedOver(s, target),
        async command(_: string, { text: typed }: { text: string }) {
            await new Promise<void>((open) => (gate.open = open));
            landed.push(typed);
            held.text = held.text.slice(0, caret) + typed + held.text.slice(caret);
            held.revision++;
            const next = snapshot({ from: caret, to: caret, inserted: typed.length, visits: 1 });
            adopt(s, next as never);
            setTimeout(() => void continueVisual(v), 0);
            return next;
        },
    };
    const v = createVisualInputState({
        session,
        publication: {
            frame: { contentWindow: { litrynPreview } },
            adoptingFrame: false,
            upToDate: () => true,
        },
        source: { composing: false },
        message: (said: string) => void messages.push(said),
        status() {},
    } as never);
    return { v, landed, messages, gate };
}

/** A document with its caret on the page at `caret`, typed in on the page and in Source. */
function editor(text: string, caret: number) {
    const shown = shownDocument(text),
        sent: Body[] = [];
    const s = heldSession(shown, sent, caret, () => input.v.state.continuation.active);
    const input = pageInput(shown, s, caret);
    return {
        ...input,
        s,
        sent,
        pane: shown.pane,
        shown,
        type: (value: string) => pendingInput(input.v, 'text', value),
        /** Typed in Source, as its editor tells the session. */
        write(from: number, to: number, insert: string) {
            const set = ChangeSet.of({ from, to, insert }, shown.pane.text.length);
            shown.apply(set);
            queueSource(s, set);
        },
        async land() {
            await pause();
            input.gate.open?.();
            input.gate.open = undefined;
            await pause(5);
        },
    };
}

test('source typed behind letters that still land is sent after them, where it was typed', async () => {
    const e = editor('one\n\ntwo', 3);
    e.type('a');
    await pause();
    e.type('b');
    e.write(8, 8, '!');
    e.write(9, 9, '?');
    assert.equal(e.pane.text, 'one\n\ntwo!?', 'shown at once');
    assert.deepEqual([e.sent, e.s.state.following.length], [[], 2]);
    await e.land();
    assert.deepEqual([e.landed, e.sent], [['a'], []]);
    await e.land();
    // Every letter landed: now the source goes, its offsets moved by them.
    assert.deepEqual(e.landed, ['a', 'b']);
    assert.equal(e.v.state.continuation.open, false);
    assert.equal(e.s.state.following.length, 0);
    assert.equal(e.sent.length, 1);
    assert.match(JSON.stringify(e.sent[0]), /"from":10,"to":10,"insert":"!"/);
    assert.deepEqual(e.messages, []);
});

test('letters whose paragraph was typed over in Source are refused and kept, the source sent', async () => {
    const e = editor('one\n\ntwo', 3);
    e.type('a');
    await pause();
    e.type('b');
    e.write(0, 1, 'O');
    await e.land();
    assert.deepEqual(e.landed, ['a']);
    assert.equal(e.v.state.continuation.recovery, 'b');
    assert.match(e.messages.join(), /is kept/);
    assert.equal(e.pane.text, 'Onea\n\ntwo');
    assert.equal(e.sent.length, 1, 'what was typed in Source goes');
});

test('what goes on once the source typed behind the page is queued', async () => {
    const e = editor('one\n\ntwo', 3);
    const done: string[] = [];
    e.type('a');
    e.write(8, 8, '!');
    void followed(e.s).then(() => done.push('followed'));
    await pause();
    assert.deepEqual([e.pane.text, e.sent, done], ['one\n\ntwo!', [], []], 'shown at once');
    await e.land();
    assert.deepEqual([e.landed, e.sent.length, done], [['a'], 1, ['followed']]);
    assert.match(JSON.stringify(e.sent[0]), /"from":9,"to":9,"insert":"!"/);
    assert.deepEqual(e.messages, []);
});

test('the place a setting names is selected in Source unless the person has moved its caret since', async () => {
    const e = editor('one\n\ntwo', 3);
    const answer = () => {
        const postSelection = { from: 5, to: 5 };
        adopt(e.s, { ...e.shown.snapshot({ visits: 0 }), postSelection } as never);
    };
    await give(e.s, async () => answer(), true);
    assert.deepEqual(e.shown.selected, [[5, 5]]);
    const moving = async () => {
        e.s.state.sourceMoves++;
        answer();
    };
    await give(e.s, moving, true);
    assert.deepEqual(e.shown.selected, [[5, 5]], 'the caret stays where it was put');
    // A move made before the setting was given is where it was given.
    await give(e.s, async () => answer(), true);
    assert.equal(e.shown.selected.length, 2);
    // Undo and Redo likewise, each by where its own press found the caret.
    note(e.s, true);
    answer();
    assert.equal(e.shown.selected.length, 3);
    e.s.state.sourceMoves++;
    answer();
    assert.equal(e.shown.selected.length, 3, 'the caret stays where it was put');
});

test('what touches a paragraph', () => {
    const text = 'first\n\nsecond one\n\nthird';
    const over = (from: number, to = from, insert = 'x') =>
        touches([ChangeSet.of({ from, to, insert }, text.length)], text, { from: 10, to: 12 });
    assert.deepEqual(
        [7, 10, 17].map((at) => over(at)),
        [true, true, true],
    );
    // The break either side of it, and the last and first letters a deletion there meets.
    assert.deepEqual(
        [5, 19].map((at) => over(at, at + 1, '')),
        [true, true],
    );
    assert.deepEqual(
        [0, 3, 22, 24].map((at) => over(at)),
        [false, false, false, false],
    );
    const twice = [
        ChangeSet.of({ from: 0, insert: 'ab' }, text.length),
        ChangeSet.of({ from: 10, insert: 'c' }, text.length + 2),
    ];
    assert.equal(
        touches(twice, text, { from: 10, to: 12 }),
        true,
        'a later one in its own offsets',
    );
    assert.equal(touches(twice.slice(0, 1), text, { from: 10, to: 12 }), false);
});
