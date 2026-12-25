// The lease's reply alone holds what is fixed for the host's life (EDITOR_APP "Replies"): the
// release's policies and the project profile, or why there is none. The session keeps those of the
// lease it holds now, so after a reconnection, or another lease, the diagnostics show that lease's
// and not the first one's.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createSessionService } from './session';
import { diagnosticsText } from '../ui/shell/diagnostics';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';

Object.assign(globalThis, {
    window: { addEventListener() {}, setTimeout },
    location: { href: 'http://editor.test/' },
});

/** The session's whole state, as a lease's reply gives it, from a host of release `release`. */
const leased = (release: string, profile: string | null) => ({
    document: '1',
    revision: '1',
    trusted: true,
    authorized: true,
    preview: 'outdated',
    projection: '',
    source: '',
    highWater: '0',
    cursor: 0,
    steps: 0,
    artifact: null,
    committed: false,
    usage: { cpuUs: [] },
    problems: [],
    flow: { outcome: 'ready', failed: null, passes: 0, unplaced: 0 },
    protocols: { app: 8 },
    build: 'b',
    workerBuild: 'w',
    fonts: [],
    policies: { release },
    projectProfile: profile,
    projectError: profile ? '' : 'No profile in this build',
});

/** The session's parts, a host answering through `post`: none of them takes part. */
const parts = (post: (route: string) => Promise<unknown>) => ({
    source: { ready: false, composing: false, position() {}, create() {}, focus() {} },
    publication: {
        frame: { src: '', contentWindow: {} },
        preparedFrame: null,
        installedUrl: '',
        installationUrl: '',
        base: () => null,
        pendingPages: () => null,
        prepareFrame() {},
        retire() {},
        upToDate: () => true,
    },
    input: {
        active: false,
        holding: false,
        onPage: false,
        interrupt() {},
        watchInput() {},
        refreshFormats() {},
    },
    writer: 'w',
    page: 'p',
    stageTiming: {},
    events: { emit() {} },
    post,
    ask: post,
    checkpoint() {},
    declarations: () => 'readable',
    showSource() {},
    message() {},
    status() {},
});

/** A session whose first lease finds release `first` and whose next finds `second`, and the
 * diagnostics it shows. */
function setup() {
    const leases = [leased('first', 'e30='), leased('second', null)];
    const routes: string[] = [];
    const post = async (route: string) => {
        routes.push(route);
        if (route === 'lease') return leases.shift();
        if (route === 'embedding-licensed') return { status: 0 };
        // The render a document not yet composed asks for: never answered here.
        return new Promise(() => {});
    };
    const session = createSessionService(parts(post) as never);
    const { store } = createStore(initialState());
    const shown = () =>
        JSON.parse(
            diagnosticsText({
                ...session,
                current: session.current,
                host: session.host,
                pendingBytes: 0,
                changing: 0,
                continuation: { pending: 0 },
                installation: null,
                draining: false,
                preparedFrame: null,
                installationUrl: '',
                installedUrl: '',
                store,
            } as never),
        ) as { policies: { release: string } };
    return { session, routes, shown };
}

test('the diagnostics show the policies of the lease held, after a reconnection too', async () => {
    const { session, routes, shown } = setup();
    await session.connect();
    assert.deepEqual(session.host, {
        policies: { release: 'first' },
        projectProfile: 'e30=',
        projectError: '',
    });
    assert.equal(shown().policies.release, 'first');
    // The connection is lost; the page leases again (a reload, or taking the document over from
    // another tab), and the host it finds runs another release.
    await session.connect(true);
    assert.deepEqual(routes.filter((r) => r === 'lease').length, 2);
    assert.deepEqual(session.host, {
        policies: { release: 'second' },
        projectProfile: null,
        projectError: 'No profile in this build',
    });
    assert.equal(shown().policies.release, 'second', 'the lease held now, not the first');
});
