import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createSessionState } from './session_state';
import { completePages, pendingInView, pump } from './session_queue';
import { QUIET } from './session_completion';
import { inSlot } from './session_slot';

// The session's completion of pages left pending (PUBLISHING "Pending pages"), over a page whose
// shown publication states its pending pages and a host that answers each completion at once.
Object.assign(globalThis, { window: globalThis, location: { href: 'http://editor.test/' } });

type Pending = { exact: number; pages: number } | null;

function setup(pages: number) {
    const asked: unknown[] = [];
    const shown = { pending: { exact: 1, pages } as Pending, upToDate: true };
    const current = (revision: string) => ({
        document: '1',
        revision,
        preview: 'current',
        artifact: { url: `artifact/1/${asked.length}/index.html`, publication: `${asked.length}` },
    });
    const deps = {
        source: {
            ready: false,
            composing: false,
            position() {},
        },
        publication: {
            frame: { src: '', contentWindow: null },
            preparedFrame: null,
            installedUrl: '',
            installationUrl: '',
            prepareFrame() {},
            retire() {},
            upToDate: () => shown.upToDate,
            pendingPages: () => shown.pending,
        },
        input: {
            active: false,
            holding: false,
            onPage: false,
            interrupt() {},
            async refreshFormats() {},
        },
        stageTiming: {},
        checkpoint() {},
        status() {},
        message(text: string) {
            throw Error(text);
        },
        async post(route: string, body: Record<string, unknown>) {
            assert.equal(route, 'render');
            assert.equal(body.sections, true);
            asked.push(body.ask ?? body.complete ?? 'viewport');
            // Asked for every page, the host leaves none pending.
            if (body.complete === 0) shown.pending = null;
            return current('1');
        },
    };
    const s = createSessionState(deps as never, () => {});
    s.state.current = current('1') as never;
    return { s, asked, shown };
}

const wait = (ms: number) => new Promise((done) => setTimeout(done, ms));

test('a quiet session completes pending pages a doubling batch at a time, the last whole', async () => {
    const { s, asked, shown } = setup(7);
    void pump(s);
    await wait(QUIET / 2);
    assert.deepEqual(asked, [], 'only once the session has been quiet');
    await wait(QUIET);
    assert.deepEqual(asked, [2]);
    shown.pending = { exact: 2, pages: 7 };
    await wait(QUIET + 50);
    assert.deepEqual(asked, [2, 4]);
    shown.pending = { exact: 4, pages: 7 };
    await wait(QUIET + 50);
    assert.deepEqual(asked, [2, 4, 0], 'twice the exact pages reach the last: every page');
    shown.pending = null;
    await wait(QUIET + 50);
    assert.deepEqual(asked, [2, 4, 0], 'nothing pending, nothing asked');
});

test('a visible pending page is requested immediately without advancing the background batch', async () => {
    const { s, asked, shown } = setup(7);
    // A failed check stops the session, whose pump would otherwise keep the test running.
    try {
        void pump(s);
        pendingInView(s, false);
        await wait(QUIET / 2);
        assert.deepEqual(asked, [], 'a view of exact pages waits for quiet');
        pendingInView(s, true);
        await wait(10);
        assert.deepEqual(asked, ['viewport'], 'scrolled to a pending page: asked in the same turn');
        // The answer is adopted, so the page tells again once it shows it.
        shown.pending = { exact: 2, pages: 7 };
        await wait(QUIET / 2);
        assert.deepEqual(asked, ['viewport'], 'answered: the next batch waits for quiet again');
        s.state.busy = true;
        pendingInView(s, true);
        await wait(10);
        assert.deepEqual(asked, ['viewport'], 'a request in flight is not overtaken');
        s.state.busy = false;
        void pump(s);
        await wait(10);
        assert.deepEqual(asked, ['viewport', 'viewport'], 'asked at its end, with no quiet wait');
        await wait(QUIET + 50);
        assert.deepEqual(
            asked,
            ['viewport', 'viewport', 4],
            'idle completion resumes from the actual prefix',
        );
    } finally {
        s.state.current = null;
    }
});

