import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { CaretMove } from './visual_continuation';
import { continueVisual } from './visual_continue';
import { createVisualInputState, interrupt } from './visual_input_state';
import { awaitPages, pendingInput } from './visual_pending';
import { inTurn } from './visual_turns';

// Caret keys and deletions that reach a page still pending (PUBLISHING "Pending pages"), with what
// is typed after them, over a page that answers whether any is.
Object.assign(globalThis, { window: globalThis, document: {} });

/** What a deletion takes, named by whether it is by word. */
const deletionSelection = (_: string, forward: boolean, _count: number, word = false) => ({
    target: [word ? 'word' : 'deleted'],
    action: forward ? 3 : 2,
    consumed: 1,
});

/** Work the session answers: `end` ends it, letting every wait for it go on. */
function work() {
    const waits: (() => void)[] = [];
    const w = {
        idle: false,
        ended: () => (w.idle ? Promise.resolve() : new Promise<void>((r) => waits.push(r))),
        async end() {
            w.idle = true;
            waits.splice(0).forEach((resolve) => resolve());
            await new Promise((resolve) => setTimeout(resolve, 0));
        },
    };
    return w;
}

/** The page shown: a caret move waits for pending pages, else is logged. */
function pagePreview(
    page: { pending: boolean; revision: number },
    log: string[],
    input: () => ReturnType<typeof createVisualInputState>,
) {
    return {
        publication: 'p',
        isActive: () => true,
        get identity() {
            return { revision: String(page.revision) };
        },
        selectionState: () => ({ nativeSelection: { collapsed: true } }),
        commandSelection: () => ['target'],
        pendingPages: () => (page.pending ? { exact: 1, pages: 2 } : null),
        moveCaret: (_: string, move: CaretMove) => {
            if (page.pending) awaitPages(input(), 'move', move);
            else log.push(move.key);
            return true;
        },
        deletionWaits: () => page.pending,
        deletionSelection,
        focusInput: () => true,
    };
}

function setup(answer?: () => Promise<unknown>) {
    const log: string[] = [],
        messages: string[] = [];
    const w = work();
    let draws = 0;
    const page = { pending: true, revision: 1 };
    const preview = pagePreview(page, log, () => v);
    const v = createVisualInputState({
        session: {
            get current() {
                return { document: 'd', revision: String(page.revision), preview: 'current' };
            },
            get busy() {
                return !w.idle;
            },
            querying: false,
            pending: [],
            following: [],
            follow() {},
            sourceBoundary: 0,
            settled: w.ended,
            waitSlot: async () => {},
            async completePages() {
                await w.ended();
                page.pending = false;
            },
            async command(_: string, sent: { text: string; action: number; target: string[] }) {
                if (answer) return answer();
                log.push(sent.action ? `delete ${sent.target[0]}` : sent.text);
                page.revision++;
                setTimeout(() => void continueVisual(v), 0); // Its page adopted.
                return { status: 0, committed: true, revision: String(page.revision) };
            },
        },
        publication: {
            frame: { contentWindow: { litrynPreview: preview } },
            adoptingFrame: false,
            upToDate: () => w.idle,
        },
        source: { composing: false },
        message: (text: string) => void messages.push(text),
        status: () => void ++draws,
    } as never);
    return { v, log, messages, end: w.end, drawn: () => draws };
}

test('a move that reaches a pending page is made once every page is exact, before what follows', async () => {
    const { v, log, messages, end } = setup();
    awaitPages(v, 'move', { key: 'ArrowDown', shift: false, unit: false });
    pendingInput(v, 'move', { key: 'ArrowRight', shift: false, unit: false });
    pendingInput(v, 'text', 'x');
    await end();
    assert.deepEqual(log, ['ArrowDown', 'ArrowRight', 'x']);
    assert.deepEqual(messages, []);
});

test('a carried move that reaches a pending page waits there in its turn, commands behind it', async () => {
    const { v, log, messages, end } = setup();
    pendingInput(v, 'text', 'a');
    pendingInput(v, 'move', { key: 'a', shift: false, unit: true });
    const made = inTurn(v, async () => void log.push('command'));
    pendingInput(v, 'text', 'y');
    assert.deepEqual(log, []);
    for (let i = 0; i < 6; ++i) await end();
    await made;
    await end();
    assert.deepEqual([log, messages], [['a', 'a', 'command', 'y'], []]);
});

test('a carried deletion that reaches a pending page waits there, what follows behind it', async () => {
    const { v, log, messages, end } = setup();
    pendingInput(v, 'action', 2);
    pendingInput(v, 'text', 'y');
    for (let i = 0; i < 4; ++i) await end();
    assert.deepEqual([log, messages], [['delete deleted', 'y'], []]);
});

test('a deletion by word that reaches a pending page still takes the word there', async () => {
    const { v, log, messages, end } = setup();
    awaitPages(v, 'word', 3);
    pendingInput(v, 'text', 'y');
    for (let i = 0; i < 4; ++i) await end();
    assert.deepEqual([log, messages], [['delete word', 'y'], []]);
});

test('what is typed after a press on a pending page follows the press', async () => {
    const { v, log, messages, end } = setup();
    awaitPages(v, 'move', { key: 'press', shift: false, unit: false });
    pendingInput(v, 'text', 'x');
    awaitPages(v, 'move', { key: 'press', shift: false, unit: false });
    pendingInput(v, 'text', 'y');
    for (let i = 0; i < 4; ++i) await end();
    assert.deepEqual([log, messages], [['press', 'xy'], []]);
});

test('a press while a move waits for its page drops the move and what follows it is kept', async () => {
    const { v, log, messages, end } = setup();
    awaitPages(v, 'move', { key: 'End', shift: false, unit: true });
    pendingInput(v, 'text', 'x');
    interrupt(v, 'pointer');
    await end();
    assert.deepEqual(log, []);
    assert.equal(v.state.continuation.recovery, 'x');
    assert.equal(messages.length, 1);
});

test('text whose command is lost after its typing ended is kept, before what was typed after it', async () => {
    let lose = (_: null) => {};
    const { v, end, drawn } = setup(() => new Promise((resolve) => (lose = resolve)));
    pendingInput(v, 'text', 'Q');
    await end();
    // The person goes on in Source while the Q is in flight; then the engine is lost.
    interrupt(v, 'source-input');
    v.state.continuation.recovery = 'later';
    const before = drawn();
    lose(null);
    await new Promise((resolve) => setTimeout(resolve, 0));
    assert.equal(v.state.continuation.recovery, 'Qlater');
    assert.deepEqual(v.state.continuation.kept, { text: 'Qlater', keys: false });
    assert(drawn() > before, 'Problems is drawn with it');
});
