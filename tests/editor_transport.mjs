import assert from 'node:assert/strict';
import { getEventListeners } from 'node:events';
import { engineResponse, forwardEngineRequest } from '../apps/editor/browser/engine_response.mjs';
import { engineFetch } from '../apps/editor/browser/engine_fetch.mjs';
import { buildSync } from '../apps/editor/node_modules/esbuild/lib/main.js';
import { sessionPhase } from '../apps/editor/src/core/session_phase.ts';
const bundle = buildSync({
    entryPoints: ['apps/editor/src/transport.ts'],
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
    // The app's stylesheets are the browser's; a module test bundles none.
    loader: { '.css': 'empty' },
});
const { createTransport } = await import(
    'data:text/javascript;base64,' + Buffer.from(bundle.outputFiles[0].contents).toString('base64')
);
// A deadline can expire before there is a worker to receive the command.
// Check detachment before resolving startup, even when another caller waits.
{
    const location = new URL('https://example.test/'),
        token = 'a'.repeat(36),
        url = '/' + token + '/command',
        sent = [];
    const engine = {
        postMessage({ request }, [port]) {
            sent.push(request.body);
            port.postMessage({ status: 200, body: 'ok' });
            port.close();
        },
    };
    const startup = Promise.withResolvers();
    const send = engineFetch(assert.fail, location, token, engine, startup.promise);
    const command = (body, signal) =>
        send(url, {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body,
            signal,
        });
    const first = new AbortController();
    const second = new AbortController();
    const expired = command('expired', first.signal);
    const active = command('active', second.signal);
    assert.equal(getEventListeners(first.signal, 'abort').length, 1);
    first.abort(new DOMException('deadline', 'TimeoutError'));
    await assert.rejects(expired, (error) => error === first.signal.reason);
    assert.equal(getEventListeners(first.signal, 'abort').length, 0);
    assert.deepEqual(sent, []);
    const late = new AbortController();
    const crossed = command('crossed', late.signal);
    startup.resolve();
    await Promise.resolve();
    late.abort();
    await assert.rejects(crossed, (error) => error === late.signal.reason);
    assert.equal(await (await active).text(), 'ok');
    assert.equal(getEventListeners(second.signal, 'abort').length, 0);
    assert.equal(await (await command('ready')).text(), 'ok');
    await assert.rejects(
        command('cancelled', first.signal),
        (error) => error === first.signal.reason,
    );
    assert.deepEqual(sent, ['active', 'ready']);

    const failed = Promise.withResolvers();
    const broken = engineFetch(assert.fail, location, token, engine, failed.promise);
    const pending = broken(url, { signal: second.signal });
    const cause = Error('damaged engine');
    failed.reject(cause);
    const refused = (error) => error.name === 'EngineRefused' && error.cause === cause;
    await assert.rejects(pending, refused);
    await assert.rejects(broken(url), refused);
    assert.equal(getEventListeners(second.signal, 'abort').length, 0);
}

// The page and service worker share the same response reader. Errors before
// opening reject the request. Later errors break the body, even if the
// worker never sends the missing end message.
{
    const location = new URL('https://example.test/'),
        token = 'b'.repeat(36),
        url = '/' + token + '/command';
    const send = (postMessage, signal) =>
        engineFetch(
            assert.fail,
            location,
            token,
            { postMessage },
            Promise.resolve(),
        )(url, { signal });
    const control = new AbortController();
    const { signal } = control;
    const clean = () => assert.equal(getEventListeners(signal, 'abort').length, 0);
    const failed = new Error('worker unavailable');
    await assert.rejects(
        send(() => {
            throw failed;
        }, signal),
        (error) => error === failed,
    );
    clean();
    for (const started of [true, false]) {
        const ready = started ? Promise.resolve() : Promise.reject(failed);
        const owner = {
            postMessage(request, [port]) {
                void forwardEngineRequest(
                    ready,
                    {
                        postMessage() {
                            throw failed;
                        },
                    },
                    request,
                    port,
                );
            },
        };
        const refused = await engineResponse(owner, {}, undefined, signal);
        assert.equal(refused.status, 503);
        assert.match(await refused.text(), /worker unavailable/);
        clean();
    }
    const reply = (...messages) =>
        send((_, [port]) => {
            for (const message of messages) port.postMessage(message);
            port.close();
        }, signal);
    const opening = () => ({ status: 200, streaming: true, body: Uint8Array.of(7).buffer });
    await assert.rejects(reply({ ...opening(), status: 999 }), RangeError);
    clean();
    await assert.rejects(reply({ chunk: new ArrayBuffer(0) }), /Invalid engine response/);
    clean();
    const malformed = await reply(opening(), { chunk: 'bad' });
    await assert.rejects(malformed.arrayBuffer(), /Invalid engine response/);
    clean();
    const broken = await reply(opening(), { failed: 'worker stopped' });
    await assert.rejects(broken.arrayBuffer(), /worker stopped/);
    clean();
    const good = await reply(opening(), { chunk: Uint8Array.of(8).buffer }, { done: true });
    assert.deepEqual(new Uint8Array(await good.arrayBuffer()), Uint8Array.of(7, 8));
    clean();
    const cancelled = await reply(opening());
    await cancelled.body.cancel();
    clean();
    const stalled = await reply(opening());
    const body = stalled.arrayBuffer();
    control.abort(new DOMException('deadline', 'TimeoutError'));
    await assert.rejects(body, (error) => error === signal.reason);
    clean();
}

