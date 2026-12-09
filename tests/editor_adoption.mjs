import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { build } from '../apps/editor/node_modules/esbuild/lib/main.js';
import { currentAdoption, installAdoptionObservation } from './editor_adoption_observation.mjs';
// The publication service's state and its installation, driven step by step.
const bundle = await build({
    stdin: {
        contents: `export { createPublicationState } from './core/publication';
export { prepareInstallation } from './core/publication_install';`,
        resolveDir: 'apps/editor/src',
        loader: 'ts',
    },
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
    // The app's stylesheets are the browser's; a module test bundles none.
    loader: { '.css': 'empty' },
});
const { createPublicationState, prepareInstallation } = await import(
    'data:text/javascript;base64,' + Buffer.from(bundle.outputFiles[0].contents).toString('base64')
);
const deferred = () => {
    let resolve;
    const promise = new Promise((r) => (resolve = r));
    return { promise, resolve };
};
const tick = async () => {
    for (let i = 0; i < 8; i++) await Promise.resolve();
};
const url = 'http://localhost/session/artifact/1/2/index.html';
let mode = 'ok',
    gate,
    staged = 0,
    commits = 0,
    cancels = 0,
    zoom = 0;
const preview = {
    publication: 'token',
    identity: { revision: '2', publication: '3', generation: '2' },
    isActive: () => true,
    adopted: () => true,
    // A reader that reports no plan reuse.
    planReuse: () => [],
};
const win = {
    scrollX: 0,
    scrollY: 0,
    scrollTo() {},
    performance,
    litrynPreview: preview,
    litrynPreviewInstallation: {
        cancel() {},
        async stage() {
            staged++;
            if (gate) await gate.promise;
            if (mode === 'fail') throw Error('deliberate import refusal');
            return {
                stats: {},
                cancel() {
                    cancels++;
                },
                commit() {
                    commits++;
                },
            };
        },
    },
};
globalThis.window = {};
globalThis.location = new URL(url);
globalThis.document = { getElementById: () => ({ contentWindow: win }) };
globalThis.ResizeObserver = class {
    observe() {}
};
const current = () => ({
    document: '1',
    revision: '2',
    artifact: { publication: '3', generation: '2', url, sections: false },
    preview: 'current',
});
// The session's facts the service reads, changed by the steps below.
const facts = {
    current: current(),
    pending: [],
    busy: false,
    disconnected: false,
    sourceComposition: false,
    fitWidth: false,
    applyZoom() {
        zoom++;
    },
    message() {},
    status() {},
    continuation: { active: false, pending: 0 },
    stageTiming: {},
};
const bytes = new TextEncoder().encode('fixture');
globalThis.fetch = async () => {
    const r = new Response(bytes, {
        headers: {
            'X-Litryn-Document': '1',
            'X-Litryn-Revision': '2',
            'X-Litryn-Publication': '3',
            'X-Litryn-Generation': '2',
            'X-Litryn-Artifact-Length': String(bytes.length),
            'X-Litryn-Artifact-Sha256': createHash('sha256').update(bytes).digest('hex'),
        },
    });
    Object.defineProperty(r, 'url', { value: url });
    return r;
};
const publication = createPublicationState({
    preview: document.getElementById('native-frame'),
    session: {
        current: () => facts.current,
        hasPending: () => facts.pending.length > 0,
        busy: () => facts.busy,
        disconnected: () => facts.disconnected,
        composing: () => facts.sourceComposition,
    },
    continuation: facts.continuation,
    newDocumentCaret: { wanted: () => false, placed() {} },
    stageTiming: facts.stageTiming,
    fitWidth: () => facts.fitWidth,
    applyZoom: (...args) => facts.applyZoom(...args),
    message() {},
    status() {},
    refreshFormats() {},
    continueVisual: async () => {},
});
// The serial installation owner: a test may queue an installation behind its own promise.
const owner = {
    prepareInstallation: (url) => prepareInstallation(publication, url),
    get installationTask() {
        return publication.state.installationTask;
    },
    set installationTask(task) {
        publication.state.installationTask = task;
    },
    get installation() {
        return publication.state.installation;
    },
};
owner.prepareInstallation(url);
await owner.installationTask;
assert.equal(window.litrynInstallationObservations, undefined);
assert.equal(commits, 1);
window.litrynInstallationObservations = [];
const queued = deferred();
owner.installationTask = queued.promise;
owner.prepareInstallation(url);
await tick();
let record = window.litrynInstallationObservations[0];
assert.equal(record.entered, undefined);
queued.resolve();
await owner.installationTask;
assert.equal(record.outcome, 'current');
assert(record.entered >= record.start && record.finished >= record.selectionFinished);
assert(record.committed >= record.commitStarted && record.adopted >= record.committed);
// Queued cancellation never enters stage; a subsequent attempt owns its own result.
const hold = deferred();
owner.installationTask = hold.promise;
const before = staged;
owner.prepareInstallation(url);
const cancelled = window.litrynInstallationObservations.at(-1);
owner.prepareInstallation(url);
const newer = window.litrynInstallationObservations.at(-1);
hold.resolve();
await owner.installationTask;
assert.equal(cancelled.outcome, 'cancelled');
assert.equal(cancelled.transferred, undefined);
assert.equal(cancelled.entered, undefined);
assert.equal(newer.outcome, 'current');
assert.equal(staged, before + 1);
// Cancellation after stage entry retains the original exception/cleanup behavior.
gate = deferred();
owner.prepareInstallation(url);
await new Promise((resolve) => setImmediate(resolve));
const stale = window.litrynInstallationObservations.at(-1),
    count = commits;
