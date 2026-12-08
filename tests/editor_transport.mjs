import assert from 'node:assert/strict';
import { buildSync } from '../apps/editor/node_modules/esbuild/lib/main.js';
import { sessionPhase } from '../apps/editor/src/session_phase.ts';
const bundle = buildSync({
    entryPoints: ['apps/editor/src/transport.ts'],
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
});
const { createTransport } = await import(
    'data:text/javascript;base64,' + Buffer.from(bundle.outputFiles[0].contents).toString('base64')
);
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
    bom: false,
    status: 0,
    phase: 0,
    renderStatus: 9,
    cursor: 1,
    steps: 1,
    projection: 'X',
    source: 'WA==',
    name: 'test.litryn',
    preview: 'outdated',
    artifact: null,
    protocols: { app: 7 },
    commandCpuUs: 3,
    flow: { outcome: 'ready', failed: null, passes: 1, unplaced: 0 },
};
for (const state of [snapshot, { ...snapshot, document: '2' }, { ...snapshot, highWater: '0' }]) {
    const calls = [],
        timeouts = [],
        stageTiming = {};
    let clock = 0;
    const runtime = {
        identity: { writer: 'writer', page: 'page' },
        now: () => (clock += 5),
        timeout: (ms) => {
            timeouts.push(ms);
            return new AbortController().signal;
        },
        fetch: async (route, options) => {
            calls.push({ route, body: options.body });
            if (calls.length === 1) throw Error('lost response');
            return new Response(JSON.stringify(route === 'state' ? state : snapshot), {
                status: 200,
            });
        },
    };
    const transport = createTransport({ stageTiming }, runtime);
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
        await assert.rejects(request, /lost response/);
        assert.equal(calls.length, 2);
    }
}
let calls = 0;
const render = createTransport(
    { stageTiming: {} },
    {
        identity: { writer: 'w', page: 'p' },
        now: () => 0,
        timeout: () => new AbortController().signal,
        fetch: async () => {
            calls++;
            throw Error('offline');
        },
    },
);
await assert.rejects(render.post('render', {}), /offline/);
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

const { parseSnapshot } = await import('../apps/editor/src/protocol.ts');
const file = { path: 'images/a.png', bytes: 'WA==' };
assert.deepEqual(
    parseSnapshot({ ...snapshot, filesGeneration: 1, recoveryFiles: [file] }).recoveryFiles,
    [file],
);
// One bytes at two paths are two files.
assert.equal(
    parseSnapshot({
        ...snapshot,
        filesGeneration: 2,
        recoveryFiles: [file, { ...file, path: 'images/b.png' }],
    }).recoveryFiles.length,
    2,
);
assert.equal(
    parseSnapshot({ ...snapshot, filesGeneration: 1, recoveryFiles: null }).recoveryFiles,
    null,
);
for (const extra of [
    { filesGeneration: -1 },
    { filesGeneration: 2 ** 53 },
    { filesGeneration: 1.5 },
    { flow: undefined },
    { flow: { outcome: 'optimize', failed: null, passes: 0, unplaced: 0 } },
    { flow: { outcome: 'limit', failed: -1, passes: 0, unplaced: 0 } },
    { flow: { outcome: 'ready', failed: null, passes: 1.5, unplaced: 0 } },
    { recoveryFiles: {} },
    { recoveryFiles: [{ ...file, path: '' }] },
    { recoveryFiles: [file, file] },
    { recoveryFiles: [{ ...file, bytes: 'WA==\n' }] },
])
    assert.throws(() => parseSnapshot({ ...snapshot, ...extra }));
// No aggregate ceiling (ROADMAP D11): a large canonical inventory parses whole.
const large = Buffer.alloc(1048576).toString('base64');
assert.equal(
    parseSnapshot({
        ...snapshot,
        filesGeneration: 1,
        recoveryFiles: [{ ...file, bytes: large }],
    }).recoveryFiles[0].bytes.length,
    large.length,
);
console.log('PASS recovery files by path: duplicates and bytes; no aggregate ceiling');