for (const loading of ['installation', 'preparedFrame']) {
    test(`a quiet batch waits once for the ${loading} and reads the pages then shown`, async ({
        mock,
    }) => {
        mock.timers.enable({ apis: ['setTimeout'] });
        const { s, asked, shown } = setup(15);
        let release!: () => void;
        let waits = 0;
        const loadingFrame = new Promise<void>((resolve) => (release = resolve));
        Object.assign(s.deps.publication, {
            [loading]: {},
            installed: () => {
                waits++;
                return loadingFrame;
            },
        });
        shown.upToDate = false;
        shown.pending = null;
        await pump(s);
        mock.timers.tick(QUIET);
        await pump(s);
        mock.timers.tick(QUIET);
        mock.timers.tick(60_000);
        assert.equal(waits, 1);
        assert.equal(s.state.completion.timer, 0);
        assert.deepEqual(asked, []);
        Object.assign(s.deps.publication, { [loading]: null });
        shown.upToDate = true;
        shown.pending = { exact: 4, pages: 15 };
        release();
        await Promise.resolve();
        assert.deepEqual(asked, [8]);
    });
}

test('installation ending cannot shorten a newer quiet period', async ({ mock }) => {
    mock.timers.enable({ apis: ['setTimeout'] });
    const { s, asked, shown } = setup(15);
    let release!: () => void;
    Object.assign(s.deps.publication, {
        installation: {},
        installed: () => new Promise<void>((resolve) => (release = resolve)),
    });
    shown.pending = null;
    shown.upToDate = false;
    await pump(s);
    mock.timers.tick(QUIET);
    await pump(s);
    Object.assign(s.deps.publication, { installation: null });
    shown.upToDate = true;
    shown.pending = { exact: 2, pages: 15 };
    release();
    await Promise.resolve();
    mock.timers.tick(QUIET - 1);
    assert.deepEqual(asked, []);
    mock.timers.tick(1);
    assert.deepEqual(asked, [4]);
});

test('an installation ending after disconnect releases the waiter without sending', async ({
    mock,
}) => {
    mock.timers.enable({ apis: ['setTimeout'] });
    const { s, asked } = setup(15);
    let release!: () => void;
    Object.assign(s.deps.publication, {
        preparedFrame: {},
        installed: () => new Promise<void>((resolve) => (release = resolve)),
    });
    pendingInView(s, true);
    mock.timers.tick(0);
    assert.equal(s.state.completion.waiting, true);
    s.state.disconnected = true;
    Object.assign(s.deps.publication, { preparedFrame: null });
    release();
    await Promise.resolve();
    assert.equal(s.state.completion.waiting, false);
    assert.equal(s.state.completion.timer, 0);
    assert.deepEqual(asked, []);
});

test('a request in flight, a gesture or completion held asks nothing; a release completes', async () => {
    const { s, asked } = setup(3);
    s.state.busy = true;
    void pump(s);
    await wait(QUIET + 50);
    assert.deepEqual(asked, [], 'a request in flight');
    s.state.busy = false;
    let gesture = true;
    s.state.completion.held = () => gesture;
    void pump(s);
    await wait(2 * QUIET + 50);
    assert.deepEqual(asked, [], 'a canvas gesture under way');
    gesture = false;
    window.litrynCompletionHeld = true;
    await wait(2 * QUIET + 50);
    assert.deepEqual(asked, [], 'held');
    delete window.litrynCompletionHeld;
    await wait(QUIET + 50);
    assert.deepEqual(asked, [2], 'asked once the gesture ends, with no other turn of the pump');
    s.state.current = null;
});

test('activity that ends without turning the pump still lets pending pages complete', async () => {
    const { s, asked } = setup(3);
    const input = s.deps.input as { active: boolean };
    input.active = true;
    void pump(s);
    await wait(QUIET + 50);
    assert.deepEqual(asked, [], 'typing on the page waits for its caret');
    input.active = false;
    await wait(QUIET + 50);
    assert.deepEqual(asked, [2], 'asked once it ends, with no other turn of the pump');
    s.state.current = null;
});

