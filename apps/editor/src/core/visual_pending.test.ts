import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createSessionState } from './session_state';
import { pump, QUIET, settled } from './session_queue';
import { createVisualInputService } from './visual_input';

// Keys typed on the page while the session completes the pages an edit left pending (PUBLISHING
// "Pending pages"), through the page's bridge as the page sends them: the session's own queue asks
// for the completion and its reply is held open meanwhile.
Object.assign(globalThis, { window: globalThis, location: { href: 'http://editor.test/' } });

/** The page shown: its revision, its publication, whether pages are pending and whether its
 * selection is a range. */
function shownPage() {
    const shown = { pending: true, publication: 1, revision: 1, range: false };
    const snapshot = () => ({
        document: 'd',
        revision: String(shown.revision),
        preview: 'current',
        artifact: {
            url: `artifact/d/${shown.publication}/index.html`,
            publication: String(shown.publication),
            generation: 'g',
        },
    });
    const target = () => ['d', 'g', String(shown.revision), '0', String(shown.publication)];
    const win = {
        litrynPreview: {
            get publication() {
                return String(shown.publication);
            },
            get identity() {
                return { revision: String(shown.revision), publication: String(shown.publication) };
            },
            isActive: () => true,
            selectionState: () => ({ nativeSelection: { collapsed: !shown.range } }),
            commandSelection: target,
            deletionSelection: () => ({ target: target(), action: 2, consumed: 1 }),
            focusInput: () => true,
            observe: () => ({ input: { hasIntent: false } }),
        },
    } as never as Window;
    return { shown, snapshot, target, win };
}

type Page = ReturnType<typeof shownPage>;

/** The session over that page, a completion's reply held until `reply` is called. */
function heldSession({ shown, snapshot, win }: Page, message: (text: string) => void) {
    const held = { reply() {}, typing: () => false };
    const publication = {
        frame: { src: '', contentWindow: win },
        adoptingFrame: false,
        installation: null,
        preparedFrame: null,
        installedUrl: '',
        installationUrl: '',
        prepareFrame() {},
        retire() {},
        installed: async () => {},
        upToDate: () => !s.state.busy,
        pendingPages: () => (shown.pending ? { exact: 1, pages: 2 } : null),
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
    const post = () =>
        new Promise((resolve) => {
            held.reply = () => {
                shown.pending = false;
                shown.publication++;
                resolve(snapshot());
            };
        });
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
        } as never,
        () => {},
    );
    s.state.current = snapshot() as never;
    return { s, publication, held };
}

/** The session as the visual input sees it. */
const facade = (s: ReturnType<typeof createSessionState>, command: unknown) => ({
    get current() {
        return s.state.current;
    },
    get busy() {
        return s.state.busy;
    },
    querying: false,
    pending: s.state.pending,
    sourceBoundary: 0,
    settled: () => settled(s),
    waitSlot: async () => {},
    command,
});

async function completing() {
    const landed: string[] = [],
        messages: string[] = [];
    const message = (text: string) => void messages.push(text);
    const page = shownPage();
    const { shown, snapshot, target, win } = page;
    const { s, publication, held } = heldSession(page, message);
    const command = async (_: string, sent: { text: string; action: number }) => {
        const typed = sent.action ? `action ${sent.action}` : sent.text;
        landed.push(shown.range ? `over the range: ${typed}` : typed);
        shown.range = false;
        shown.revision++;
        shown.publication++;
        s.state.current = snapshot() as never;
        return { ...snapshot(), status: 0, committed: true };
    };
    const input = createVisualInputService({
        session: facade(s, command),
        publication,
        source: { composing: false },
        rest: { typed() {} },
        takePage() {},
        moved() {},
        status() {},
        message,
    } as never);
    held.typing = () => input.continuation.active;
    void pump(s);
    await new Promise((resolve) => setTimeout(resolve, QUIET + 50));
    assert.equal(s.state.busy, true, 'the completion is in flight');
    return {
        landed,
        messages,
        shown,
        // An edit as the page sends it: handed over while the editor says so, else submitted.
        type(text: string, action = 0) {
            const bridge = window.litrynEditorFrame!;
            if (bridge.continuing(win) || bridge.settling(win))
                bridge.pending(win, action ? 'action' : 'text', action || text);
            else void bridge.submit(win, target(), action, text, true);
        },
        // The completion answered, then the page each landed edit brings.
        async end() {
            held.reply();
            for (let i = 0; i < 3; ++i) {
                await new Promise((resolve) => setTimeout(resolve, 20));
                await input.continueVisual();
            }
        },
    };
}

test('text typed while pending pages complete lands at the page that brings, in order', async () => {
    const c = await completing();
    c.type('a');
    c.type('b');
    c.type('', 2);
    c.type('c');
    assert.deepEqual([c.landed, c.messages], [[], []]);
    await c.end();
    assert.deepEqual(c.landed, ['ab', 'action 2', 'c']);
    assert.deepEqual(c.messages, []);
});

test('text typed over a range while pending pages complete replaces the range', async () => {
    const c = await completing();
    c.shown.range = true;
    c.type('q');
    await c.end();
    assert.deepEqual([c.landed, c.messages], [['over the range: q'], []]);
});
