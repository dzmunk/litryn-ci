import { test } from 'node:test';
import assert from 'node:assert/strict';
import { chooseBlock } from './visual_block';
import type { TextObject } from '../state/slices';
import type { Pages } from './session_completion';
import type { CaretMove } from './visual_continuation';
import { carried, continueVisual, visualCommand } from './visual_continue';
import { installFrameBridge } from './visual_frame';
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

/** The page shown: a caret move waits for its page (page 1, or the one it names) while pages are
 * pending, else is logged. */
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
            if (page.pending) awaitPages(input(), 'move', { ...move, ask: move.ask ?? [1, 2] });
            else log.push(move.key);
            return true;
        },
        deletionWaits: () => (page.pending ? 1 : null),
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
    const asked: string[] = [];
    const shown = { document: 'd' };
    const preview = pagePreview(page, log, () => v);
    const v = createVisualInputState({
        onPage: () => true,
        takePage() {},
        session: {
            get current() {
                return {
                    document: shown.document,
                    revision: String(page.revision),
                    preview: 'current',
                };
            },
            get busy() {
                return !w.idle;
            },
            querying: false,
            pending: [],
            giving: false,
            note() {},
            answered() {},
            give: (run: () => unknown, turn: (start: () => unknown) => unknown) => turn(run),
            typingRuns: 2,
            settled: w.ended,
            waitSlot: async () => {},
            async askPage([first, end]: Pages) {
                asked.push(`pages ${first} to ${end - 1}`);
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
    return { v, log, messages, end: w.end, drawn: () => draws, page, asked, shown };
}

test('a move that reaches a pending page is made once its page is exact, before what follows', async () => {
    const { v, log, messages, end, asked } = setup();
    awaitPages(v, 'move', { key: 'ArrowDown', shift: false, unit: false, ask: [1, 2] });
    pendingInput(v, 'move', { key: 'ArrowRight', shift: false, unit: false });
    pendingInput(v, 'text', 'x');
    await end();
    assert.deepEqual(log, ['ArrowDown', 'ArrowRight', 'x']);
    assert.deepEqual([asked, messages], [['pages 1 to 1'], []]);
});

test('a move naming its page asks for it alone, once per document and revision', async () => {
    const { v, log, end, page, asked, shown } = setup();
    awaitPages(v, 'move', { key: 'End', shift: false, unit: true, ask: [1, 2] });
    await end();
    page.pending = true;
    // Still waiting at the same revision once its page came: not made, and no page asked.
    awaitPages(v, 'move', { key: 'End', shift: false, unit: true, ask: [1, 2] });
    await end();
    // Another document opened at the same revision asks for its page alone again.
    shown.document = 'e';
    page.pending = true;
    awaitPages(v, 'move', { key: 'End', shift: false, unit: true, ask: [1, 2] });
    await end();
    assert.deepEqual(
        [asked, log],
        [
            ['pages 1 to 1', 'pages 1 to 1'],
            ['End', 'End'],
        ],
    );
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
    awaitPages(v, 'word', 3, 1);
    pendingInput(v, 'text', 'y');
    for (let i = 0; i < 4; ++i) await end();
    assert.deepEqual([log, messages], [['delete word', 'y'], []]);
});

test('what is typed after a press on a pending page follows the press', async () => {
    const { v, log, messages, end } = setup();
    awaitPages(v, 'move', { key: 'press', shift: false, unit: false, press: {}, ask: [1, 2] });
    pendingInput(v, 'text', 'x');
    pendingInput(v, 'text', 'y');
    for (let i = 0; i < 4; ++i) await end();
    assert.deepEqual([log, messages], [['press', 'xy'], []]);
});

test('Escape while a move waits for its page drops the move and what follows it is kept', async () => {
    const { v, log, messages, end } = setup();
    awaitPages(v, 'move', { key: 'End', shift: false, unit: true, ask: [1, 2] });
    pendingInput(v, 'text', 'x');
    interrupt(v, 'cancelled');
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

/** The page once a key chose a call standing apart there (`reveal`): the selections it was asked to
 * show, and the commands sent. */
async function choosing() {
    const { v, end } = setup();
    await end();
    const deps = v.deps as unknown as Record<string, unknown> & {
        session: Record<string, unknown>;
        source: Record<string, unknown>;
        publication: { frame: { contentWindow: { litrynPreview: Record<string, unknown> } } };
    };
    const sent: Record<string, unknown>[] = [];
    Object.assign(deps.source, { ready: true });
    Object.assign(deps.session, {
        command: async (_: string, body: Record<string, unknown>) => (sent.push(body), null),
    });
    const p = deps.publication.frame.contentWindow.litrynPreview;
    const shown: string[][] = [];
    Object.defineProperty(p, 'identity', { value: { revision: '1', publication: '7' } });
    Object.assign(p, {
        revealSelection: (...asked: string[]) => (shown.push(asked), true),
        selectionState: () => ({ nativeSelection: { collapsed: false } }),
    });
    const reveal = ['1', '1', '1', '1', '7', '1', '1', 's', 'a', 'f'];
    assert(carried(v, { status: 0, committed: false, revision: '1', reveal } as never));
    return { v, deps, sent, shown, reveal };
}

test('a key that selects a call standing apart puts the selection on the page, and the next key takes it', async () => {
    const { v, deps, sent, shown, reveal } = await choosing();
    assert.deepEqual(shown, [['p', 's', 'a', 'f']]);
    assert(v.state.continuation.moved, 'pending keys take the selection');
    // The next Backspace takes what the key chose; the one after it is the selection's own.
    await visualCommand(v, reveal, 2, '', true);
    await visualCommand(v, reveal, 2, '', true);
    assert.deepEqual(
        sent.map((body) => body.taking),
        [true, undefined],
    );
    // A replacement request over other stops cannot inherit the first key's choice.
    assert(carried(v, { status: 0, committed: false, revision: '1', reveal } as never));
    await visualCommand(v, reveal.with(9, 'other'), 0, '', true);
    assert.equal(sent.at(-1)?.taking, undefined);
    // A press between ends it, as does a selection shown under another publication.
    assert(carried(v, { status: 0, committed: false, revision: '1', reveal } as never));
    installFrameBridge(v);
    Object.assign(deps, { rest: { typed: () => {} } });
    Object.assign(deps.publication.frame, { focus: () => {} });
    window.litrynEditorFrame!.pointer(deps.publication.frame.contentWindow as never);
    await visualCommand(v, reveal, 3, '', true);
    assert(
        carried(v, {
            status: 0,
            committed: false,
            revision: '1',
            reveal: reveal.with(4, '8'),
        } as never),
    );
    await visualCommand(v, reveal, 3, '', true);
    assert.equal(shown.length, 3);
    assert.deepEqual(
        sent.map((body) => body.taking),
        [true, undefined, undefined, undefined, undefined],
    );
});

test('the caret after text a selection already showed is no choice: Backspace there is a key of its own', async () => {
    const { v, sent, shown, reveal } = await choosing();
    const caret = reveal.with(9, 'a');
    assert(carried(v, { status: 0, committed: false, revision: '1', reveal: caret } as never));
    assert.deepEqual(shown.at(-1), ['p', 's', 'a', 'a']);
    await visualCommand(v, caret, 2, '', true);
    assert.deepEqual(
        sent.map((body) => body.taking),
        [undefined],
    );
});

const figure: TextObject = {
    story: 'chapter',
    figure: 3,
    source: [20, 41],
    command: 'figure',
    page: 0,
    inLine: false,
    free: false,
    sized: true,
    outlined: false,
    options: [],
    picture: { command: 'image', options: [] },
};

async function blockReading(mode: string) {
    const { v, end } = setup();
    await end();
    const { deps, state } = v;
    const sent: unknown[] = [];
    const artifact = { publication: '9' };
    let key: string | null = null;
    Object.defineProperty(deps.session, 'current', {
        value: { document: 'd', revision: '1', artifact },
    });
    deps.session.command = async (name, body) => {
        sent.push([name, body]);
        return null;
    };
    deps.inText = {
        read: async () => {
            if (mode === 'cancelled') interrupt(v, 'cancelled');
        },
        objects: () => (mode === 'ambiguous' ? [figure, { ...figure, figure: 4 }] : [figure]),
        key: () => key,
        choose: (subject) => {
            key = subject?.key ?? null;
        },
    };
    return {
        v,
        state,
        sent,
        artifact,
        chosen: () => key,
        move: () => {
            key = 'chapter 4';
        },
    };
}

test('the first deletion chooses one object by its exact range and the next takes that publication only', async () => {
    for (const mode of [
        'current',
        'ambiguous',
        'partial',
        'cancelled',
        'republished',
        'reopened',
        'moved',
    ]) {
        const { v, state, sent, artifact, chosen, move } = await blockReading(mode);
        assert(state.continuation.begin('d', '1'));
        assert(
            carried(v, {
                status: 0,
                committed: false,
                revision: '1',
                postSelection: { from: 20, to: mode === 'partial' ? 40 : 41 },
            } as never),
        );
        await chooseBlock(v);
        if (['ambiguous', 'partial', 'cancelled'].includes(mode)) {
            assert.equal(chosen(), null);
            assert.equal(state.block, null);
            assert.equal(state.continuation.open, false);
            continue;
        }
        assert.equal(chosen(), 'chapter 3');
        if (mode === 'republished') artifact.publication = '10';
        if (mode === 'reopened') Object.assign(v.deps.session.current!, { document: 'other' });
        if (mode === 'moved') move();
        await visualCommand(v, [], 2, '', true);
        assert.equal(state.block, null);
        assert.deepEqual(
            sent,
            mode === 'current'
                ? [
                      [
                          'text-object-delete',
                          {
                              story: 'chapter',
                              figure: 3,
                              publication: '9',
                              taking: true,
                          },
                      ],
                  ]
                : [],
        );
        state.continuation.finish();
    }
});