// The editor's lost connection (messages/say.ts), as the composition root gives it.
class ConnectionLost extends Error {
    name = 'ConnectionLost';
    constructor(cause) {
        super('The connection to the document was lost.', { cause });
    }
}
const lostConnection = (cause) => new ConnectionLost(cause);
const lost = (cause) => (error) =>
    error instanceof ConnectionLost && cause.test(error.cause?.message);
const snapshot = {
    document: '1',
    revision: '2',
    content: '2',
    highWater: '1',
    ackRevision: '2',
    snapshot: '0',
    savedRevision: '0',
    exportedRevision: '0',
    nameVersion: '1',
    committed: true,
    trusted: false,
    saved: false,
    exported: false,
    untouched: null,
    bom: false,
    status: 0,
    phase: 0,
    renderStatus: 9,
    cursor: 1,
    steps: 1,
    projection: 'X',
    atoms: [],
    source: 'WA==',
    name: 'test.litryn',
    preview: 'outdated',
    artifact: null,
    protocols: { app: 8 },
    commandCpuUs: 3,
    flow: { outcome: 'ready', failed: null, passes: 1, unplaced: 0 },
};
// A query's answer (replies.ts): what it describes and its own fields, by its route.
const described = { document: '1', revision: '2' };
const answers = {
    'format-state': {
        ...described,
        formats: [{ status: 0, state: 1, on: true, off: true, reason: 0 }],
    },
    'publishing-state': { ...described, status: 0, publishing: null },
    'paragraph-settings': { ...described, status: 0, composition: null, reveal: null },
    outline: { ...described, status: 0, outline: null },
};
// A burst includes property queries alongside command and render acknowledgements.
{
    const transport = createTransport(
        { stageTiming: {}, lost: lostConnection },
        {
            identity: { writer: 'writer', page: 'page' },
            now: () => 1,
            fetch: async (route) => new Response(JSON.stringify(answers[route] ?? snapshot)),
        },
    );
    const records = (globalThis.litrynExchangeObservations = []);
    try {
        for (let i = 0; i < 80; i++) {
            for (const route of ['command', 'render'])
                await transport.post(route, { sequence: String(i + 1) });
            for (const route of ['publishing-state', 'paragraph-settings'])
                await transport.ask(route, { sequence: String(i + 1) });
        }
        assert.equal(records.length, 320);
        assert.equal(records.at(-4).sequence, '80');
        // A query's record names only what it describes.
        assert.deepEqual(Object.keys(records.at(-1)).sort(), [
            'document',
            'end',
            'kind',
            'requestRevision',
            'revision',
            'route',
            'sequence',
            'serverTiming',
            'start',
        ]);
        assert.equal(records.overflow, undefined);
        records.length = 1024;
        await transport.post('render', {});
        assert.equal(records.overflow, true);
        assert.equal(records.length, 1024);
    } finally {
        delete globalThis.litrynExchangeObservations;
    }
}
for (const state of [snapshot, { ...snapshot, document: '2' }, { ...snapshot, highWater: '0' }]) {
    const calls = [],
        timeouts = [],
        stageTiming = {};
    let clock = 0;
    const runtime = {
        identity: { writer: 'writer', page: 'page' },
        now: () => (clock += 5),
        schedule: (ms) => {
            timeouts.push(ms);
            return () => {};
        },
        fetch: async (route, options) => {
            calls.push({ route, body: options.body });
            if (calls.length === 1) throw Error('lost response');
            return new Response(JSON.stringify(route === 'state' ? state : snapshot), {
                status: 200,
            });
        },
    };
    const transport = createTransport({ stageTiming, lost: lostConnection }, runtime);
    const request = transport.post('command', {
        document: '1',
        revision: '1',
        sequence: '1',
        kind: 'source',
        changes: [],
    });
    if (state === snapshot) {
        const result = await request;
        assert.equal(result.committed, true);
        assert.equal(result.renderStatus, 9);
        assert.equal(calls.length, 3);
        assert.equal(calls[0].body, calls[2].body);
        assert.equal(JSON.parse(calls[2].body).sequence, '1');
        assert.equal(stageTiming.command.roundTripMs, 5);
        assert.deepEqual(timeouts, [30000, 5000, 30000]);
    } else {
        // No answer at all is a lost connection, its cause the fetch's own failure.
        await assert.rejects(request, lost(/lost response/));
        assert.equal(calls.length, 2);
    }
}
let calls = 0;
const render = createTransport(
    { stageTiming: {}, lost: lostConnection },
    {
        identity: { writer: 'w', page: 'p' },
        now: () => 0,
        fetch: async () => {
            calls++;
            throw Error('offline');
        },
    },
);
await assert.rejects(render.post('render', {}), lost(/offline/));
assert.equal(calls, 1);
const ready = {
    current: snapshot,
    disconnected: false,
    composing: false,
    querying: false,
    busy: false,
    queued: 0,
};
assert.equal(sessionPhase(ready), 'idle', 'render failure does not erase acknowledged source');
assert.equal(sessionPhase({ ...ready, queued: 1 }), 'queued');
assert.equal(sessionPhase({ ...ready, queued: 1, composing: true }), 'composing');
assert.equal(sessionPhase({ ...ready, disconnected: true, busy: true }), 'disconnected');
assert.equal(sessionPhase({ ...ready, busy: true }), 'mutating');
console.log(
    'PASS transport and session phases: identical lost-response replay, stale/high-water refusal, timeout policy and independent source/render state',
);

