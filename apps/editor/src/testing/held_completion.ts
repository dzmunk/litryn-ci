// A page whose pending pages are being completed (PUBLISHING "Pending pages"), for the tests of
// what is pressed on it meanwhile: the session's own queue asks for the completion and its reply is
// held open, the keys go through the page's bridge and the commands through the registry.
import assert from 'node:assert/strict';
import type { Registry } from '../commands/registry';
import { createSessionState, releaseWaits } from '../core/session_state';
import { QUIET } from '../core/session_completion';
import { pump, settled } from '../core/session_queue';
import { inSlot, untilFree, untilSlot } from '../core/session_slot';
import { queryRecoveryFiles } from '../core/session_queries';
import { givers, running } from '../core/session_given';
import { createVisualInputService } from '../core/visual_input';
import { caretReading, shownFormats } from './caret_reading';
import { heldPages, still } from './held_pages';
import { pasteAnswer, saidOf, type Sent } from './sent_command';

Object.assign(globalThis, {
    window: globalThis,
    location: { href: 'http://editor.test/' },
    HTMLElement: class {},
});

/** A press on the page: the name of the text it is on, whether that text has gone, and the text
 * its pointer came up on while it waited. */
type Press = { on: string; gone?: boolean; toPlace?: { on: string } | null };

/** `set`: the paragraph what was set last stands on, no text typed there; `run`: the typing run of
 * what was typed last. */
const TEXT = { at: '', under: '', caretless: false, set: '', run: 0 };

/** Each text named has a place of its own. */
const placeOf = (text: string) => [...text].reduce((n, c) => n * 31 + c.charCodeAt(0), 0);

/** A drag on the page `shown` from the press to `to`. */
const dragging = (shown: typeof TEXT & { range: boolean }) => (_: string, to: string) => {
    shown.at = `${shown.at.split(' to ')[0]} to ${to}`;
    shown.range = true;
};

/** The page shown: its revision, its publication, whether pages are pending, whether its
 * selection is a range, the text last pressed (and dragged to), and the text under the pointer. */
function shownPage() {
    const shown = { pending: true, publication: 1, revision: 1, range: false, caret: 0, ...TEXT };
    const snapshot = () => ({
        document: 'd',
        revision: String(shown.revision),
        preview: 'current',
        provisional: !!shown.set,
        artifact: {
            url: `artifact/d/${shown.publication}/index.html`,
            publication: String(shown.publication),
            generation: 'g',
        },
    });
    // The caret a target names is its last two words; its sixth is free for what a test records.
    const target = () => {
        const at = `${shown.caret + placeOf(shown.at)}`;
        return ['d', 'g', `${shown.revision}`, '0', `${shown.publication}`, '', '', '0', at, at];
    };
    const win = {
        litrynPreview: {
            // A caret key carried: Ctrl+A makes the range, another leaves a caret.
            moveCaret: (_: string, move: { key: string; shift: boolean; press?: Press }) => {
                if (move.press?.gone) return false;
                if (move.press) shown.at = move.press.on;
                shown.range = move.key === 'a' || (!!move.press && move.shift);
                return true;
            },
            get publication() {
                return String(shown.publication);
            },
            get identity() {
                return { revision: String(shown.revision), publication: String(shown.publication) };
            },
            isActive: () => true,
            commandSelection: target,
            deletionSelection: (_: string, forward: boolean, count: number, word = false) => ({
                target: target().with(5, word ? `by word at ${shown.revision}` : ''),
                action: forward ? 3 : 2,
                consumed: word ? 1 : count,
            }),
            focusInput: () => true,
            observe: () => ({ input: { hasIntent: false } }),
        },
    } as never as Window;
    return { shown, snapshot, target, win };
}

/** That page, where a press that waited is taken: its selection reaches the text its pointer came up
 * on, and one still down drags on. `caretless`, it shows no caret until a press places one. */
function pressedPage() {
    const page = shownPage(),
        { shown, win } = page;
    const preview = (win as never as { litrynPreview: Record<string, unknown> }).litrynPreview;
    const moveCaret = preview.moveCaret as (token: string, move: { press?: Press }) => boolean;
    const dragTo = dragging(shown);
    Object.assign(preview, {
        moveCaret(token: string, move: { press?: Press }) {
            const moved = moveCaret(token, move);
            if (moved && move.press) shown.caretless = false;
            if (moved && move.press?.toPlace) dragTo('', move.press.toPlace.on);
            return moved;
        },
        selectionState: () => ({
            nativeSelection: shown.caretless ? null : { collapsed: !shown.range },
            places: shown.caretless ? null : page.target().slice(8),
        }),
        placeAt: () => (shown.under ? { on: shown.under } : null),
        dragTo: () => dragTo('', shown.under),
    });
    Object.assign(win, { document: { defaultView: win } });
    return page;
}

type Page = ReturnType<typeof shownPage>;