facts.current = { ...current(), revision: '4' };
gate.resolve();
await owner.installationTask;
assert.equal(stale.outcome, 'stale');
assert.equal(commits, count);
assert(cancels > 0);
facts.current = current();
gate = null;
mode = 'fail';
owner.prepareInstallation(url);
await owner.installationTask;
assert.equal(window.litrynInstallationObservations.at(-1).outcome, 'failed');
assert.equal(owner.installation, null);
assert.equal(commits, count);
assert.equal(facts.stageTiming.publication.phase, 'failed');
mode = 'ok';
owner.prepareInstallation(url);
await owner.installationTask;
assert.equal(window.litrynInstallationObservations.at(-1).outcome, 'current');
assert.equal(commits, count + 1);
for (let i = window.litrynInstallationObservations.length; i < 64; i++)
    window.litrynInstallationObservations.push({});
owner.prepareInstallation(url);
await owner.installationTask;
assert.equal(window.litrynInstallationObservations.length, 64);
assert.equal(commits, count + 2);
console.log(
    'PASS actual installation owner OFF, queue, cancellation, stale adoption, failure, recovery and observation cap',
);

// Collector uses actual synchronous return identities (including promises), thrown
// objects and receiver. No async wrapper is allowed to add a promise boundary.
const same = {},
    thrown = Error('original'),
    promise = Promise.resolve(same);
let fail = false,
    receiver;
const names = [
    'litrynPaintParts',
    'litrynPaintResources',
    'litrynVisualPaint',
    'litrynVisualEqual',
    'litrynGlyphCanvas',
    'litrynGlyphPlan',
    'litrynDecodePacket',
];
const fake = {
    performance: { timeOrigin: 1, now: () => 0, mark: (name) => ({ name, startTime: 0 }) },
    JSON: { parse: () => same },
    DOMParser: class {
        parseFromString() {
            return same;
        }
    },
    litrynPreviewInstallation: {
        stage() {
            receiver = this;
            return promise;
        },
        cancel: () => same,
    },
};
for (const name of names)
    fake[name] = function () {
        receiver = this;
        if (fail) throw thrown;
        return same;
    };
globalThis.document = { querySelector: () => ({ contentWindow: fake }) };
installAdoptionObservation();
const expected = { document: '1', revision: '2', artifact: { publication: '3', generation: '2' } };
const identity = { document: '1', revision: '2', publication: '3', generation: '2' };
assert.equal(fake.litrynPreviewInstallation.stage('payload', 'url', identity), promise);
assert.equal(receiver, fake.litrynPreviewInstallation);
assert.equal(fake.litrynVisualPaint(), same);
assert.equal(receiver, fake);
fail = true;
assert.throws(
    () => fake.litrynVisualPaint(),
    (e) => e === thrown,
);
fail = false;
assert.equal(fake.litrynPreviewInstallation.cancel(), same);
assert.equal(window.adoptionObservation.read().frames[0].outcome, 'cancelled');
window.adoptionObservation.reset();
fake.litrynPreviewInstallation.stage('payload', 'url', identity);
for (const name of names) fake[name]();
fake.JSON.parse();
new fake.DOMParser().parseFromString();
for (const name of [
    'install-start',
    'install-sections',
    'install-keys',
    'install-html',
    'preview-start',
    'preview-snapshot',
    'geometry-wasm',
    'geometry-bytes',
    'geometry-owner',
    'geometry-pages',
    'preview-ready',
    'install-adopted',
])
    fake.performance.mark('litryn-' + name);
const records = window.adoptionObservation.read();
records.installations.push({
    ...identity,
    outcome: 'current',
    ...Object.fromEntries(
        [
            'start',
            'entered',
            'transferred',
            'staged',
            'commitStarted',
            'committed',
            'adopted',
            'selectionFinished',
            'finished',
        ].map((k) => [k, 0]),
    ),
});
currentAdoption(records, expected);
for (const mutate of [
    (r) => (r.installations = []),
    (r) => r.frames.push(r.frames[0]),
    (r) => (r.frames[0].revision = '8'),
    (r) => r.frames[0].marks.pop(),
    (r) => r.frames[0].marks.push(r.frames[0].marks[0]),
    (r) => (r.installations[0].finished = -1),
    (r) => (r.frames[0].unit = 'us'),
    (r) => (r.frames[0].calls.domParse.ms = NaN),
    (r) => (r.frames[0].outcome = 'entered'),
    (r) => (r.overflow = true),
]) {
    const changed = structuredClone(records);
    mutate(changed);
    assert.throws(() => currentAdoption(changed, expected));
}
console.log(
    'PASS observer preserves returns/Promise/receiver/errors; rejects missing, duplicate, wrong, late, incomplete and invalid-unit observations',
);

for (let i = 0; i < 70; i++)
    assert.equal(fake.litrynPreviewInstallation.stage('payload', 'url', identity), promise);
assert.equal(window.adoptionObservation.read().frames.length, 64);
assert.equal(window.adoptionObservation.read().overflow, true);
console.log('PASS capped test collector stops observing without refusing product work');
