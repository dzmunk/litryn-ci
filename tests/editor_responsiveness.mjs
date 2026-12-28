import assert from 'node:assert/strict';
import { runInNewContext } from 'node:vm';
import { createHash } from 'node:crypto';
import {
    endpoints,
    queueFields,
    validateSamples,
    visualSummary,
    armUsableFrame,
    validateFrameEndpoints,
    nativeReflow,
} from './editor_responsiveness_observation.mjs';
// The poll can run later than the usable frame. Only the frame is the caret endpoint.
const frames = [21, 12, 14].map((usable) => ({
    start: 5,
    usableAt: 55,
    frameEndpoints: { latencyMs: { usable } },
}));
assert.deepEqual(visualSummary(frames).caret, { medianMs: 14, p95Ms: 21 });
// A large expected document crosses the driver boundary before the input
// clock starts. Retain the setup-inclusive measurement for comparison.
const owner = { document: '2', revision: '3', publication: '5', generation: '6' };
for (const reveal of [false, true]) {
    const measurement = {};
    let scheduled = false;
    const ready = runInNewContext(`(${armUsableFrame.toString()})({reveal})`, {
        window: { measurement },
        reveal,
        requestAnimationFrame: () => {
            scheduled = true;
        },
        performance: { now: () => (scheduled ? 12 : 4) },
    });
    assert.equal(ready, 12);
    if (reveal) assert.equal(measurement.usableArmed.after, ready);
    const frameEndpoints = {
        usable: { at: 21, identity: owner },
        observerStart: 4,
        observerSetupMs: 8,
        includingObserverMs: 17,
        latencyMs: reveal ? { reveal: 9 } : { usable: 9 },
    };
    const timed = {
        start: reveal ? 0 : ready,
        revealStart: reveal ? ready : undefined,
        frameEndpoints,
    };
    validateFrameEndpoints(timed, owner);
    assert.throws(() =>
        validateFrameEndpoints(
            { ...timed, frameEndpoints: { ...frameEndpoints, observerSetupMs: 0 } },
            owner,
        ),
    );
}
assert.throws(() => visualSummary([{ frameEndpoints: { latencyMs: {} } }]), /frame latency/);
const expected = {
    document: '2',
    revision: '3',
    sequence: '4',
    source: 'Exact\r\n',
    artifact: { publication: '5', generation: '6' },
};
const observation = {
    document: '2',
    revision: '3',
    model: true,
    expectedSource: expected.source,
    active: true,
    identity: { revision: '3', publication: '5', generation: '6' },
    command: ['2', 'x', '3', 'x', '5', '6'],
    selection: {},
    caret: true,
    queue: Object.fromEntries(
        queueFields.map((k) => [
            k,
            ['pendingCommands', 'pendingBytes', 'visualPending'].includes(k) ? 0 : false,
        ]),
    ),
};
const sample = {
    status: 'passed',
    unit: 'ms',
    clock: 'top-window-performance',
    start: 1,
    acknowledgedAt: 2,
    publicationAt: 3,
    usableAt: 4,
    drainedAt: 5,
    expected,
    observation,
    receipt: { document: '2', revision: '3', sequence: '4' },
    endpoints: endpoints(observation, expected),
    sourceExact: true,
    markerUndo: true,
};
validateSamples([sample]);
assert.throws(() => validateSamples([]));
for (const patch of [
    { status: 'failed' },
    { status: 'unrun' },
    { unit: 'us' },
    { clock: 'worker' },
    { usableAt: undefined },
    { sourceExact: false },
    { markerUndo: false },
    { expected: { ...expected, sequence: undefined } },
    { expected: { ...expected, sequence: '5' } },
    { receipt: { ...expected, revision: '2' } },
])
    assert.throws(() => validateSamples([{ ...sample, ...patch }]));
for (const patch of [
    { document: '1' },
    { revision: '2' },
    { model: false },
    { model: null },
    { expectedSource: 'Exact\n' },
    { active: false },
    { command: null },
    { command: ['2', 'x', '2', 'x', '5', '6'] },
    { identity: { revision: '3', publication: '4', generation: '6' } },
    { caret: false },
])
    assert.throws(() =>
        validateSamples([{ ...sample, observation: { ...observation, ...patch } }]),
    );