/** The session over that page, a completion's reply held until `reply` is called. */
function heldSession({ shown, snapshot, win }: Page, message: (text: string) => void) {
    const held = { reply() {}, typing: () => false, reads: 0 };
    const publication = {
        frame: { src: '', contentWindow: win, focus() {} },
        adoptingFrame: false,
        installation: null,
        installedUrl: '',
        installationUrl: '',
        prepareFrame() {},
        retire() {},
        installed: async () => {},
        upToDate: () => !s.state.busy,
        pendingPages: () => (shown.pending ? { exact: 1, pages: 2 } : null),
        pendingNear: () => shown.pending,
        ...still,
    };
    const input = {
        get active() {
            return held.typing();
        },
        holding: false,
        onPage: true,
        interrupt() {},
        async refreshFormats() {},
    };
    const post = async (route: string, body?: { wrappers?: number[] }) => {
        if (route === 'format-state') {
            held.reads++;
            const format = { status: 0, state: 1, on: true, off: true, reason: 0 };
            return { formats: (body?.wrappers ?? []).map(() => format) };
        }
        if (route === 'extract-text')
            return { status: 0, clipboard: 'cut text', clipboardSource: '\\strong{cut text}' };
        if (route === 'recovery-files') return pause(5).then(() => ({ ...snapshot(), status: 0 }));
        return new Promise((resolve) => {
            held.reply = () => {
                shown.pending = false;
                shown.publication++;
                resolve(snapshot());
            };
        });
    };
    const s = createSessionState(
        {
            source: { ready: false, composing: false, position() {} },
            publication,
            input,
            stageTiming: {},
            checkpoint() {},
            status() {},
            message,
            post,
            ask: post,
        } as never,
        () => {},
    );
    s.state.current = snapshot() as never;
    return { s, publication, held, post };
}

/** The session as the visual input and the commands see it. */
const facade = (
    s: ReturnType<typeof createSessionState>,
    command: (kind: string, sent: object) => unknown,
) => ({
    get current() {
        return s.state.current;
    },
    get busy() {
        return s.state.busy;
    },
    get querying() {
        return s.state.querying;
    },
    disconnected: false,
    sourceBarrier: () => untilFree(s),
    wantedRender: false,
    renderSchedule: s.state.renderSchedule,
    pending: s.state.pending,
    get giving() {
        return s.state.given.length > 0;
    },
    ...givers(s),
    get turnOnPage() {
        return running(s)?.page ?? null;
    },
    get typingRuns() {
        return s.state.typingRuns;
    },
    set typingRuns(runs) {
        s.state.typingRuns = runs;
    },
    settled: () => settled(s),
    waitSlot: () => untilSlot(s),
    turn: () => untilFree(s),
    // As the session's own: a read takes the host slot in its turn.
    ask: (run: () => Promise<unknown>) => inSlot(s, run),
    command,
    changePublishing: (change: { kind: string }) => command(change.kind, change),
});

/** A command answered a little later, as the worker does, the page it brings shown at once: what
 * was done, in which formats, and over a range or at a caret, is recorded in `landed`. */
function answering({ shown, snapshot }: Page, s: Session, landed: string[], adopted: () => void) {
    return async (kind: string, sent: Sent = {}) => {
        // As the session's own: Undo and Redo wait for what is in flight.
        if (['undo', 'redo'].includes(kind)) await untilFree(s);
        shown.run = sent.typing ?? shown.run;
        const what = sent.visual === false ? `${kind} in Source` : kind;
        const done = (kind === 'visual' ? saidOf(sent) : what) + (shown.at && ` at ${shown.at}`);
        landed.push(shown.range && kind !== 'undo' ? `over the range: ${done}` : done);
        s.state.busy = true;
        await pause(5);
        const committed = kind !== 'paragraph-leave' || shown.at !== shown.set;
        if (committed) {
            if (kind !== 'format') shown.range = false;
            shown.set = '';
            shown.revision++;
            shown.publication++;
            s.state.current = snapshot() as never;
            setTimeout(adopted, 0);
        }
        s.state.busy = false;
        releaseWaits(s);
        return { ...snapshot(), status: 0, committed, paste: pasteAnswer(sent) };
    };
}

const pause = (ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms));
type Session = ReturnType<typeof createSessionState>;

/** Makes the commands over the session and the page, for a test that presses them. */
type Commands = (services: object, message: (text: string) => void) => Pick<Registry, 'run'>;
const noCommands: Commands = () => ({ run: async () => ({ kind: 'ok' }) });

/** A panel's reading of the page in flight, and behind it the files kept for recovery, which take
 * the session as it ends; resolves once both have ended. */
async function reading(s: Session, revision: number) {
    const panel = inSlot(s, () => pause(5));
    await Promise.all([panel, queryRecoveryFiles(s, 'd', String(revision))]);
    await pause(60);
}