test('a completion answered during a gesture begun while it was asked waits for its end', async () => {
    const { s, asked } = setup(3);
    let gesture = false;
    s.state.completion.gesture = () => gesture;
    const post = s.deps.post;
    s.deps.post = async (...a: Parameters<typeof post>) => {
        gesture = true;
        return post(...a);
    };
    void pump(s);
    await wait(QUIET + 100);
    assert.deepEqual(asked, [2]);
    assert.equal(s.state.current!.artifact?.publication, '0', 'the gesture keeps its publication');
    assert.equal(s.state.busy, true, 'input waits behind it');
    gesture = false;
    await wait(100);
    assert.equal(s.state.current!.artifact?.publication, '1', 'installed once the gesture ends');
    assert.equal(s.state.busy, false);
    s.state.current = null;
});

test('what reads every page completes them all first, then goes on', async () => {
    const { s, asked, shown } = setup(5);
    const done = completePages(s);
    await wait(10);
    assert.deepEqual(asked, [0]);
    shown.pending = null;
    await done;
    assert.deepEqual(asked, [0]);
    shown.upToDate = false;
    // Pages not made say so; only a problem that stops the whole document says it does.
    const outdated = { ...s.state.current!, preview: 'outdated' };
    s.state.current = { ...outdated, diagnostic: '' } as never;
    await assert.rejects(completePages(s), /pages could not be made/);
    s.state.current = { ...outdated, diagnostic: 'Problem 2001' } as never;
    await assert.rejects(completePages(s), /a problem stops the whole document/);
    s.state.current = null;
});

test('a reveal asks for the landing view, a waiting key for its page only', async () => {
    const { s, asked } = setup(100);
    Object.assign(s.deps.publication.frame, {
        contentWindow: { litrynRevealWindow: (page: number) => [page - 2, page + 1] },
    });
    await completePages(s, 80);
    await completePages(s, 7, 'step');
    assert.deepEqual(asked, [
        [78, 81],
        [7, 8],
    ]);
    s.state.current = null;
});

test('a page asked for alone is asked once, not every page, and a page none pending asks nothing', async () => {
    const { s, asked, shown } = setup(5);
    await completePages(s, 3);
    assert.deepEqual(asked, [[3, 4]]);
    assert.notEqual(shown.pending, null, 'the other pages stay pending');
    shown.pending = null;
    await completePages(s, 4);
    assert.deepEqual(asked, [[3, 4]]);
    s.state.current = null;
});

test('what reads every page goes on once the completion is shown and its reads end', async () => {
    const { s, asked, shown } = setup(5);
    const publication = s.deps.publication as unknown as Record<string, unknown>;
    // The completion's publication installs until the test shows it; showing it starts a read in
    // the host slot (a format refresh), which the test ends.
    let install = () => {};
    let installation: object | null = null;
    publication.prepareFrame = () => {
        installation = {};
        shown.upToDate = false;
    };
    Object.defineProperty(publication, 'installation', { get: () => installation });
    publication.installed = () =>
        installation ? new Promise<void>((resolve) => (install = resolve)) : Promise.resolve();
    let endRead = () => {};
    const input = s.deps.input as { refreshFormats: () => Promise<void> };
    input.refreshFormats = () =>
        inSlot(s, () => new Promise<void>((resolve) => (endRead = resolve)));
    let done = false;
    const completed = completePages(s).then(() => (done = true));
    await wait(10);
    assert.deepEqual(asked, [0]);
    assert.equal(s.state.querying, true, 'its adoption started a read');
    const drain = async () => {
        for (let i = 0; i < 20; i++) await Promise.resolve();
    };
    endRead();
    await drain();
    assert.equal(done, false, 'the completed publication is still installing');
    installation = null;
    shown.upToDate = true;
    shown.pending = null;
    install();
    await drain();
    assert.equal(done, true, 'it goes on at the end of the installation, not at a later look');
    await completed;
    s.state.current = null;
});