// A browser test's ring of the page's requests: each noted as it is sent, then answered or failed;
// one in flight has no answer; at most the last 64, and none kept while no test asks.
{
    let clock = 0,
        answer;
    const runtime = {
        identity: { writer: 'w', page: 'p' },
        now: () => (clock += 1),
        fetch: async (route, options) => {
            if (JSON.parse(options.body).kind === 'fails') throw Error('offline');
            if (route === 'state') return new Response(JSON.stringify(snapshot));
            await new Promise((resolve) => (answer = resolve));
            return new Response(JSON.stringify(answers[route] ?? snapshot));
        },
    };
    const transport = createTransport({ stageTiming: {}, lost: lostConnection }, runtime);
    await transport.post('state', {});
    globalThis.litrynRequestRing = [];
    const held = transport.ask('format-state', { revision: '2', kind: 'format' });
    await new Promise((resolve) => setTimeout(resolve));
    const sent = clock;
    assert.deepEqual(globalThis.litrynRequestRing, [
        { route: 'format-state', kind: 'format', revision: '2', sent },
    ]);
    answer();
    await held;
    assert.deepEqual(globalThis.litrynRequestRing[0], {
        route: 'format-state',
        kind: 'format',
        revision: '2',
        sent,
        answered: clock,
        answeredRevision: '2',
    });
    await assert.rejects(transport.post('render', { kind: 'fails' }));
    assert.equal(globalThis.litrynRequestRing[1].failed, true);
    for (let i = 0; i < 70; i++) {
        const request = transport.ask('outline', { revision: String(i) });
        await new Promise((resolve) => setTimeout(resolve));
        answer();
        await request;
    }
    assert.equal(globalThis.litrynRequestRing.length, 64);
    assert.equal(globalThis.litrynRequestRing.at(-1).revision, '69');
    delete globalThis.litrynRequestRing;
    await assert.rejects(transport.post('render', { kind: 'fails' }));
    console.log('PASS request ring: sent, in flight, answered or failed, the last 64, opt-in');
}

const { parseSnapshot } = await import('../apps/editor/src/protocol.ts');
const { parseAnswer } = await import('../apps/editor/src/replies.ts');
const file = { path: 'images/a.png', bytes: 'WA==' };
const recovered = (extra) =>
    parseAnswer('recovery-files', {
        ...described,
        filesGeneration: 1,
        recoveryFiles: [file],
        ...extra,
    });
assert.deepEqual(recovered({}).recoveryFiles, [file]);
// One bytes at two paths are two files.
assert.equal(
    recovered({ filesGeneration: 2, recoveryFiles: [file, { ...file, path: 'images/b.png' }] })
        .recoveryFiles.length,
    2,
);
for (const extra of [
    { filesGeneration: -1 },
    { filesGeneration: 2 ** 53 },
    { filesGeneration: 1.5 },
    { filesGeneration: undefined },
    { revision: undefined },
    { recoveryFiles: null },
    { recoveryFiles: {} },
    { recoveryFiles: [{ ...file, path: '' }] },
    { recoveryFiles: [file, file] },
    { recoveryFiles: [{ ...file, bytes: 'WA==\n' }] },
])
    assert.throws(() => recovered(extra));
for (const extra of [
    { filesGeneration: -1 },
    { filesGeneration: 2 ** 53 },
    { filesGeneration: 1.5 },
    { flow: undefined },
    { flow: { outcome: 'optimize', failed: null, passes: 0, unplaced: 0 } },
    { flow: { outcome: 'limit', failed: -1, passes: 0, unplaced: 0 } },
    { flow: { outcome: 'ready', failed: null, passes: 1.5, unplaced: 0 } },
    { protocols: { app: 7 } },
])
    assert.throws(() => parseSnapshot({ ...snapshot, ...extra }));
// No aggregate ceiling (DEVELOPMENT "No artificial limits"): a large canonical inventory parses whole.
const large = Buffer.alloc(1048576).toString('base64');
assert.equal(
    recovered({ recoveryFiles: [{ ...file, bytes: large }] }).recoveryFiles[0].bytes.length,
    large.length,
);
console.log('PASS recovery files by path: duplicates and bytes; no aggregate ceiling');