/** Reads of the page `shown`: a panel's, and one that holds the session, once it has its turn,
 * until the function it gives lets go. */
const reads = (s: Session, shown: { revision: number }) => ({
    read: () => reading(s, shown.revision),
    holding() {
        let go = () => {};
        const gone = new Promise<void>((resolve) => (go = resolve));
        void inSlot(s, () => gone);
        return go;
    },
});

/** A setting made where nothing is typed: the paragraph `at` was set last, the caret in it; and
 * something typed in the source pane, a typing run of its own: its number. */
const setting = ({ shown, snapshot }: Page, s: Session) => ({
    typedInSource: () => ++s.state.typingRuns,
    setAt(at: string) {
        Object.assign(shown, { at, set: at });
        s.state.current = snapshot() as never;
    },
});

/** Edits as the page sends them. */
const sending = ({ win, target }: Page) => ({
    /** A key: handed over while the editor says so, else submitted. */
    type(text: string, action = 0) {
        const bridge = window.litrynEditorFrame!;
        if (bridge.continuing(win) || bridge.settling(win))
            bridge.pending(win, action ? 'action' : 'text', action || text);
        else void bridge.submit(win, target(), action, text, true);
    },
    /** A press on the page while what is typed lands, its button `down` still. */
    press(on: string, shift = false, gone = false, down = false) {
        window.litrynEditorFrame!.pending(win, 'move', {
            key: 'press',
            shift,
            unit: false,
            press: { on, gone, pointer: 1, client: [0, 0], down },
        });
    },
    /** A paste, a line break or a deletion by word, submitted. */
    submit(text: string, action = 0, word = false) {
        void window.litrynEditorFrame!.submit(win, target(), action, text, !!action, word);
    },
    /** A paste carrying `source`: handed over while the editor says so, else submitted. */
    paste(text: string, source: string) {
        const bridge = window.litrynEditorFrame!;
        if (bridge.continuing(win) || bridge.settling(win))
            bridge.pending(win, 'paste', { text, source });
        else void bridge.submit(win, target(), 0, text, false, false, undefined, source);
    },
});

/** The rest of the editor, which takes no part. */
const stillEditor = {
    rest: { typed() {} },
    shortcut: () => false,
    takePage() {},
    moved() {},
    status() {},
};

/** The messages the editor shows, its confirmations apart. */
function shownMessages() {
    const messages: string[] = [],
        confirmations: string[] = [];
    const message = (text: string, kind?: string) =>
        void (kind === 'confirmation' ? confirmations : messages).push(text);
    return { messages, confirmations, message };
}

/** The completion answered and the session free: what waited for it goes on. */
function answered(s: Session, held: ReturnType<typeof heldSession>['held']) {
    held.reply();
    s.state.busy = false;
    releaseWaits(s);
}

/** The page with its completion in flight, or with `quiet` nothing in flight. */
export async function completing(commandsOver = noCommands, quiet = false) {
    const landed: string[] = [],
        said = shownMessages();
    const page = pressedPage();
    page.shown.pending = !quiet;
    const { s, publication, held, post } = heldSession(page, said.message);
    const pages = heldPages(() => void input.continueVisual(), publication.frame);
    const session = facade(s, answering(page, s, landed, pages.adopted));
    const { text, asked, queries } = caretReading(s, session, () => input),
        { formats, show } = shownFormats(),
        // The pane in use, and how many times the page was made that.
        pane = { page: true, taken: 0 },
        shared = { session, publication, queries, onPage: () => pane.page, ask: post },
        source = { ready: true, composing: false, selection: () => ({ from: 6, to: 11 }) };
    const input = createVisualInputService({
        ...shared,
        source,
        ...stillEditor,
        takePage: () => void (pane.taken += 1),
        showFormats: show,
        readCaret: queries.paragraph,
        caretText: () => queries.paragraphHeld()?.text,
        history: (redo: boolean) => void commands.run(redo ? 'edit.redo' : 'edit.undo'),
        message: said.message,
    } as never);
    const commands = commandsOver({ ...shared, source, input }, said.message);
    held.typing = () => input.continuation.active;
    if (!quiet) {
        void pump(s);
        await pause(QUIET + 50);
        assert.equal(s.state.busy, true, 'the completion is in flight');
    }
    return {
        landed,
        ...said,
        ...page,
        frame: publication.frame,
        text,
        formats,
        pane,
        /** The format states and the caret's readings asked of the worker so far. */
        reads: () => held.reads + asked.count,
        commands,
        input,
        bridge: window.litrynEditorFrame!,
        ...sending(page),
        ...reads(s, page.shown),
        ...setting(page, s),
        ...pages.controls,
        // Nothing typed waits any longer.
        async rest() {
            for (let i = 0; i < 40 && (i < 4 || input.continuation.open); ++i) await pause(20);
        },
        // The completion answered, then every page that brings.
        async end() {
            answered(s, held);
            await this.rest();
        },
    };
}