for (const k of queueFields)
    assert(
        !endpoints({ ...observation, queue: { ...observation.queue, [k]: undefined } }, expected)
            .drained,
    );
const held = endpoints({ ...observation, active: false }, expected);
assert(held.acknowledged && !held.publication && !held.usable);
const querying = endpoints(
    { ...observation, queue: { ...observation.queue, querying: true } },
    expected,
);
assert(querying.usable && !querying.drained);
console.log(
    'PASS responsiveness sample validity and separate source/publication/authority/drain endpoints',
);

// Independently specified packet: one page, three line boxes, no regions or
// components, two cells and three story scopes (last has no editable cells).
const packet = new Uint8Array(136 + 64 + 3 * 56 + 2 * 96),
    view = new DataView(packet.buffer);
packet.set([76, 78, 73, 16, 76, 69, 0, 0]);
const put = (at, n) => view.setBigUint64(at, BigInt.asUintN(64, BigInt(n)), true);
for (const [at, n] of [
    [8, packet.length],
    [64, 1],
    [72, 3],
    [120, 2],
    [128, 1],
])
    put(at, n);
for (let i = 0; i < 3; i++)
    for (let k = 0; k < 6; k++) put(200 + i * 56 + k * 8, [1, 2, 3, 4, 0, i][k]);
for (let i = 0; i < 2; i++)
    for (let k = 0; k < 12; k++)
        put(368 + i * 96 + k * 8, [i, 0, i * 2, 99, 0, 1, -5, 6, 7, 8, 16, 0][k]);
const scopes = {
    stories: [
        { id: '61', targets: 1, text: '78', paragraphs: [[0, 1]] },
        { id: '62', targets: 1, text: '79', paragraphs: [[0, 1]] },
        { id: '63', targets: 0, text: '7a', paragraphs: [[0, 1]] },
    ],
};
const flow = await nativeReflow(scopes, packet);
assert.deepEqual(
    await nativeReflow(scopes, runInNewContext('new Uint8Array(bytes)', { bytes: packet })),
    flow,
    'iframe realm packet view',
);
// A line's digest covers its cells' story-relative target and eight fields, the sixth (-5) too.
{
    const cell = new DataView(new ArrayBuffer(72));
    [0, 0, 0, 1, -5, 6, 7, 8, 16].forEach((x, k) =>
        cell.setBigUint64(k * 8, BigInt.asUintN(64, BigInt(x)), true),
    );
    assert.equal(
        flow[0].lines[0].hash,
        createHash('sha256').update(new Uint8Array(cell.buffer)).digest('hex'),
    );
    assert.equal(flow[0].text, createHash('sha256').update('78').digest('hex'));
}
assert.equal(flow[1].observedCells, 1);
assert.equal(flow[2].observedCells, 0);
put(368 + 96 + 24, 4321);
assert.deepEqual(
    await nativeReflow(scopes, packet),
    flow,
    'global cluster identity is not geometry',
);
put(200 + 2 * 56 + 40, 100);
assert.deepEqual(
    await nativeReflow(scopes, packet),
    flow,
    'preceding-story global reading-order shift',
);
put(368 + 96, 0);
const sameStory = await nativeReflow(scopes, packet);
put(200 + 40, 200);
assert.notDeepEqual(
    await nativeReflow(scopes, packet),
    sameStory,
    'relative reading order retained',
);
put(200 + 40, 0);
put(368 + 96, 1);
put(368 + 96 + 48, 123);
assert.notDeepEqual(
    (await nativeReflow(scopes, packet))[1],
    flow[1],
    'unrelated story movement remains visible',
);
put(368 + 96, 9);
await assert.rejects(nativeReflow(scopes, packet), /owner/);
await assert.rejects(nativeReflow(scopes, packet.subarray(0, -1)), /inventory/);
packet[3] = 11;
await assert.rejects(nativeReflow(scopes, packet), /version/);
console.log(
    'PASS bounded native editable-cell reflow observation and explicit empty/read-only scope',
);