// Source deltas (host/source_delta.mjs): a reply replaces the source the request names. Each
// reconstructed reply equals the whole one, over insertions, deletions, malformed UTF-8 and split
// surrogate pairs; an unknown base, another document or the control send it whole. So do its
// problems (host/problem_list.mjs), of which a reply that states what it replaced tells what
// changed.
{
    const { createSourceDeltas, SOURCE_CHANGE, SOURCE_PIECES } = await import(
        '../apps/editor/host/source_delta.mjs'
    );
    const { changedProblems, movedProblems } = await import('../apps/editor/host/problem_list.mjs');
    const { Pieces } = await import('../apps/editor/host/source_pieces.mjs');
    const untold = (problems) => problems.map(({ key: _key, ...problem }) => problem);
    // Any ordered list exercises the transport: here each byte above 0xF0 is one, at its unit
    // of the latin1 projection.
    const atomsOf = (bytes) => [...bytes].flatMap((b, i) => (b > 0xf0 ? [i, i, 1] : []));
    const reply = (document, revision, bytes, problems = [], end = '😀'.slice(revision % 2)) => {
        // The worker's projection is its own; any string exercises the transport.
        const projection = Buffer.from(bytes).toString('latin1') + end;
        return {
            ...snapshot,
            document,
            revision: String(revision),
            source: Buffer.from(bytes).toString('base64'),
            projection,
            atoms: atomsOf(bytes),
            problems,
            [SOURCE_PIECES]: {
                bytes: Pieces.bytes(Buffer.from(bytes)),
                projection: Pieces.text(projection),
                atoms: atomsOf(bytes),
                problems,
            },
        };
    };
    for (const whole of [false, true]) {
        const deltas = createSourceDeltas({ whole });
        let state = null,
            requests = 0,
            deltasSent = 0;
        const runtime = {
            identity: { writer: 'w', page: 'p' },
            now: () => 0,
            fetch: async (route, options) => {
                requests++;
                const body = deltas.reply(state, options.headers?.['X-Litryn-Source']);
                if (body.sourceDelta) deltasSent++;
                return new Response(JSON.stringify(body), { status: 200 });
            },
        };
        const transport = createTransport({ stageTiming: {} }, runtime);
        let bytes = Buffer.from('﻿head\xff\xfe é tail\r\n'.repeat(40), 'latin1');
        let seed = 7;
        const random = (n) => ((seed = (seed * 1103515245 + 12345) % 2 ** 31) >> 8) % n;
        let problems = [],
            page = [],
            end,
            told = 0;
        for (let revision = 1; revision <= 60; revision++) {
            const at = random(bytes.length + 1),
                cut = Math.min(bytes.length - at, random(4)),
                inserted = Buffer.from(Array.from({ length: random(5) }, () => random(256))),
                base = state?.[SOURCE_PIECES];
            bytes = Buffer.concat([bytes.subarray(0, at), inserted, bytes.subarray(at + cut)]);
            const document = revision < 40 ? '1' : '2';
            // What the worker tells: those it held, moved, but for a run of them, others there.
            const replaced = { from: at, to: at + cut, inserted: inserted.length },
                moved = movedProblems(problems, replaced, replaced),
                kept = random(moved.length + 1),
                removed = Math.min(moved.length - kept, random(3)),
                added = Array.from({ length: random(4) }, (_, i) => {
                    const place = moved[kept]?.at ?? bytes.length;
                    return { code: 3000 + i, at: place, length: 0, from: place, to: place };
                }),
                changes = removed || added.length ? [[kept, removed, added.length]] : [];
            problems = changedProblems(moved, { changes, added });
            // Of some replies it is not known what they replaced; the others leave the end.
            const stated = base && revision % 5 !== 0;
            if (!stated) end = '😀'.slice(revision % 2);
            state = reply(document, revision, bytes, problems, end);
            if (stated)
                state[SOURCE_CHANGE] = {
                    base: base.bytes,
                    from: at,
                    to: at + cut,
                    projectionFrom: at,
                    projectionTo: at + cut,
                    projectionLength: base.projection.length,
                    problems: base.problems,
                    told: { changes, added },
                };
            const got = await transport.post('command', {});
            assert.equal(got.source, state.source, 'reconstructed source bytes');
            assert.equal(got.projection, state.projection, 'reconstructed projection');
            assert.deepEqual(got.atoms, state.atoms, 'reconstructed atoms');
            assert.deepEqual(untold(got.problems), problems, 'reconstructed problems');
            const keys = got.problems.map(({ key }) => key);
            assert.equal(new Set(keys).size, keys.length);
            // Each that stays is the page's own still, wherever it is now.
            if (stated && !whole) {
                told++;
                const held = movedProblems(page, replaced, replaced).map(({ key }) => key);
                held.splice(kept, removed, ...keys.slice(kept, kept + added.length));
                assert.deepEqual(keys, held);
            }
            page = got.problems;
        }
        assert.equal(requests, 60);
        assert(problems.length > 5 && (whole || told > 40));
        // The first reply of each document is whole.
        assert.equal(deltasSent, whole ? 0 : 58);
        const unknown = deltas.reply(state, 'another-host/2/60');
        assert.equal(unknown.source, state.source);
        assert.equal(unknown.sourceDelta, undefined);
    }
    // A page can keep typing without ever requesting base64. A render of
    // the same revision shares those exact pieces and later reads join once.
    {
        const { withSource, snapshotRange } = await import('../apps/editor/src/source_delta.ts');
        const deltas = createSourceDeltas();
        const raw = Buffer.alloc(1 << 20, 0x61);
        const first = withSource(deltas.reply(reply('1', 1, raw)), null);
        const at = raw.length / 2;
        const next = Buffer.concat([raw.subarray(0, at), Buffer.of(0xff), raw.subarray(at)]);
        const second = reply('1', 2, next);
        const typed = withSource(deltas.reply(second, first.held.name), first.held);
        const render = withSource(deltas.reply(second, typed.held.name), typed.held);
        assert.equal(typed.held.bytes.count, 3);
        assert.equal(typed.held.bytes, render.held.bytes);
        assert.deepEqual([...snapshotRange(typed.snapshot, at - 1, 3)], [97, 255, 97]);
        snapshotRange(typed.snapshot, at, 1)[0] = 0;
        assert.equal(snapshotRange(render.snapshot, at, 1)[0], 255);
        assert.equal(snapshotRange({ ...snapshot }, 0, 1)[0], 88);
        assert.equal(typed.held.bytes.slice(0, 1).buffer, first.held.bytes.whole().buffer);
        assert.equal(
            typed.held.bytes.slice(at + 1, at + 2).buffer,
            first.held.bytes.whole().buffer,
        );
        const later = withSource(deltas.reply(reply('1', 3, raw), render.held.name), render.held);
        assert.equal(render.held.bytes.count, 3);
        assert.equal(render.snapshot.source, second.source);
        assert.equal(typed.held.bytes.count, 1);
        assert.equal(JSON.parse(JSON.stringify(typed.snapshot)).source, second.source);
        assert.equal(later.snapshot.source, first.snapshot.source);
        const bad = deltas.reply(second, first.held.name);
        bad.sourceDelta.length++;
        assert.throws(() => withSource(bad, first.held), /length mismatch/);
        assert.throws(() => parseSnapshot({ ...snapshot, source: null }), /snapshot text/);
    }
    // The text of each reply shares with the one before all its change leaves alone, and with the
    // Source pane's own once the two are found alike: a key compares what it changed, no more.
    {
        const { withSource, showsText, snapshotText } = await import(
            '../apps/editor/src/source_delta.ts'
        );
        const deltas = createSourceDeltas();
        const lines = Buffer.from('A line of text.\n'.repeat(1 << 16));
        const first = withSource(deltas.reply(reply('1', 1, lines, [], '')), null);
        const typed = (revision, held, at) => {
            const source = Buffer.concat([
                lines.subarray(0, at),
                Buffer.from('x'),
                lines.subarray(at),
            ]);
            return withSource(deltas.reply(reply('1', revision, source, [], ''), held.name), held);
        };
        const own = (text, other) => text.children.filter((part) => !other.children.includes(part));
        const second = typed(2, first.held, 40);
        const was = snapshotText(first.snapshot),
            is = snapshotText(second.snapshot);
        assert(was.children.length > 8);
        assert.equal(own(is, was).length, 1);
        const pane = was.replace(40, 40, is.slice(40, 41));
        assert.equal(own(pane, is).length, 1);
        assert(showsText(second.snapshot, pane));
        assert.equal(snapshotText(second.snapshot), pane);
        assert.equal(own(snapshotText(typed(3, second.held, 40).snapshot), pane).length, 0);
        assert(!showsText(second.snapshot, was));
        assert.equal(second.snapshot.projection, pane.toString());
        assert.equal(Object.keys(second.snapshot).includes('projection'), true);
    }
    // A delta against a base the page does not hold refuses rather than guessing.
    const forged = createTransport(
        { stageTiming: {} },
        {
            identity: { writer: 'w', page: 'p' },
            now: () => 0,
            fetch: async () =>
                new Response(
                    JSON.stringify({
                        ...snapshot,
                        source: undefined,
                        projection: undefined,
                        sourceDelta: { base: 'x', from: 0, to: 0, bytes: '', length: 0 },
                    }),
                ),
        },
    );
    await assert.rejects(forged.post('render', {}), /unknown base/);
    // A reply stating what it replaced of the source the page holds (the worker's replacement,
    // host/protocol.mjs) sends that range without comparing the sources and without encoding its
    // own; a statement against another base is compared as before.
    {
        const { encodedSource } = await import('../apps/editor/host/source_delta.mjs');
        const deltas = createSourceDeltas();
        let encodings = 0;
        const stated = (revision, bytes, change) => ({
            ...snapshot,
            document: '1',
            revision: String(revision),
            get source() {
                encodings++;
                return encodedSource(this[SOURCE_PIECES].bytes);
            },
            projection: bytes.whole().toString('latin1'),
            atoms: [],
            [SOURCE_PIECES]: {
                bytes,
                projection: Pieces.text(bytes.whole().toString('latin1')),
                atoms: [],
                problems: [],
            },
            [SOURCE_CHANGE]: change,
        });
        const text = (value) => Pieces.bytes(Buffer.from(value));
        const first = text('one two three four'),
            second = text('one 2 three four'),
            change = (base, from, to) => ({
                base,
                from,
                to,
                projectionFrom: from,
                projectionTo: to,
                projectionLength: base.length,
            });
        const whole = JSON.parse(JSON.stringify(deltas.reply(stated(1, first), undefined)));
        assert.equal(Buffer.from(whole.source, 'base64').toString(), 'one two three four');
        encodings = 0;
        // A statement wider than the difference is sent as stated: the worker's, not a minimum.
        const wide = deltas.reply(stated(2, second, change(first, 2, 9)), whole.sourceName);
        assert.deepEqual(
            [wide.sourceDelta.from, wide.sourceDelta.to, wide.sourceDelta.projection],
            [2, 9, 'e 2 t'],
        );
        assert.equal(Buffer.from(wide.sourceDelta.bytes, 'base64').toString(), 'e 2 t');
        assert.equal(encodings, 0, 'a delta reply leaves its source unencoded');
        // Stated against a source this page does not hold: the shared ends instead.
        const other = deltas.reply(
            stated(3, text('one 2 three five'), change(text('x'), 0, 1)),
            wide.sourceName,
        );
        assert.deepEqual([other.sourceDelta.from, other.sourceDelta.to], [13, 16]);
    }
    console.log(
        'PASS source deltas: reconstructed replies equal whole ones; stated replacements sent as stated; unknown bases refuse',
    );
}

// A typed command's one exchange (host/exchange.mjs, src/exchange.ts): the reply, then the render,
// read the same however the bytes arrive; a response lost before the reply is replayed identically,
// and one broken or refused after it fails the render alone. The render's update for the base the
// command named follows it, and the page reads it as `update.bin` gives it.
{
    const { answerExchange, PART } = await import('../apps/editor/host/exchange.mjs');
    const { createSourceDeltas } = await import('../apps/editor/host/source_delta.mjs');
    const rendered = {
        ...snapshot,
        preview: 'current',
        artifact: {
            url: 'artifact/1/3/index.html',
            revision: '2',
            publication: '4',
            generation: '3',
            sections: true,
        },
    };
    const prepared = [];
    // The host's bytes for one exchange.
    const answer = async ({ carry = true, renderFails = false } = {}) => {
        const pieces = [];
        const artifact = { sections: {}, publication: '4', generation: '3' };
        const post = async (route) => {
            if (route === 'render' && renderFails) throw Error('render refused');
            return route === 'command' ? snapshot : rendered;
        };
        await answerExchange({
            session: { serve: (run) => run(post), artifact },
            updates: {
                serve: (made, base) => {
                    prepared.push([made === artifact, base]);
                    return {
                        headers: { 'Content-Type': 'application/vnd.litryn.sections-v1' },
                        parts: [Buffer.from('sec'), Buffer.from('tions')],
                        length: 8,
                    };
                },
            },
            sourceDeltas: createSourceDeltas(),
            worker: { timing: [] },
            body: { writer: 'w', page: 'p' },
            asked: { sections: true, base: '2' },
            carry,
            write: (written) => pieces.push(...written),
        });
        return Buffer.concat(pieces);
    };
    const exchanging = (
        bytes,
        { chunk = bytes.length, lose = 0, cut = bytes.length, stall = null, prefix = bytes } = {},
    ) => {
        const calls = [];
        const deadlines = [];
        let stalledBody,
            cancelled = false;
        const transport = createTransport(
            { stageTiming: {}, lost: lostConnection },
            {
                identity: { writer: 'w', page: 'p' },
                now: () => 0,
                schedule: (ms, expire) => {
                    assert(
                        deadlines.every((d) => !d.active),
                        'only one live deadline',
                    );
                    const timer = { ms, expire, active: true };
                    deadlines.push(timer);
                    return () => {
                        timer.active = false;
                    };
                },
                fetch: async (route, options) => {
                    calls.push({ route, body: options?.body });
                    if (route === 'state') return new Response(JSON.stringify(snapshot));
                    if (calls.length <= lose) throw Error('lost response');
                    if (stall !== null && calls.length === 1) {
                        const { signal } = options;
                        const body = new ReadableStream({
                            start(controller) {
                                if (stall)
                                    controller.enqueue(new Uint8Array(prefix.subarray(0, stall)));
                                signal.addEventListener(
                                    'abort',
                                    () => controller.error(signal.reason),
                                    { once: true },
                                );
                            },
                            cancel() {
                                cancelled = true;
                            },
                        });
                        stalledBody = body;
                        return new Response(body, {
                            headers: { 'Content-Type': 'application/vnd.litryn.exchange-v1' },
                        });
                    }
                    // Read a chunk at a time, so a break comes after what was read.
                    let at = 0;
                    const body = new ReadableStream({
                        pull(controller) {
                            if (at < cut) {
                                controller.enqueue(
                                    new Uint8Array(bytes.subarray(at, Math.min(cut, at + chunk))),
                                );
                                at += chunk;
                            } else if (cut < bytes.length) controller.error(Error('stream broken'));
                            else controller.close();
                        },
                    });
                    return new Response(body, {
                        headers: { 'Content-Type': 'application/vnd.litryn.exchange-v1' },
                    });
                },
            },
        );
        return {
            calls,
            cancelled: () => cancelled,
            async expire(part) {
                await new Promise(setImmediate);
                assert.equal(deadlines.length, part);
                const timer = deadlines.at(-1);
                assert(timer.active);
                assert.equal(timer.ms, 30000);
                timer.expire();
            },
            released(count) {
                if (stalledBody) assert(!stalledBody.locked, 'exchange reader released');
                assert.equal(deadlines.filter((d) => d.ms === 30000).length, count);
                assert(
                    deadlines.every((d) => !d.active),
                    'all deadlines cleared',
                );
            },
            exchange: transport.exchange({ document: '1', sequence: '1', kind: 'visual' }),
        };
    };
    const whole = await answer();
    assert.deepEqual(prepared, [[true, '2']], 'the update prepared for the named base');
    for (const chunk of [whole.length, 1, 3, 7]) {
        const pending = exchanging(whole, { chunk });
        const { reply, rendered, update } = await pending.exchange;
        assert.equal(reply.revision, snapshot.revision);
        assert.equal((await rendered).artifact.publication, '4');
        const carried = await update;
        assert.equal(carried.headers.get('Content-Type'), 'application/vnd.litryn.sections-v1');
        assert.equal(new TextDecoder().decode(carried.bytes), 'sections');
        pending.released(3);
    }
    // Lost before the reply: the state route, then the identical request again.
    {
        const { calls, exchange, released } = exchanging(whole, { lose: 1 });
        const { rendered, update } = await exchange;
        await rendered;
        assert(await update);
        released(4);
        assert.deepEqual(
            calls.map((c) => c.route),
            ['command', 'state', 'command'],
        );
        assert.equal(calls[0].body, calls[2].body);
    }
    // Broken after the reply: the reply stands, the render fails and nothing is sent again.
    const replyEnd = 5 + whole.readUInt32BE(1);
    const renderEnd = replyEnd + 5 + whole.readUInt32BE(replyEnd + 1);
    {
        const { calls, exchange, released } = exchanging(whole, { cut: replyEnd + 3 });
        const { reply, rendered, update } = await exchange;
        assert.equal(reply.revision, snapshot.revision);
        await assert.rejects(rendered, /stream broken/);
        assert.equal(await update, null);
        released(2);
        assert.equal(calls.length, 1);
    }
    // Broken after the render: the render stands; its update is null, and asked for instead.
    {
        const { rendered, update } = await exchanging(whole, { cut: renderEnd + 7 }).exchange;
        assert.equal((await rendered).artifact.publication, '4');
        assert.equal(await update, null);
    }
    // A real abort while a part is outstanding. Only a missing receipt
    // calls for state and exact replay. A missing update leaves the render.
    for (const [part, stall] of [
        [1, 0],
        [2, replyEnd],
        [3, renderEnd],
    ]) {
        const { calls, exchange, expire, released } = exchanging(whole, { stall });
        await expire(part);
        const { reply, rendered, update } = await exchange;
        assert.equal(reply.revision, snapshot.revision);
        if (part === 1) {
            assert.deepEqual(
                calls.map((c) => c.route),
                ['command', 'state', 'command'],
            );
            assert.equal(calls[0].body, calls[2].body);
            assert.equal((await rendered).artifact.publication, '4');
            assert(await update);
            released(4);
        } else {
            if (part === 2) await assert.rejects(rendered, { name: 'TimeoutError' });
            else assert.equal((await rendered).artifact.publication, '4');
            assert.equal(await update, null);
            assert.equal(calls.length, 1);
            released(part);
        }
    }
    // Reject a bad first part and close its stream before recovery.
    {
        const prefix = Buffer.from(whole);
        prefix[0] = PART.render;
        const pending = exchanging(whole, { prefix, stall: replyEnd });
        const { rendered, update } = await pending.exchange;
        assert(await rendered);
        assert(await update);
        assert(pending.cancelled());
        assert.deepEqual(
            pending.calls.map((c) => c.route),
            ['command', 'state', 'command'],
        );
        assert.equal(pending.calls[0].body, pending.calls[2].body);
        pending.released(4);
    }
    // A complete but malformed render must not start reading the update.
    // The host can keep the port open forever after sending these bytes.
    for (const bad of ['json', 'kind']) {
        const bytes = Buffer.from(whole);
        if (bad === 'json') bytes[renderEnd - 1] = 0xff;
        else bytes[replyEnd] = PART.update;
        const pending = exchanging(bytes, { stall: renderEnd });
        const { reply, rendered, update } = await pending.exchange;
        assert.equal(reply.revision, snapshot.revision);
        await assert.rejects(rendered);
        assert.equal(await update, null);
        assert.equal(pending.calls.length, 1);
        assert(pending.cancelled());
        pending.released(2);
    }
    // A refused render prepares nothing; an exchange may hold the reply alone.
    prepared.length = 0;
    await assert.rejects(
        (await exchanging(await answer({ renderFails: true })).exchange).rendered,
        /render refused/,
    );
    const alone = await answer({ carry: false });
    assert.equal(prepared.length, 0);
    assert.equal(alone[0], PART.reply);
    assert.equal(alone.length, 5 + alone.readUInt32BE(1));
    const onlyReply = await exchanging(alone).exchange;
    assert.equal(await onlyReply.rendered, null);
    assert.equal(await onlyReply.update, null);
    console.log(
        'PASS command exchanges: reply, render and update read however they arrive; replay before the reply only; a broken or refused render fails alone; an update that does not arrive is asked for',
    );
}
{
    // A host's refusal of a request for a document or revision it no longer holds (409) is the
    // stale error the composition root names, which the person reads as a change meanwhile; any
    // other refusal keeps the host's words.
    class Stale extends Error {}
    const refusing = (status, text) =>
        createTransport(
            {
                stageTiming: {},
                lost: (cause) => new ConnectionLost(cause),
                stale: () => new Stale(),
            },
            {
                identity: { writer: 'writer', page: 'page' },
                now: () => 0,
                fetch: async () => new Response(text, { status }),
            },
        );
    const asks = (transport, route, body) =>
        route === 'format-state' ? transport.ask(route, body) : transport.post(route, body);
    for (const route of ['command', 'render', 'format-state']) {
        await assert.rejects(asks(refusing(409, 'Document changed'), route, {}), Stale);
        await assert.rejects(asks(refusing(400, 'Invalid command'), route, {}), (error) => {
            assert(!(error instanceof Stale));
            assert.equal(error.message, 'Invalid command');
            return true;
        });
    }
    console.log('PASS a stale request is refused as overtaken; any other refusal keeps its words');

    // A query (`ask`) is sent on the line a command is, in the order asked: one asked after a
    // command is served after it, as the host serves them (host/session.mjs `serve`). It names no
    // source, which its answer never carries, and is refused and lost exactly as a posted request
    // is: a lost writer lease and a stopped worker in the host's words, a host gone or a deadline
    // passed as a lost connection, a stale one as overtaken. It is never replayed: it changes
    // nothing.
    {
        const sent = [];
        let last = Promise.resolve(),
            release;
        const command = new Promise((resolve) => (release = resolve));
        const transport = createTransport(
            { stageTiming: {}, lost: lostConnection, stale: () => new Stale() },
            {
                identity: { writer: 'writer', page: 'page' },
                now: () => 0,
                fetch: (route, options) => {
                    sent.push([route, options.headers['X-Litryn-Source'] ?? null]);
                    const held = route === 'command' ? command : Promise.resolve();
                    // A whole source, named: the line holds it for the requests after.
                    const reply = answers[route] ?? { ...snapshot, sourceName: 'held' };
                    const served = last
                        .then(() => held)
                        .then(() => new Response(JSON.stringify(reply)));
                    last = served;
                    return served;
                },
            },
        );
        // The line holds a source once a reply carried one: a command names it, a query never.
        await transport.post('render', {});
        const order = [];
        const posted = transport.post('command', {}).then(() => order.push('command'));
        const asked = transport.ask('format-state', {}).then((answer) => {
            order.push('format-state');
            return answer;
        });
        assert.deepEqual(sent.slice(1), [
            ['command', 'held'],
            ['format-state', null],
        ]);
        await new Promise((resolve) => setTimeout(resolve, 5));
        assert.deepEqual(order, [], 'the query waits its turn behind the command');
        release();
        assert.deepEqual(await asked, answers['format-state']);
        await posted;
        assert.deepEqual(order, ['command', 'format-state']);
    }
    const failing = (fetch, schedule) =>
        createTransport(
            { stageTiming: {}, lost: lostConnection, stale: () => new Stale() },
            { identity: { writer: 'writer', page: 'page' }, now: () => 0, fetch, schedule },
        );
    const both = async (make, check) => {
        for (const send of [
            (transport) => transport.post('render', {}),
            (transport) => transport.ask('format-state', {}),
        ])
            await assert.rejects(send(make()), check);
    };
    const words = (text) => (error) =>
        !(error instanceof Stale) && !(error instanceof ConnectionLost) && error.message === text;
    // The writer lease lost to another tab, and a worker that stopped, in the host's words.
    await both(
        () =>
            failing(async () => new Response('Writer lease revoked or required', { status: 403 })),
        words('Writer lease revoked or required'),
    );
    await both(
        () => failing(async () => new Response('The worker stopped', { status: 500 })),
        words('The worker stopped'),
    );
    // A host gone: no answer at all. A query is sent once, never read again from the state.
    let tries = 0;
    await both(
        () =>
            failing(async (route) => {
                tries++;
                assert.notEqual(route, 'state');
                throw Error('connection refused');
            }),
        lost(/connection refused/),
    );
    assert.equal(tries, 2, 'each was sent once');
    // A deadline passed: 30 s, as a posted request's.
    const deadlines = [];
    await both(
        () =>
            failing(
                (route, options) =>
                    new Promise((resolve, reject) =>
                        options.signal.addEventListener('abort', () =>
                            reject(options.signal.reason),
                        ),
                    ),
                (ms, expire) => {
                    deadlines.push(ms);
                    setTimeout(expire);
                    return () => {};
                },
            ),
        (error) => error instanceof ConnectionLost && error.cause?.name === 'TimeoutError',
    );
    assert.deepEqual(deadlines, [30000, 30000]);
    // An answer that names no revision, or not its own fields, is refused before any reader.
    for (const answer of [
        { ...answers['format-state'], revision: undefined },
        { ...answers['format-state'], formats: undefined },
        { ...answers['format-state'], formats: [] },
        {
            ...answers['format-state'],
            formats: [{ ...answers['format-state'].formats[0], status: -1 }],
        },
        snapshot,
    ])
        await assert.rejects(
            failing(async () => new Response(JSON.stringify(answer))).ask('format-state', {}),
            /Invalid answer/,
        );
    // A paragraph's story part: a status with a composition or null, or none.
    const paragraph = (story) =>
        failing(
            async () => new Response(JSON.stringify({ ...answers['paragraph-settings'], story })),
        ).ask('paragraph-settings', {});
    for (const story of [null, { status: -1, composition: null }, { status: 0, composition: 1 }])
        await assert.rejects(paragraph(story), /Invalid answer/);
    assert.deepEqual((await paragraph({ status: 9, composition: null })).story, {
        status: 9,
        composition: null,
    });
    console.log(
        'PASS a query is sent in its turn behind a command, names no source, fails as a posted request does and is never replayed',
    );
}
