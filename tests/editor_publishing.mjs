// Deferred transitions run the actual session owner, not a second state machine.
import assert from 'node:assert/strict';
import { buildSync } from '../apps/editor/node_modules/esbuild/lib/main.js';
const load = async (file) => {
    const built = buildSync({
        entryPoints: [`apps/editor/src/${file}.ts`],
        bundle: true,
        platform: 'node',
        format: 'esm',
        write: false,
        // The app's stylesheets are the browser's; a module test bundles none.
        loader: { '.css': 'empty' },
    });
    return import(
        'data:text/javascript;base64,' +
            Buffer.from(built.outputFiles[0].contents).toString('base64')
    );
};
globalThis.window = { addEventListener() {}, setTimeout };
globalThis.location = { href: 'http://localhost/editor/' };
// No part shows here, so the parts loaded on first show (Layers, the Outline's tree) never load.
globalThis.ResizeObserver = class {
    observe() {}
    disconnect() {}
};
const deferred = () => {
    let resolve, reject;
    const promise = new Promise((r, j) => {
        resolve = r;
        reject = j;
    });
    return { promise, resolve, reject };
};
const { createSessionService } = await load('core/session');
let preedit = false,
    retired = 0;
const prepared = [],
    calls = [],
    replies = [];
// What the tests change between steps: source composition, typing waiting for its caret, the
// shown publication's currency and the format refresh.
const fake = { composing: false, active: false, upToDate: () => true, refreshFormats() {} };
const session = createSessionService({
    source: {
        ready: false,
        get composing() {
            return fake.composing;
        },
        position() {},
    },
    publication: {
        frame: {
            src: '',
            contentWindow: {
                litrynPreview: { observe: () => ({ input: { hasIntent: preedit } }) },
                litrynPreviewInstallation: { sections: 1 },
            },
        },
        preparedFrame: null,
        installedUrl: '',
        installationUrl: '',
        base: () => null,
        pendingPages: () => null,
        prepareFrame: (url) => prepared.push(url),
        retire() {
            retired++;
        },
        upToDate: () => fake.upToDate(),
    },
    input: {
        get active() {
            return fake.active;
        },
        holding: false,
        onPage: false,
        interrupt() {},
        watchInput() {},
        refreshFormats: () => fake.refreshFormats(),
    },
    writer: 'w',
    page: 'p',
    stageTiming: {},
    events: { emit() {} },
    post: async (route, body) => {
        calls.push({ route, body });
        return replies.shift().promise;
    },
    checkpoint() {},
    // How new declarations are written.
    declarations: () => 'readable',
    showSource() {},
    message() {},
    status() {},
});
const state = (document = '1', revision = '1') => ({
    document,
    revision,
    trusted: true,
    authorized: true,
    preview: 'outdated',
    projection: 'Source',
    source: 'U291cmNl',
    highWater: '0',
    artifact: null,
    committed: false,
    usage: {},
    problems: [],
    flow: { outcome: 'ready', failed: null, passes: 0, unplaced: 0 },
});
session.current = state();
let gate = deferred();
replies.push(gate);
let pending = session.queryPublishing();
assert(session.querying);
assert(!session.busy);
assert.deepEqual(calls.at(-1), {
    route: 'publishing-state',
    body: { document: '1', revision: '1' },
});
session.current = state('1', '2');
gate.resolve({ ...state(), publishing: { outcome: 0 } });
await assert.rejects(pending, /changed meanwhile/);
assert(!session.querying);
// A query cannot install its result across a document replacement either.
gate = deferred();
replies.push(gate);
pending = session.queryPublishing();
session.current = state('2');
gate.resolve(state('1', '2'));
await assert.rejects(pending, /changed meanwhile/);
assert(!session.querying);
session.current = state();
gate = deferred();
replies.push(gate);
pending = session.queryPublishing();
gate.reject(Error('query failed'));
await assert.rejects(pending, /query failed/);
assert(!session.querying);
// Typography reads use this same barrier: a queued render/mutation cannot
// overlap the host query, and a source change invalidates the observation.
gate = deferred();
replies.push(gate);
pending = session.queryTypography({ style: 'Body' }, '1', '1');
assert(session.querying);
assert.equal(calls.at(-1).route, 'style-settings');
const blocked = session.queryTypography({ style: 'Other' }, '1', '1');
await assert.rejects(blocked, /still updating/);
session.current = state('1', '2');
gate.resolve({ ...state(), composition: { justify: true } });
await assert.rejects(pending, /changed meanwhile/);
assert(!session.querying);
session.current = state();
// Back-to-back read queries cannot turn a waiting action into a busy refusal,
// or silently move that captured action into a replacement document.
session.querying = true;
const heldAction = session.command('trust');
assert.equal(session.queryWaiters.length, 1);
session.queryWaiters.shift()();
await Promise.resolve();
assert.equal(session.queryWaiters.length, 1);
session.current = state('replacement');
session.querying = false;
session.queryWaiters.shift()();
assert.equal(await heldAction, null);
session.current = state();
// Locating the page's selection in source waits out a source edit or render in flight: the host
// takes one request at a time and refuses a second (409) meanwhile.
session.busy = true;
const asks = calls.length;
pending = session.querySourceAt(['1'], false, '1', '1');
await Promise.resolve();
assert.equal(calls.length, asks, 'no reveal while the host is busy');
assert.equal(session.barrierWaiters.length, 1);
session.busy = false;
gate = deferred();
replies.push(gate);
session.barrierWaiters.shift()();
await Promise.resolve();
assert.equal(calls.at(-1).route, 'reveal');
assert(session.querying, 'the reveal holds the slot');
gate.resolve({ ...state(), postSelection: { from: 0, to: 0 } });
await pending;
assert(!session.querying);
// Captured selection waits for the source owner, then refuses a changed revision.
session.busy = true;
pending = session.selectStory('a', '1', '1');
assert.equal(session.barrierWaiters.length, 1);
session.current = state('1', '2');
session.busy = false;
session.barrierWaiters.shift()();
await assert.rejects(pending, /changed meanwhile/);
assert.equal(calls.filter((c) => c.route === 'render').length, 0);
session.current = state();
for (const kind of ['source', 'native', 'continuation']) {
    fake.composing = kind === 'source';
    preedit = kind === 'native';
    fake.active = kind === 'continuation';
    await assert.rejects(session.selectStory('a', '1', '1'), /composing|still updating/);
}
fake.composing = false;
preedit = false;
fake.active = false;
// Untrusted, a story is selected and composed like any other: its Lua calls stand as Needs
// trust blocks (LANGUAGE §9), so selection never waits for trust.
session.current = state();
gate = deferred();
replies.push(gate);
pending = session.selectStory('a', '1', '1');
// Selection waits for the source barrier before it takes the session.
for (let i = 0; i < 16 && !session.busy; i++) await Promise.resolve();
assert(session.busy);
assert(retired > 0);
assert.equal(prepared.length, 0);
assert.deepEqual(calls.at(-1), {
    route: 'render',
    body: { document: '1', revision: '1', story: 'a', sections: true },
});
gate.resolve({
    ...state(),
    selectedStory: 'a',
    preview: 'current',
    artifact: { url: 'artifact/1/2/index.html', revision: '1', generation: '2', publication: '2' },
});
await pending;
assert(!session.busy);
assert.deepEqual(prepared, ['http://localhost/editor/artifact/1/2/index.html']);
// Error cleanup preserves source and permits an explicit subsequent attempt.
gate = deferred();
replies.push(gate);
pending = session.selectStory('b', '1', '1');
await Promise.resolve();
gate.reject(Error('render disconnected'));
await assert.rejects(pending, /render disconnected/);
assert(!session.busy);
assert.equal(session.current.selectedStory, 'a');
gate = deferred();
replies.push(gate);
pending = session.selectStory('b', '1', '1');
await Promise.resolve();
session.current = state('2');
gate.resolve({ ...state(), preview: 'current' });
await assert.rejects(pending, /different source/);
assert.equal(session.current.document, '2');
assert.equal(prepared.length, 1);
assert(!session.busy);
session.current = state();
session.busy = true;
pending = session.changePublishing({ kind: 'page-tree', action: 'delete', ids: ['f'] }, '1', '1');
session.current = state('1', '2');
session.busy = false;
session.barrierWaiters.shift()();
await assert.rejects(pending, /changed meanwhile/);
for (const kind of ['source', 'native', 'continuation']) {
    fake.composing = kind === 'source';
    preedit = kind === 'native';
    fake.active = kind === 'continuation';
    await assert.rejects(
        session.changePublishing({ kind: 'page-tree', action: 'delete', ids: ['f'] }, '1', '2'),
        /composing|still updating/,
    );
}
fake.composing = false;
preedit = false;
fake.active = false;
// Source preedit that starts while a declaration awaits the real barrier refuses.
session.current = state();
session.busy = true;
const beforeDeclarationCalls = calls.length;
pending = session.changePublishing(
    {
        kind: 'style-paragraph',
        style: 'body',
        field: 'leading',
        inherit: false,
        value: { numerator: '1', denominator: '4' },
    },
    '1',
    '1',
);
fake.composing = true;
session.busy = false;
session.barrierWaiters.shift()();
await assert.rejects(pending, /composing|still updating/);
assert.equal(calls.length, beforeDeclarationCalls);
fake.composing = false;
// Proof queries capture the already adopted complete publication, never compose.
const proofState = (document = '1', revision = '1', publication = '7') => ({
    ...state(document, revision),
    compositionView: 'Publication',
    preview: 'current',
    name: 'Proof.litryn',
    artifact: { publication, revision, generation: '8' },
});
const proofReply = () => ({
    ...proofState(),
    status: 0,
    proofPublication: '7',
    preflight: { pages: 1, blocked: 0, flags: [0] },
});
for (const changed of ['revision', 'document', 'publication', 'draft', 'continuation', 'reader']) {
    session.current = proofState();
    gate = deferred();
    replies.push(gate);
    pending = session.queryProof({ kind: 'preflight' }, '1', '1', '7');
    assert(session.querying);
    assert.deepEqual(calls.at(-1), {
        route: 'preflight',
        body: { document: '1', revision: '1', publication: '7' },
    });
    if (changed === 'revision') session.current = proofState('1', '2');
    if (changed === 'document') session.current = proofState('2');
    if (changed === 'publication') session.current = proofState('1', '1', '9');
    if (changed === 'draft') {
        session.pending = [{}];
        session.disconnected = true;
    }
    if (changed === 'continuation') fake.active = true;
    if (changed === 'reader') fake.upToDate = () => false;
    gate.resolve(proofReply());
    await assert.rejects(pending, /changed meanwhile/);
    assert(!session.querying);
    session.pending = [];
    session.disconnected = false;
    fake.active = false;
    fake.upToDate = () => true;
}
session.current = proofState();
for (const changed of ['untrusted', 'selected', 'preedit', 'native', 'continuation', 'reader']) {
    session.current = proofState();
    session.current.trusted = session.current.authorized = changed !== 'untrusted';
    session.current.selectedStory = changed === 'selected' ? 'a' : null;
    fake.composing = changed === 'preedit';
    preedit = changed === 'native';
    fake.active = changed === 'continuation';
    fake.upToDate = () => changed !== 'reader';
    const count = calls.length;
    await assert.rejects(session.queryProof({ kind: 'pdf' }, '1', '1', '7'), /still updating/);
    assert.equal(calls.length, count);
}
fake.composing = false;
preedit = false;
fake.active = false;
fake.upToDate = () => true;
session.current = proofState();
gate = deferred();
replies.push(gate);
pending = session.queryProof({ kind: 'pdf' }, '1', '1', '7');
gate.resolve({ ...proofReply(), status: 3, proofPublication: '0', preflight: null, proof: null });
await assert.rejects(
    pending,
    /Nothing was exported/,
    'native refusal has no proof publication; do not mislabel as a changed source',
);
assert(!session.querying);
gate = deferred();
replies.push(gate);
pending = session.queryProof({ kind: 'pdf' }, '1', '1', '7');
gate.reject(Error('proof transfer failed'));
await assert.rejects(pending, /proof transfer failed/);
assert(!session.querying);
gate = deferred();
replies.push(gate);
const proofOptions = { kind: 'svg', page: 0 };
pending = session.queryProof(proofOptions, '1', '1', '7');
proofOptions.page = 4;
assert.deepEqual(calls.at(-1), {
    route: 'proof-export',
    body: { document: '1', revision: '1', publication: '7', format: 'svg', proofPage: 0 },
});
gate.resolve({
    ...proofReply(),
    preflight: null,
    proof: Buffer.from('<svg xmlns="http://www.w3.org/2000/svg"/>').toString('base64'),
});
assert((await pending).proof);
assert(!session.querying);
// Export anyway asks the same export to write a document with problems.
gate = deferred();
replies.push(gate);
pending = session.queryProof({ kind: 'pdf', problems: true }, '1', '1', '7');
assert.deepEqual(calls.at(-1), {
    route: 'proof-export',
    body: { document: '1', revision: '1', publication: '7', format: 'pdf', problems: true },
});
gate.resolve({
    ...proofReply(),
    preflight: null,
    proof: Buffer.from('%PDF-1.7\n').toString('base64'),
});
assert((await pending).proof);
assert(!session.querying);
await assert.rejects(session.queryProof({ kind: 'pdf', problems: 1 }, '1', '1', '7'));
assert(!session.querying);
assert.equal(session.current.highWater, '0');
assert.equal(session.current.artifact.publication, '7');
session.current = state();
// Any finished query gives a selection that changed meanwhile its skipped format refresh.
{
    const formats = fake.refreshFormats;
    let refreshes = 0;
    fake.refreshFormats = () => {
        refreshes++;
    };
    for (const run of [() => session.queryPublishing(), () => session.queryOutline('1', '1')]) {
        const before = refreshes,
            held = deferred();
        replies.push(held);
        const query = run();
        assert(session.querying);
        held.resolve({ ...state(), publishing: { outcome: 0 } });
        await query;
        assert(!session.querying);
        assert.equal(refreshes, before + 1);
    }
    fake.refreshFormats = formats;
}
console.log(
    'PASS publishing session owner: deferred query/source/document identity, stale selection, trust/preedit/continuation refusal, retirement before dispatch, fresh adoption and failure cleanup',
);

// Real panel owner with a small DOM adapter and controlled operation promises.
class Element extends EventTarget {
    constructor() {
        super();
        this.textContent = '';
        this.hidden = false;
        this.disabled = false;
        this.value = '';
        this.children = [];
        this.dataset = {};
        this.style = {};
        this.attributes = new Map();
    }
    replaceChildren(...children) {
        for (const child of this.children) if (child instanceof Element) child.parent = null;
        this.children = [];
        this.value = '';
        this.append(...children);
    }
    // A select's options are its children.
    get options() {
        return this.children;
    }
    append(...children) {
        for (const child of children) {
            child.parent?.children && child.remove?.();
            this.children.push(child);
            if (child instanceof Element) child.parent = this;
            if (!this.value) this.value = child.value;
        }
    }
    // The Pages list keeps its rows and moves one out of its place.
    get firstElementChild() {
        return this.children[0] ?? null;
    }
    get nextElementSibling() {
        const siblings = this.parent?.children ?? [];
        return siblings[siblings.indexOf(this) + 1] ?? null;
    }
    insertBefore(child, before) {
        if (!before) return this.append(child);
        child.parent?.children && child.remove();
        this.children.splice(this.children.indexOf(before), 0, child);
        child.parent = this;
    }
    remove() {
        if (this.parent) this.parent.children = this.parent.children.filter((c) => c !== this);
        this.parent = null;
    }
    removeAttribute(name) {
        this.attributes.delete(name);
    }
    // The Outline's tree stands before its note.
    before() {}
    setAttribute(name, value) {
        this.attributes.set(name, String(value));
    }
    getAttribute(name) {
        return this.attributes.get(name) ?? null;
    }
    focus() {}
    querySelectorAll() {
        return [];
    }
    showModal() {
        this.open = true;
    }
    close() {
        this.open = false;
    }
}
const elements = new Map();
const element = (id) => {
    if (!elements.has(id)) elements.set(id, new Element());
    return elements.get(id);
};
globalThis.document = {
    // The outline panel's editor import reads this at module load.
    documentElement: { style: {} },
    getElementById: element,
    createElement: () => new Element(),
    createTextNode: (text) => ({ textContent: text }),
    addEventListener() {},
};
// The panel, and the Refusal it shows as written (one bundle: one Refusal class).
const { createPublishing, Refusal } = await (async () => {
    const built = buildSync({
        stdin: {
            contents:
                "export { createPublishing } from './publishing'; export { Refusal } from './messages/say';",
            resolveDir: 'apps/editor/src',
            loader: 'ts',
        },
        bundle: true,
        platform: 'node',
        format: 'esm',
        write: false,
        loader: { '.css': 'empty' },
    });
    return import(
        'data:text/javascript;base64,' +
            Buffer.from(built.outputFiles[0].contents).toString('base64')
    );
})();
let queryGate,
    selectGate,
    queryCalls = 0;
const selections = [],
    composers = [],
    typographyReads = [];
let outlineReads = 0;
const panelPorts = {
    events: { on: () => () => {}, emit: () => false },
    // The root's store and registry, as far as the panels read them.
    store: {
        get: () => ({
            workspace: { baselineGrid: false },
            selection: { subject: { kind: 'nothing' } },
            model: { composition: null },
        }),
        watch: () => () => {},
    },
    commands: { run: async () => ({ kind: 'ok' }) },
    // The selection's subject: no object is selected in this panel's checks.
    showObject: () => {},
    showCaret: () => {},
    showPage: () => {},
    upToDate: () => false,
    current: state(),
    busy: false,
    querying: false,
    pending: [],
    disconnected: false,
    sourceComposition: false,
    continuation: { active: false },
    frame: { contentWindow: {} },
    // The outline panel reads through this port; only its refusal is under test here.
    queryOutline: async () => {
        outlineReads++;
        return { status: 1 };
    },
    changePublishing: async (...args) => {
        composers.push(args);
        return selectGate.promise;
    },
    // A story's composer is read from its own composition scope (story-settings).
    queryTypography: async (request, document, revision) => {
        typographyReads.push([request, document, revision]);
        return {
            status: 0,
            composition: { composer: request.story === 'b' ? 'line' : 'paragraph' },
        };
    },
    readComposition: async () => null,
    readPublishing: () => {
        queryCalls++;
        return queryGate.promise;
    },
    selectStory: async (...args) => {
        selections.push(args);
        return selectGate.promise;
    },
    holdCompletion: () => {},
    // Output completes pages left pending first (PUBLISHING "Pending pages"): none are here.
    completePages: async () => {},
    settled: async () => {},
};
const panel = createPublishing(panelPorts);
const panelElement = element('publishing-panel');
const graph = {
    values: [],
    bindings: [],
    fonts: [],
    version: 1,
    outcome: 0,
    flows: [],
    styles: [
        {
            id: 'body',
            base: null,
            paragraph: {
                specified: 0,
                lengths: Array(3).fill({ numerator: '0', denominator: '1' }),
                breakBefore: 'none',
                keepWithNext: 0,
                orphans: 0,
                widows: 0,
            },
        },
        {
            id: 'caption',
            base: 0,
            paragraph: {
                specified: 1,
                lengths: [
                    { numerator: '13', denominator: '36' },
                    ...Array(2).fill({ numerator: '0', denominator: '1' }),
                ],
                breakBefore: 'none',
                keepWithNext: 0,
                orphans: 0,
                widows: 0,
            },
        },
    ],
    parents: [],
    furniture: [],
    instances: [],
    graphics: [],
    images: [],
    owners: [],
    nodes: [],
    layers: [],
    inputs: [],
    useArguments: [],
    shapes: [],
    values: [],
    bindings: [],
    fonts: [],
    pages: [
        {
            id: 'p',
            flow: null,
            occurrence: 0,
            written: null,
            inherits: false,
            side: null,
            width: { numerator: '8', denominator: '1' },
            height: { numerator: '10', denominator: '1' },
        },
    ],
    stories: [
        {
            id: 'a',
            style: null,
            firstFrame: 0,
            flow: null,
            main: false,
        },
        { id: 'b', style: 1, firstFrame: 1, flow: null, main: false },
    ],
    frames: [
        {
            id: 'f',
            generated: false,
            flow: null,
            occurrence: 0,
            story: 0,
            page: 0,
            next: null,
            columns: 1,
            paint: 0,
            node: null,
            lengths: [1, 1, 3, 2, 0, 0].map((n) => ({
                numerator: String(n),
                denominator: '1',
                negative: false,
            })),
        },
        {
            id: 'g',
            generated: false,
            flow: null,
            occurrence: 0,
            story: 1,
            page: 0,
            next: null,
            columns: 1,
            paint: 1,
            node: null,
            lengths: [1, 4, 3, 2, 0, 0].map((n) => ({
                numerator: String(n),
                denominator: '1',
                negative: false,
            })),
        },
    ],
};
const drain = async () => {
    for (let i = 0; i < 10; i++) await Promise.resolve();
};
const refresh = async () => {
    queryGate = deferred();
    panelElement.hidden = false;
    panel.refreshPublishing();
    await drain();
    queryGate.resolve({ status: 0, publishing: graph });
    await drain();
};
await refresh();
assert.equal(element('publishing-story').children.length, 2);
assert.equal(element('publishing-select').disabled, false);
// The chosen story's composer comes from its composition scope, read once per revision.
assert(typographyReads.some(([request]) => request.story === element('publishing-story').value));
selectGate = deferred();
element('publishing-story').value = 'b';
element('publishing-story-form').dispatchEvent(new Event('submit', { cancelable: true }));
assert.deepEqual(selections, [['b', '1', '1']]);
element('publishing-story').value = 'a';
selectGate.reject(new Refusal('source changed during barrier'));
await drain();
assert.match(element('publishing-action-error').textContent, /source changed/);
// Refresh owns only query state and does not acknowledge an action refusal.
element('publishing-refresh').dispatchEvent(new Event('click'));
await refresh();
assert.match(element('publishing-action-error').textContent, /source changed/);
selectGate = deferred();
element('publishing-story-form').dispatchEvent(new Event('submit', { cancelable: true }));
selectGate.resolve();
await drain();
assert.equal(element('publishing-action-error').textContent, '');
// Complete-page selection uses the same captured action owner and source barrier.
selectGate = deferred();
element('publishing-canvas').dispatchEvent(new Event('click'));
assert.deepEqual(selections.at(-1), [null, '1', '1']);
selectGate.resolve();
await drain();
assert.equal(element('publishing-action-error').textContent, '');
// Composer submission captures the chosen policy rather than rereading a later control value.
selectGate = deferred();
element('publishing-composer').value = 'line';
element('publishing-composer-form').dispatchEvent(new Event('submit', { cancelable: true }));
assert.deepEqual(composers, [
    [
        { kind: 'story-composition', story: 'a', field: 'composer', inherit: false, value: 1 },
        '1',
        '1',
    ],
]);
element('publishing-composer').value = 'paragraph';
selectGate.reject(new Refusal('composer source changed'));
await drain();
assert.match(element('publishing-action-error').textContent, /composer source changed/);
element('publishing-refresh').dispatchEvent(new Event('click'));
await refresh();
assert.match(element('publishing-action-error').textContent, /composer source changed/);
// A refused change leaves the revision: the control shows the story's composer again, read anew.
{
    const reads = typographyReads.length;
    selectGate = deferred();
    element('publishing-composer').value = 'line';
    element('publishing-composer-form').dispatchEvent(new Event('submit', { cancelable: true }));
    selectGate.reject(Error('composer refused'));
    await drain();
    assert.equal(typographyReads.length, reads + 1);
    assert.equal(element('publishing-composer').value, 'paragraph');
    assert.equal(element('publishing-composer').disabled, false);
}
// A read that throws is tried once more; the control stays off until one answers.
{
    const answer = panelPorts.queryTypography;
    let throws = 1;
    panelPorts.queryTypography = async (...args) => {
        if (throws-- > 0) {
            typographyReads.push(args);
            throw Error('Wait for current source before inspecting typography.');
        }
        return answer(...args);
    };
    const reads = typographyReads.length;
    element('publishing-story').value = 'b';
    element('publishing-story').dispatchEvent(new Event('change'));
    assert.equal(element('publishing-composer').disabled, true);
    await drain();
    assert.equal(typographyReads.length, reads + 2);
    assert.equal(element('publishing-composer').value, 'line');
    assert.equal(element('publishing-composer').disabled, false);
    // Always throwing, a story's read stops after its second try and leaves the control off.
    panelPorts.queryTypography = async (...args) => {
        typographyReads.push(args);
        throw Error('Source changed while reading typography.');
    };
    element('publishing-story').value = 'a';
    element('publishing-story').dispatchEvent(new Event('change'));
    await drain();
    assert.equal(typographyReads.length, reads + 4);
    assert.equal(element('publishing-composer').disabled, true);
    panelPorts.queryTypography = answer;
}
// A refused outline read holds the query turn, so it waits for the next revision.
panelPorts.upToDate = () => true;
panelPorts.frame.contentWindow.litrynPreview = {
    selectionState: () => ({ nativeSelection: null }),
    publication: '4',
    observe: () => ({ input: {} }),
    commandSelection: () => null,
};
element('publishing-refresh').dispatchEvent(new Event('click'));
await refresh();
assert.equal(outlineReads, 1);
element('publishing-refresh').dispatchEvent(new Event('click'));
await refresh();
assert.equal(outlineReads, 1, 'a refused outline read is not repeated at each status change');
// A status change during another query asks nothing of the host's one slot.
panelPorts.current = state('1', '1b');
panelPorts.querying = true;
element('publishing-refresh').dispatchEvent(new Event('click'));
await drain();
assert.equal(outlineReads, 1, 'an outline read waits for the query slot');
panelPorts.querying = false;
panelPorts.current = state();
await refresh();
panelPorts.upToDate = () => false;
delete panelPorts.frame.contentWindow.litrynPreview;
// Real frame form captures exact values before the source barrier. Invalid local
// spellings refuse before dispatch rather than making transport uncertain.
selectGate = deferred();
element('publishing-x').value = '1.5';
element('publishing-width').value = '7/2';
element('publishing-frame-form').dispatchEvent(new Event('submit', { cancelable: true }));
assert.deepEqual(composers.at(-1), [
    {
        kind: 'frame-geometry',
        frame: 'f',
        values: {
            x: { numerator: '3', denominator: '2' },
            y: { numerator: '1', denominator: '1' },
            width: { numerator: '7', denominator: '2' },
            height: { numerator: '2', denominator: '1' },
            inset: { numerator: '0', denominator: '1' },
            gutter: { numerator: '0', denominator: '1' },
        },
        unit: 'in',
    },
    '1',
    '1',
]);
element('publishing-x').value = '9';
selectGate.reject(new Refusal('frame source superseded'));
await drain();
assert.match(element('publishing-action-error').textContent, /frame source superseded/);
for (const bad of ['-1', '1/0', '1em', '18446744073709551616', '1.0000000000001']) {
    const before = composers.length;
    element('publishing-x').value = bad;
    element('publishing-frame-form').dispatchEvent(new Event('submit', { cancelable: true }));
    await drain();
    assert.equal(composers.length, before);
    assert(element('publishing-action-error').textContent);
}
// An old-document completion cannot write feedback into a newly opened document.
selectGate = deferred();
element('publishing-story-form').dispatchEvent(new Event('submit', { cancelable: true }));
queryGate = deferred();
panelPorts.current = state('2');
panelElement.hidden = true;
panel.refreshPublishing();
selectGate.reject(Error('old failure'));
await drain();
assert.equal(element('publishing-action-error').textContent, '');
panelElement.hidden = false;
panel.refreshPublishing();
await drain();
const obsoleteQuery = queryGate,
    previousQueries = queryCalls;
panelPorts.current = state('3');
panel.refreshPublishing();
await drain();
queryGate = deferred();
obsoleteQuery.resolve({ status: 0, publishing: graph });
await drain();
assert.equal(element('publishing-story').children.length, 0);
assert.equal(
    queryCalls,
    previousQueries + 1,
    'obsolete query completion must release the pending current-document refresh',
);
queryGate.resolve({ status: 0, publishing: graph });
await drain();
assert.equal(element('publishing-story').children.length, 2);
assert.equal(element('publishing-select').disabled, false);
console.log(
    'PASS publishing panel: captured story intention, query/action feedback ownership, source/document-bound refresh and old completion refusal',
);

const { createCanvasOverlay } = await load('ui/canvas/overlay');
const { frameDisplacement, objectChange } = await load('edits/object_change');
const exact = (numerator, denominator = '1') => ({
    numerator: String(numerator),
    denominator: String(denominator),
});
const canvasFrame = {
    id: 'f',
    page: 0,
    story: 0,
    next: null,
    paint: 0,
    lengths: [exact(1, 3), exact(1), exact(2), exact(3), exact(0), exact(0)],
};
assert.deepEqual(frameDisplacement(canvasFrame, 1, -8, false), {
    x: exact(67, 192),
    y: exact(7, 8),
});
assert.deepEqual(frameDisplacement(canvasFrame, 8, 0, true), {
    width: exact(17, 8),
    height: exact(3),
});
for (const delta of [NaN, Infinity, 0.5, 64000001])
    assert.throws(() => frameDisplacement(canvasFrame, delta, 0, false));
// A frame moves past its page's top or left edge as any object does: that coordinate is negative.
assert.deepEqual(frameDisplacement(canvasFrame, -22, 0, false), {
    x: { ...exact(1, 96), negative: true },
    y: exact(1),
});
assert.throws(() => frameDisplacement(canvasFrame, -128, 0, true), /width and height/);
assert.deepEqual(
    canvasFrame.lengths[0],
    exact(1, 3),
    'pointer intent never mutates the native graph',
);
// Small DOM/event adapter executes the real gesture owner. Real trusted input,
// SVG transforms and focus remain independently exercised in the browser suite.
// A document's capture listeners, which hear its elements' events before they do, as the DOM's.
function capturing(doc) {
    const add = doc.addEventListener;
    doc.capturing = [];
    doc.addEventListener = (type, fn, options) => {
        if (options?.capture) doc.capturing.push({ type, fn, signal: options.signal });
        add?.call(doc, type, fn, options);
    };
    return doc;
}
// The document of an element made with no other.
const pageDocument = capturing({});
class SvgElement {
    constructor(name) {
        this.ownerDocument = pageDocument;
        this.viewBox = { baseVal: { width: 8, height: 10 } };
        this.name = name;
        this.attrs = {};
        this.dataset = {};
        this.style = {};
        this.children = [];
        this.listeners = new Map();
        this.captured = null;
    }
    setAttribute(name, value) {
        this.attrs[name] = value;
    }
    removeAttribute(name) {
        delete this.attrs[name];
    }
    append(...children) {
        for (const c of children) c.parent = this;
        this.children.push(...children);
    }
    remove() {
        this.parent.children = this.parent.children.filter((c) => c !== this);
    }
    // As the DOM's: in its root's tree (a page with no parent stands in the document).
    get isConnected() {
        return !this.parent || (this.parent.children.includes(this) && this.parent.isConnected);
    }
    addEventListener(name, fn, options) {
        this.listeners.set(name, { fn, signal: options?.signal });
    }
    focus() {}
    querySelectorAll() {
        return [];
    }
    setPointerCapture(id) {
        this.captured = id;
    }
    hasPointerCapture(id) {
        return this.captured === id;
    }
    releasePointerCapture() {
        this.captured = null;
    }
    getScreenCTM() {
        return { inverse: () => ({}) };
    }
    createSVGPoint() {
        return {
            x: 0,
            y: 0,
            matrixTransform() {
                return { x: this.x, y: this.y };
            },
        };
    }
    event(name, props = {}) {
        // The button is down unless the event says it came up.
        let stopped = false;
        const event = {
            type: name,
            isTrusted: true,
            button: 0,
            buttons: name === 'pointerup' || name === 'pointercancel' ? 0 : 1,
            pointerId: 7,
            clientX: 1,
            clientY: 1,
            target: this,
            preventDefault() {},
            stopImmediatePropagation: () => (stopped = true),
            ...props,
        };
        for (const c of [...(this.ownerDocument?.capturing ?? [])])
            if (!stopped && c.type === name && !c.signal?.aborted) c.fn(event);
        const l = this.listeners.get(name);
        if (!stopped && l && !l.signal?.aborted) l.fn(event);
    }
}
const svg = new SvgElement('svg');
const root = { querySelectorAll: () => [svg], createElementNS: (_, name) => new SvgElement(name) };
let context = {
        key: 'doc:1:pub',
        document: '1',
        revision: '1',
        root,
        graph: {
            bindings: [],
            values: [],
            fonts: [],
            graphics: [],
            images: [],
            pages: [{ id: 'p' }],
            frames: [canvasFrame],
        },
    },
    feedback = '';
const moves = [],
    selected = [];
const canvas = createCanvasOverlay({
    context: () => context,
    select: (f) => selected.push(f.id),
    report: (m) => (feedback = m),
    change: async (intent, c) => moves.push({ intent, c }),
});
canvas.sync(context);
let layer = svg.children[0];
layer.event('pointerdown', { isTrusted: false });
layer.event('pointerup');
assert.equal(moves.length, 0);
layer.event('pointerdown');
layer.event('pointermove', { clientX: 1.125 });
assert.equal(moves.length, 0, 'drag is uncommitted');
layer.event('pointerup');
layer.event('pointerup');
assert.equal(moves.length, 1, 'one release consumes the intention');
assert.deepEqual(moves[0].intent, {
    kind: 'frame-geometry',
    frame: 'f',
    values: { x: exact(11, 24), y: exact(1) },
});
assert.equal(moves[0].c, context);
layer.event('pointerdown');
layer.event('pointerup');
assert.equal(moves.length, 1, 'stationary selection is not a native edit');
layer.event('pointerdown');
layer.event('pointermove', { clientX: 1.25 });
context = { ...context, key: 'doc:2:pub', revision: '2' };
layer.event('pointerup');
assert.equal(moves.length, 1);
assert.match(feedback, /changed/);
canvas.sync(context);
layer = svg.children[0];
layer.event('pointerdown');
layer.event('pointermove', { clientX: 1.25 });
layer.event('pointercancel');
layer.event('pointerup');
assert.equal(moves.length, 1);
layer.event('keydown', { key: 'ArrowRight', altKey: true, shiftKey: true });
assert.deepEqual(moves[1].intent.values, { width: exact(17, 8), height: exact(3) });
layer.event('pointerdown');
layer.event('pointermove', { clientX: 1.25 });
context = null;
feedback = '';
canvas.sync(null);
assert.equal(svg.children.length, 0);
assert.match(feedback, /changed meanwhile/, 'a drag the document leaves says so');
layer.event('pointerup');
assert.equal(moves.length, 2, 'retired document listeners cannot publish a captured gesture');
console.log(
    'PASS frame canvas owner: exact displacement, captured revision, one release, no-op, cancellation, supersession, retired listeners and keyboard resize',
);

const gestureFailures = [];
const control = async (name, fn) => {
    try {
        await fn();
        console.log('PASS', name);
    } catch (error) {
        gestureFailures.push(name + ': ' + error.message);
    }
};
await control('one pointer owns temporary frame geometry', () => {
    const page = new SvgElement('svg'),
        doc = {
            querySelectorAll: () => [page],
            createElementNS: (_, name) => new SvgElement(name),
        };
    const c = {
        key: 'pointer-owner',
        document: 'p',
        revision: '1',
        root: doc,
        graph: {
            bindings: [],
            values: [],
            fonts: [],
            graphics: [],
            images: [],
            pages: [{ id: 'p' }],
            frames: [canvasFrame, { ...canvasFrame, id: 'g', paint: 1 }],
        },
    };
    const changes = [];
    const owner = createCanvasOverlay({
        context: () => c,
        select() {},
        report() {},
        change: async (i) => changes.push(i),
    });
    owner.sync(c);
    const [first, second] = page.children;
    first.event('pointerdown', { pointerId: 1 });
    first.event('pointermove', { pointerId: 1, clientX: 1.125 });
    second.event('pointerdown', { pointerId: 2 });
    second.event('pointermove', { pointerId: 2, clientX: 1.25 });
    second.event('pointerup', { pointerId: 2 });
    first.event('pointercancel', { pointerId: 2 });
    first.event('pointerup', { pointerId: 1 });
    assert.equal(changes.length, 1);
    assert.equal(changes[0].frame, 'f');
    assert.equal(first.captured, null);
    assert.equal(second.captured, null);
    assert.equal(first.children[0].attrs.x, String(1 / 3), 'temporary first rectangle restored');
    owner.sync(null);
});
await control('a read keeps a gesture on its publication; a change of it ends the gesture', () => {
    const page = new SvgElement('svg'),
        doc = {
            querySelectorAll: () => [page],
            createElementNS: (_, name) => new SvgElement(name),
        };
    const c = {
        key: 'press-query',
        document: 'p',
        revision: '1',
        root: doc,
        graph: {
            bindings: [],
            values: [],
            fonts: [],
            graphics: [],
            images: [],
            pages: [{ id: 'p' }],
            frames: [canvasFrame],
        },
    };
    const reports = [],
        changes = [],
        edits = [];
    let live = c,
        held = c.key;
    const owner = createCanvasOverlay({
        context: () => live,
        held: () => held,
        select() {},
        edit: (frame, captured) => edits.push([frame.id, captured.key]),
        report: (message) => reports.push(message),
        change: async (intention, captured) => changes.push({ intention, captured }),
    });
    owner.sync(c);
    const [layer] = page.children;
    layer.event('pointerdown', { pointerId: 1 });
    live = null;
    owner.sync(null, true);
    assert.deepEqual(reports, []);
    assert.equal(page.children[0], layer, 'the pressed handle stays installed');
    live = c;
    layer.event('pointerup', { pointerId: 1 });
    // A read starts mid-drag (the selection's typography, read once typing rests): the drag
    // goes on, moves on and is released while the read still runs; its change waits it out.
    layer.event('pointerdown', { pointerId: 2 });
    layer.event('pointermove', { pointerId: 2, clientX: 1.125 });
    live = null;
    owner.sync(null, true);
    layer.event('pointermove', { pointerId: 2, clientX: 1.25 });
    layer.event('pointerup', { pointerId: 2 });
    assert.deepEqual(reports.filter(Boolean), [], 'a read does not end the drag');
    assert.equal(changes.length, 1);
    assert.deepEqual(changes[0].intention.values, { x: exact(7, 12), y: exact(1) });
    assert.equal(changes[0].captured, c, 'committed against the publication it was made on');
    // Enter on a frame's handle while a read runs, or a publication is on its way, goes into its
    // text, on the source the handle stands on.
    layer.event('keydown', { key: 'Enter' });
    held = '';
    layer.event('keydown', { key: 'Enter' });
    held = c.key;
    assert.deepEqual(
        edits,
        [
            ['f', c.key],
            ['f', c.key],
        ],
        'no Enter into the text is lost',
    );
    // A whole drag, pressed, moved and released while one read runs, moves the frame.
    layer.event('pointerdown', { pointerId: 4 });
    layer.event('pointermove', { pointerId: 4, clientX: 1.25 });
    layer.event('pointerup', { pointerId: 4, clientX: 1.25 });
    assert.equal(changes.length, 2, 'a drag made during a read is sent');
    assert.deepEqual(changes[1].intention, changes[0].intention);
    changes.length = 1;
    live = c;
    owner.sync(c);
    // The publication or source changes under a moved drag: it ends, and says so.
    layer.event('pointerdown', { pointerId: 3 });
    layer.event('pointermove', { pointerId: 3, clientX: 1.125 });
    live = null;
    held = 'press-query:2';
    owner.sync(null, true);
    assert.match(reports.at(-1), /changed meanwhile/);
    layer.event('pointerup', { pointerId: 3 });
    assert.equal(changes.length, 1);
});
await control('a crop pressed while its publication is on its way waits for it', async () => {
    const page = new SvgElement('svg'),
        doc = {
            addEventListener() {},
            querySelectorAll: () => [page],
            createElementNS: (_, name) => new SvgElement(name),
        };
    page.querySelector = () => null;
    const box = [exact(1), exact(1), exact(2), exact(3)];
    const graph = {
        outcome: 0,
        nodes: [{ kind: 'image', parent: -1, owner: 0, id: 'pic' }],
        layers: [],
        bindings: [],
        values: [],
        fonts: [],
        graphics: [],
        images: [
            {
                ...{ id: 'pic', page: 0, digest: 'd', lengths: [], parent: null, group: null },
                ...{ window: box, placed: box, paint: 0, node: 0 },
            },
        ],
        pages: [{ id: 'p' }],
        frames: [],
    };
    // The same source, published again (a completion of its pages): another publication.
    const at = (publication) => ({
        ...{ key: `crop:1:${publication}`, document: 'p', revision: '1', root: doc, graph },
        ...{ tool: 'crop', cropTarget: 'pic', selected: 'pic' },
    });
    const reports = [],
        changes = [];
    let live = at('1');
    const owner = createCanvasOverlay({
        context: () => live,
        select() {},
        report: (message) => reports.push(message),
        change: async (i, c) => changes.push({ i, c }),
    });
    const settled = () => new Promise((done) => setTimeout(done, 0));
    const bottom = () => {
        const layer = page.children[0];
        return [layer, layer.children.find((c) => c.dataset.publishingCropHandle === 'bottom')];
    };
    owner.sync(live);
    // The publication goes on its way to the page: the crop's handles stand, inert. A drag of
    // the bottom edge made then is not refused: the new publication's edge takes it.
    live = null;
    owner.sync(null, true);
    let [layer, edge] = bottom();
    layer.event('pointerdown', { pointerId: 3, target: edge, clientY: 4 });
    layer.event('pointerup', { pointerId: 3, target: edge, clientY: 3.5 });
    assert.deepEqual(reports.filter(Boolean), [], 'a crop pressed then is not refused');
    assert.equal(layer.attrs['aria-busy'], 'true', 'the crop shows it waits');
    // The press holds a completion's start, never its installation: that is what it waits for.
    assert.equal(owner.gesturing(), true);
    assert.equal(owner.moving(), false, 'a waiting press holds no publication off the page');
    live = at('2');
    owner.sync(live);
    await settled();
    assert.equal(changes.length, 1, 'the drag made meanwhile is committed');
    assert.equal(changes[0].i.operation, 'crop');
    assert.deepEqual(changes[0].i.window[3], { ...exact(5, 2), negative: false });
    assert.equal(changes[0].c, live, 'against the publication that took it');
    // Still down when the publication lands: the crop goes on from where it was pressed.
    live = null;
    owner.sync(null, true);
    [layer, edge] = bottom();
    layer.event('pointerdown', { pointerId: 4, target: edge, clientY: 4 });
    live = at('3');
    owner.sync(live);
    await settled();
    [layer, edge] = bottom();
    assert.equal(layer.captured, 4, 'the new crop takes the pointer still down');
    assert.equal(owner.moving(), true, 'a crop under way holds the next publication');
    layer.event('pointermove', { pointerId: 4, target: edge, clientY: 4.5 });
    layer.event('pointerup', { pointerId: 4, target: edge, clientY: 4.5 });
    assert.equal(changes.length, 2);
    assert.deepEqual(changes[1].i.window[3], { ...exact(7, 2), negative: false });
    assert.deepEqual(reports.filter(Boolean), []);
    // Still down when the publication lands as a new page, which cannot take the pointer: its
    // release there commits the crop.
    class Uncaptured extends SvgElement {
        setPointerCapture() {}
    }
    const heard = [],
        page2 = new Uncaptured('svg'),
        doc2 = {
            addEventListener: (type, fn, options) =>
                heard.push({ type, fn, signal: options.signal }),
            querySelectorAll: () => [page2],
            createElementNS: (_, name) =>
                Object.assign(new Uncaptured(name), { ownerDocument: doc2 }),
        };
    page2.querySelector = () => null;
    live = null;
    owner.sync(null, true);
    [layer, edge] = bottom();
    layer.event('pointerdown', { pointerId: 5, target: edge, clientY: 4 });
    live = { ...at('4'), root: doc2 };
    owner.sync(live);
    await settled();
    for (const l of heard)
        if (l.type === 'pointerup' && !l.signal.aborted)
            l.fn({
                ...{ type: 'pointerup', pointerId: 5, clientX: 1, clientY: 4.5, buttons: 0 },
                ...{ preventDefault() {}, stopImmediatePropagation() {} },
            });
    assert.equal(changes.length, 3, 'a crop taken on a new page lands there');
    assert.deepEqual(changes[2].i.window[3], { ...exact(7, 2), negative: false });
    assert(heard.every((l) => !l.type.startsWith('pointer') || l.signal.aborted));
    owner.sync(null);
});
await control('a press on a handle standing without a current graph waits for it', async () => {
    const page = new SvgElement('svg'),
        keys = new Set(),
        keyEvent = { preventDefault() {}, stopImmediatePropagation() {} },
        doc = capturing({
            addEventListener(type, fn, options) {
                if (type !== 'keydown' || !options?.capture) return;
                keys.add(fn);
                options.signal.addEventListener('abort', () => keys.delete(fn));
            },
            removeEventListener() {},
            querySelectorAll: () => [page],
            createElementNS: (_, name) =>
                Object.assign(new SvgElement(name), { ownerDocument: doc }),
        });
    // An object of no id is `#0`, node 0 of its revision; `shape` names that node's tree.
    const graph = (shape = 'f') => ({
        outcome: 0,
        nodes: [{ kind: 'frame', parent: -1, owner: 0, id: shape }],
        bindings: [],
        values: [],
        fonts: [],
        graphics: [],
        images: [],
        pages: [{ id: 'p' }],
        frames: [canvasFrame],
    });
    const at = (revision, g = graph()) => ({
        key: `stale:${revision}`,
        document: 'p',
        revision,
        root: doc,
        graph: g,
    });
    const reports = [],
        selected = [],
        changes = [];
    let live = at('1');
    const owner = createCanvasOverlay({
        context: () => live,
        select: (f) => selected.push(`${f.id || '#' + f.node}@${live?.revision}`),
        report: (message) => reports.push(message),
        change: async (i, c) => changes.push({ i, c }),
    });
    const settled = () => new Promise((done) => setTimeout(done, 0));
    // An edit's graph is unread (or a query is in flight): the handles drawn from the last graph
    // stand, inert. A press there waits, busy, and is taken by the next graph's object of its key.
    owner.sync(live);
    live = null;
    owner.sync(null, true);
    let layer = page.children[0];
    layer.event('pointerdown', { pointerId: 3 });
    layer.event('pointerup', { pointerId: 3 });
    assert.deepEqual(reports, [], 'a press that waits is not refused');
    assert.deepEqual(selected, [], 'nothing is selected from a graph that is not current');
    assert.equal(layer.attrs['aria-busy'], 'true', 'the pressed object shows it waits');
    assert.equal(layer.children[0].style.cursor, 'progress');
    live = at('2');
    owner.sync(live);
    await settled();
    assert.deepEqual(selected, ['f@2'], 'the press selects the object of its key in the new graph');
    assert.deepEqual(reports, []);
    layer = page.children[0];
    layer.event('pointermove', { pointerId: 3, clientX: 1.125 });
    layer.event('pointerup', { pointerId: 3 });
    assert.equal(changes.length, 0, 'a pointer released while the press waited moves nothing');
    // A query ends and the same graph is current again: the handles it drew take the press.
    const same = live;
    live = null;
    owner.sync(null, true);
    layer.event('pointerdown', { pointerId: 8 });
    layer.event('pointerup', { pointerId: 8 });
    assert.equal(layer.attrs['aria-busy'], 'true');
    live = { ...same };
    owner.sync(live);
    await settled();
    assert.equal(page.children[0], layer, 'the same installation stands');
    assert.deepEqual(selected, ['f@2', 'f@2'], 'the same graph takes the press');
    assert.equal(layer.attrs['aria-busy'], undefined);
    assert.deepEqual(reports, []);
    // Still down when the graph lands: the gesture goes on from where it was pressed.
    live = null;
    owner.sync(null, true);
    layer.event('pointerdown', { pointerId: 4 });
    live = at('3');
    owner.sync(live);
    await settled();
    layer = page.children[0];
    assert.equal(layer.captured, 4, 'the new handle takes the pointer still down');
    layer.event('pointermove', { pointerId: 4, clientX: 1.125 });
    // A browser may take the pointer back from a handle drawn anew (Chrome does, on a new page
    // frame) with the button still down: the drag goes on.
    layer.event('lostpointercapture', { pointerId: 4 });
    layer.event('pointerup', { pointerId: 4, clientX: 1.125 });
    assert.equal(changes.length, 1);
    assert.deepEqual(changes[0].i.values, { x: exact(11, 24), y: exact(1) });
    assert.equal(changes[0].c, live, 'committed against the graph it was taken in');
    // Moved before the graph lands, and then only released: the way it went is kept.
    live = null;
    owner.sync(null, true);
    layer.event('pointerdown', { pointerId: 10 });
    layer.event('pointermove', { pointerId: 10, clientX: 1.125 });
    live = at('3b');
    owner.sync(live);
    await settled();
    layer = page.children[0];
    layer.event('pointerup', { pointerId: 10, clientX: 1.125 });
    assert.equal(changes.length, 2, 'a move made while the press waited is not lost');
    assert.deepEqual(changes[1].i, changes[0].i);
    // Dragged and released before the graph lands: committed once, on that graph.
    live = null;
    owner.sync(null, true);
    layer.event('pointerdown', { pointerId: 11 });
    layer.event('pointermove', { pointerId: 11, clientX: 1.0625 });
    layer.event('pointerup', { pointerId: 11, clientX: 1.125 });
    assert.equal(changes.length, 2, 'nothing is sent from a graph that is not current');
    live = at('3c');
    owner.sync(live);
    await settled();
    assert.equal(changes.length, 3, 'a drag released while the press waited is not lost');
    assert.deepEqual(changes[2].i, changes[0].i);
    assert.equal(changes[2].c, live);
    layer = page.children[0];
    // One the browser takes over (pointercancel) moves nothing.
    live = null;
    owner.sync(null, true);
    layer.event('pointerdown', { pointerId: 12 });
    layer.event('pointermove', { pointerId: 12, clientX: 1.125 });
    layer.event('pointercancel', { pointerId: 12 });
    live = at('3d');
    owner.sync(live);
    await settled();
    assert.equal(changes.length, 3, 'a cancelled drag is not made');
    assert.deepEqual(reports.filter(Boolean), []);
    // Escape while the press waits gives it up: nothing is moved, and nothing said.
    live = null;
    owner.sync(null, true);
    selected.length = 0;
    layer = page.children[0];
    layer.event('pointerdown', { pointerId: 13 });
    layer.event('pointermove', { pointerId: 13, clientX: 1.125 });
    for (const heard of [...keys]) heard({ ...keyEvent, key: 'a' });
    assert.equal(layer.attrs['aria-busy'], 'true', 'another key leaves it waiting');
    for (const heard of [...keys]) heard({ ...keyEvent, key: 'Escape' });
    assert.equal(layer.attrs['aria-busy'], undefined);
    assert.equal(keys.size, 0, 'nothing listens once the press is given up');
    layer.event('pointerup', { pointerId: 13, clientX: 1.125 });
    live = at('3e');
    owner.sync(live);
    await settled();
    assert.deepEqual([changes.length, selected], [3, []], 'a drag given up is not made');
    assert.deepEqual(reports.filter(Boolean), []);
    // Moved and released on the handle drawn anew before its installation took the press: the
    // way the pointer went is still the press's, and the drag lands once.
    live = null;
    owner.sync(null, true);
    layer = page.children[0];
    layer.event('pointerdown', { pointerId: 14 });
    live = at('3f');
    owner.sync(live);
    assert.notEqual(page.children[0], layer, 'the handle is drawn anew');
    layer = page.children[0];
    layer.event('pointermove', { pointerId: 14, clientX: 1.125 });
    layer.event('pointerup', { pointerId: 14, clientX: 1.125 });
    await settled();
    assert.equal(changes.length, 4, 'a release on the new handle before it took the press lands');
    assert.deepEqual(changes[3].i, changes[0].i);
    assert.equal(changes[3].c, live);
    assert.deepEqual(reports.filter(Boolean), []);
    // Taken on a new page (the publication came as a new frame, where the pointer cannot be
    // captured): the new page's next event of that pointer says where the drag is.
    class Uncaptured extends SvgElement {
        setPointerCapture() {}
    }
    const heard = [],
        hostHeard = [],
        host = {
            addEventListener: (type, fn, options) =>
                hostHeard.push({ type, fn, signal: options.signal }),
        },
        page2 = new Uncaptured('svg'),
        doc2 = {
            defaultView: {
                frameElement: {
                    ownerDocument: host,
                    clientLeft: 0,
                    clientTop: 0,
                    getBoundingClientRect: () => ({ left: 0.5, top: 0 }),
                },
            },
            addEventListener(type, fn, options) {
                if (type.startsWith('pointer')) heard.push({ type, fn, signal: options.signal });
                else doc.addEventListener(type, fn, options);
            },
            removeEventListener() {},
            querySelectorAll: () => [page2],
            createElementNS: (_, name) =>
                Object.assign(new Uncaptured(name), { ownerDocument: doc2 }),
        };
    const fire = (list, type, props) => {
        for (const l of [...list])
            if (l.type === type && !l.signal.aborted)
                l.fn({
                    type,
                    isTrusted: true,
                    button: 0,
                    buttons: 0,
                    clientX: 1,
                    clientY: 1,
                    preventDefault() {},
                    stopImmediatePropagation() {},
                    ...props,
                });
    };
    const onPage2 = (type, props) => fire(heard, type, props);
    const pressedThenNewPage = async (pointerId, revision) => {
        live = at(`${revision}-old`);
        owner.sync(live);
        live = null;
        owner.sync(null, true);
        layer = page.children[0];
        layer.event('pointerdown', { pointerId });
        layer.event('pointermove', { pointerId, clientX: 1.0625 });
        live = { ...at(revision), root: doc2 };
        owner.sync(live);
        await settled();
        assert.equal(page2.children[0].captured, null, 'the new page takes no capture');
    };
    await pressedThenNewPage(14, '3f');
    assert.equal(changes.length, 4, 'nothing is sent before the pointer is heard again');
    onPage2('pointermove', { pointerId: 14, buttons: 1, clientX: 1.125 });
    onPage2('pointerup', { pointerId: 14, clientX: 1.125 });
    assert.equal(changes.length, 5, 'a drag still down goes on, and lands, on the new page');
    assert.deepEqual(changes[4].i, changes[0].i);
    assert.equal(changes[4].c, live);
    // Its release gone with the old page: the next move, with no button, commits where it went.
    await pressedThenNewPage(15, '3g');
    onPage2('pointermove', { pointerId: 15, clientX: 4 });
    assert.equal(changes.length, 6, 'a release the old page took is not lost');
    assert.deepEqual(changes[5].i.values, { x: exact(19, 48), y: exact(1) }, 'where it went down');
    // Another press before the new page heard the pointer: the drag lands once, where it went,
    // and a release heard later adds nothing.
    await pressedThenNewPage(16, '3h');
    onPage2('pointerdown', { pointerId: 17 });
    assert.equal(changes.length, 7, 'another press lands the drag');
    assert.deepEqual(changes[6].i.values, { x: exact(19, 48), y: exact(1) });
    onPage2('pointerup', { pointerId: 16, clientX: 3 });
    assert.equal(changes.length, 7, 'never twice');
    // Released around the page, in the shell: mapped through the frame's offset, landed once.
    await pressedThenNewPage(18, '3i');
    fire(hostHeard, 'pointerup', { pointerId: 18, clientX: 1.625 });
    assert.equal(changes.length, 8, 'a release around the page lands the drag');
    assert.deepEqual(changes[7].i, changes[0].i);
    fire(hostHeard, 'pointerup', { pointerId: 18, clientX: 1.625 });
    assert.equal(changes.length, 8, 'never twice');
    assert(
        [...heard, ...hostHeard].every((l) => !l.type.startsWith('pointer') || l.signal.aborted),
        'nothing listens once the drag has landed',
    );
    assert.deepEqual(reports.filter(Boolean), []);
    // An object of no id is found again only in a tree of the same shape.
    const unnamed = { ...canvasFrame, id: '', node: 0 };
    live = { ...at('4'), graph: { ...graph(), frames: [unnamed] } };
    owner.sync(live);
    live = null;
    owner.sync(null, true);
    selected.length = 0;
    page.children[0].event('pointerdown', { pointerId: 5 });
    page.children[0].event('pointerup', { pointerId: 5 });
    live = { ...at('5', graph('g')), graph: { ...graph('g'), frames: [unnamed] } };
    owner.sync(live);
    await settled();
    assert.deepEqual(selected, [], '`#0` of another tree is not the object pressed');
    assert.match(reports.at(-1), /select the object again/);
    // A press that another tool the person chose supersedes ends without a word.
    live = null;
    owner.sync(null, true);
    page.children[0].event('pointerdown', { pointerId: 6 });
    const said = reports.length;
    live = { ...at('6'), tool: 'rectangle' };
    owner.sync(live);
    assert.equal(reports.length, said, 'no message for a tool the person chose');
    owner.sync(null);
});
await control('a press taken late leaves the keyboard where the person moved it', async () => {
    const page = new SvgElement('svg'),
        listening = new Set(),
        outside = {
            defaultView: null,
            addEventListener: (type, fn) => type === 'focusin' && listening.add(fn),
            removeEventListener: (type, fn) => type === 'focusin' && listening.delete(fn),
        },
        doc = {
            defaultView: null,
            // A press still under way is heard on each page installed while it lasts.
            addEventListener() {},
            querySelectorAll: () => [page],
            createElementNS: (_, name) =>
                Object.assign(new SvgElement(name), { ownerDocument: outside }),
        };
    const at = (revision) => ({
        key: `late:${revision}`,
        document: 'p',
        revision,
        root: doc,
        graph: {
            bindings: [],
            values: [],
            fonts: [],
            graphics: [],
            images: [],
            pages: [{ id: 'p' }],
            frames: [canvasFrame],
        },
    });
    const selected = [];
    let live = at('1');
    const owner = createCanvasOverlay({
        context: () => live,
        select: (f) => selected.push(f.id),
        report() {},
        change: async () => {},
    });
    const settled = () => new Promise((done) => setTimeout(done, 0));
    const focused = [];
    const press = async (revision, focusMoves) => {
        owner.sync(live);
        live = null;
        owner.sync(null, true);
        page.children[0].event('pointerdown', { pointerId: 1 });
        page.children[0].event('pointerup', { pointerId: 1 });
        assert.equal(listening.size, 1, 'the waiting press watches the focus');
        // The person focuses a control outside the page (a Properties field) meanwhile.
        if (focusMoves) for (const fn of listening) fn({ target: {} });
        live = at(revision);
        owner.sync(live);
        page.children[0].focus = () => focused.push(revision);
        await settled();
        assert.equal(listening.size, 0, 'the taken press stops watching');
    };
    await press('2', false);
    assert.deepEqual(selected, ['f']);
    assert.deepEqual(focused, ['2'], 'taken with no focus moved, it takes the keyboard');
    await press('3', true);
    assert.deepEqual(selected, ['f', 'f'], 'taken after focus moved, it still selects');
    assert.deepEqual(focused, ['2'], 'and leaves the keyboard where the person put it');
    owner.sync(null);
});
await control('same-publication graph refresh replaces gesture evidence', () => {
    const page = new SvgElement('svg'),
        doc = {
            querySelectorAll: () => [page],
            createElementNS: (_, name) => new SvgElement(name),
        };
    let c = {
        key: 'same-publication',
        document: 'p',
        revision: '1',
        root: doc,
        graph: {
            bindings: [],
            values: [],
            fonts: [],
            graphics: [],
            images: [],
            pages: [{ id: 'p' }],
            frames: [canvasFrame],
        },
    };
    const changes = [];
    const owner = createCanvasOverlay({
        context: () => c,
        select() {},
        report() {},
        change: async (i) => changes.push(i),
    });
    owner.sync(c);
    c = {
        ...c,
        graph: {
            bindings: [],
            values: [],
            fonts: [],
            graphics: [],
            images: [],
            pages: [{ id: 'p' }],
            frames: [canvasFrame],
        },
    };
    owner.sync(c);
    page.children[0].event('keydown', { key: 'ArrowRight' });
    assert.equal(changes.length, 1, 'refreshed current graph must remain usable');
    owner.sync(null);
});
await control('old-document drag feedback cannot replace fresh panel state', async () => {
    const page = new SvgElement('svg');
    panelPorts.frame.contentDocument = {
        addEventListener() {},
        querySelectorAll: (selector) => (selector === 'svg.page' ? [page] : []),
        // No free object is painted: Select asks no reading of objects in text.
        querySelector: () => null,
        createElementNS: (_, name) => new SvgElement(name),
    };
    panelPorts.upToDate = () => true;
    panelPorts.current = {
        ...state('canvas'),
        compositionView: 'Publication',
        artifact: { publication: '1' },
    };
    await refresh();
    element('publishing-frame-tool').dispatchEvent(new Event('click'));
    await drain();
    const layer = page.children[0];
    assert(layer, 'real panel installs canvas');
    layer.event('pointerdown');
    layer.event('pointermove', { clientX: 1.125 });
    panelPorts.current = state('replacement');
    panelElement.hidden = true;
    panel.refreshPublishing();
    await drain();
    assert.equal(element('publishing-canvas-error').textContent, '');
    assert.equal(page.children.length, 0);
});
assert.deepEqual(gestureFailures, [], 'controlled frame lifetime failures');

panelPorts.current = {
    ...state('capacity'),
    compositionView: 'Publication',
    artifact: { publication: '9' },
};
let nativeCapacity = [
    { id: 'a', overset: true },
    { id: 'b', overset: false },
];
panelPorts.upToDate = () => true;
panelPorts.frame.contentWindow.litrynPreview = {
    selectionState: () => ({ nativeSelection: null }),
    publishing: () => nativeCapacity,
    observe: () => ({ input: { hasIntent: false } }),
};
await refresh();
assert.match(element('publishing-capacity').textContent, /^1 overset · 0 unplaced$/);
assert.match(element('publishing-story-status').children[0].children[0].textContent, /overset/);
panelPorts.upToDate = () => false;
panel.refreshPublishing();
await drain();
assert.match(element('publishing-capacity').textContent, /still composing/);
assert(
    element('publishing-story-status').children.every(
        (li) => !li.children[0].textContent.includes('fits'),
    ),
    'stale native results cannot claim capacity',
);
panelPorts.upToDate = () => true;
nativeCapacity = [
    { id: 'a', overset: false },
    { id: 'b', overset: false },
];
panel.refreshPublishing();
await drain();
assert.match(element('publishing-capacity').textContent, /^0 overset · 0 unplaced$/);
element('publishing-story-status').children[1].children[1].dispatchEvent(new Event('click'));
assert.equal(
    element('publishing-story').value,
    'b',
    'capacity result navigates real existing story controls',
);
console.log(
    'PASS story capacity panel: current overset, stale results unavailable, recovery and story controls',
);

// Exact page intent is captured by the real panel; queries do not acknowledge it.
graph.pages.push({ ...graph.pages[0], id: 'q' }, { ...graph.pages[0], id: 'r' });
panelPorts.current = state('page-order');
await refresh();
assert(element('publishing-page-earlier').disabled);
assert(!element('publishing-page-later').disabled);
const pageSubmit = (direction) => {
    const e = new Event('submit', { cancelable: true });
    Object.defineProperty(e, 'submitter', { value: { getAttribute: () => direction } });
    element('publishing-page-form').dispatchEvent(e);
};
selectGate = deferred();
pageSubmit('later');
assert.deepEqual(composers.at(-1), [
    { kind: 'page-order', order: ['q', 'p', 'r'] },
    'page-order',
    '1',
]);
element('publishing-page-order').value = 'r';
selectGate.reject(new Refusal('Source changed before page move'));
await drain();
await refresh();
assert.match(element('publishing-action-error').textContent, /Source changed/);
assert(element('publishing-page-later').disabled);
assert(!element('publishing-page-earlier').disabled);
const beforePages = composers.length;
for (const kind of ['source', 'native', 'continuation']) {
    panelPorts.sourceComposition = kind === 'source';
    panelPorts.continuation.active = kind === 'continuation';
    panelPorts.frame.contentWindow.litrynPreview.observe = () => ({
        input: { hasIntent: kind === 'native' },
    });
    pageSubmit('earlier');
    await drain();
    assert.equal(composers.length, beforePages);
    assert.match(element('publishing-action-error').textContent, /composing|still updating/);
}
panelPorts.sourceComposition = false;
panelPorts.continuation.active = false;
panelPorts.frame.contentWindow.litrynPreview.observe = () => ({ input: { hasIntent: false } });
selectGate = deferred();
pageSubmit('earlier');
assert.deepEqual(composers.at(-1)[0], { kind: 'page-order', order: ['p', 'r', 'q'] });
panelPorts.current = state('new-page-document');
await refresh();
selectGate.reject(Error('obsolete move'));
await drain();
assert.equal(element('publishing-action-error').textContent, '');
console.log(
    'PASS page-order panel: stable ID selection, captured complete permutation, boundary controls, preedit/continuation refusal and retired feedback',
);

// Pages without ids are `@pageN` in source order: after a move, `@page3` names another page, so
// the choice follows the moved page to its new place, and a second Earlier moves it again.
{
    const named = graph.pages.map((page) => page.id);
    graph.pages.forEach((page, i) => (page.id = `@page${i + 1}`));
    panelPorts.current = state('idless');
    await refresh();
    element('publishing-page-order').value = '@page3';
    selectGate = deferred();
    pageSubmit('earlier');
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'page-order',
        order: ['@page1', '@page3', '@page2'],
    });
    selectGate.resolve();
    await drain();
    panelPorts.current = state('idless', '2');
    await refresh();
    assert.equal(element('publishing-page-order').value, '@page2', 'the moved page stays chosen');
    selectGate = deferred();
    pageSubmit('earlier');
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'page-order',
        order: ['@page2', '@page1', '@page3'],
    });
    selectGate.resolve();
    await drain();
    graph.pages.forEach((page, i) => (page.id = named[i]));
    console.log('PASS page-order panel: an id-less page stays chosen after its move');
}

// A current canvas does not imply that a just-opened panel has queried its graph.
panelPorts.current = state('page-query');
await refresh();
element('publishing-page-order').value = 'p';
panelPorts.current = state('page-query', '2');
queryGate = deferred();
panel.refreshPublishing();
await drain();
assert(element('publishing-page-controls').disabled);
assert(element('publishing-page-earlier').disabled);
assert(element('publishing-page-later').disabled);
assert.deepEqual(
    element('publishing-page-order').children.map((o) => o.value),
    ['p', 'q', 'r'],
    'old options carry no available control',
);
const beforeQueryAction = composers.length;
pageSubmit('later');
await drain();
assert.equal(composers.length, beforeQueryAction);
assert.match(element('publishing-action-error').textContent, /changed/);
queryGate.resolve({
    status: 0,
    publishing: { ...graph, pages: [graph.pages[1], graph.pages[0], graph.pages[2]] },
});
await drain();
assert(!element('publishing-page-controls').disabled);
assert.deepEqual(
    element('publishing-page-order').children.map((o) => o.value),
    ['q', 'p', 'r'],
);
assert.equal(element('publishing-page-order').value, 'p');
assert(!element('publishing-page-earlier').disabled);
assert(!element('publishing-page-later').disabled);
assert.match(
    element('publishing-action-error').textContent,
    /changed/,
    'query cannot erase the refused action',
);
console.log(
    'PASS page query boundary: pending controls unavailable, stale programmatic submission refused, exact refreshed order and preserved action feedback',
);

// Decorations use source evidence, not native geometry or synthetic frame IDs: a page owner,
// its decoration nodes (instances with no id of their own) and the artworks that exist.
graph.furniture = [{ id: 'header' }];
graph.owners = [
    { id: 'p', kind: 'page' },
    { id: 'base', kind: 'artwork' },
    { id: 'band', kind: 'artwork' },
];
graph.nodes = [{ id: '', kind: 'instance', owner: 0, depth: 0, artwork: 1, on: 'all' }];
graph.instances = [
    {
        page: 0,
        item: 0,
        lengths: [1, 0, 3, 1].map((n) => ({ numerator: String(n), denominator: '1' })),
        paint: 4,
        style: null,
    },
];
panelPorts.current = state('decorations');
panelPorts.upToDate = () => false;
await refresh();
assert(!element('publishing-decorations-controls').disabled);
assert.equal(element('publishing-decorations-owner').value, 'p');
assert.match(element('publishing-decorations-current').textContent, /Paints base/);
assert.deepEqual(
    element('publishing-decorations-artwork').children.map((o) => o.value),
    ['base', 'band'],
);
const decorationSubmit = (id) => {
    const e = new Event('submit', { cancelable: true });
    Object.defineProperty(e, 'submitter', { value: { id } });
    element('publishing-decorations-form').dispatchEvent(e);
};
selectGate = deferred();
element('publishing-decorations-artwork').value = 'band';
decorationSubmit('publishing-decorations-add');
assert.deepEqual(composers.at(-1), [
    { kind: 'owner-decorations', owner: 'p', decorations: ['base', 'band'] },
    'decorations',
    '1',
]);
selectGate.reject(new Refusal('Source changed during decorations action'));
await drain();
element('publishing-refresh').dispatchEvent(new Event('click'));
await refresh();
assert.match(element('publishing-action-error').textContent, /Source changed/);
selectGate = deferred();
decorationSubmit('publishing-decorations-remove');
assert.deepEqual(composers.at(-1)[0], { kind: 'owner-decorations', owner: 'p', decorations: [] });
selectGate.resolve();
await drain();
assert.equal(element('publishing-action-error').textContent, '');
const beforeDecorations = composers.length;
for (const kind of ['source', 'native', 'continuation']) {
    panelPorts.sourceComposition = kind === 'source';
    panelPorts.continuation.active = kind === 'continuation';
    panelPorts.frame.contentWindow.litrynPreview.observe = () => ({
        input: { hasIntent: kind === 'native' },
    });
    decorationSubmit('publishing-decorations-add');
    await drain();
    assert.equal(composers.length, beforeDecorations);
    assert.match(element('publishing-action-error').textContent, /composing|still updating/);
}
panelPorts.sourceComposition = false;
panelPorts.continuation.active = false;
panelPorts.frame.contentWindow.litrynPreview.observe = () => ({ input: { hasIntent: false } });
// Decorations by page are edited in source: shown, and no list is written over them.
graph.nodes = [{ id: '', kind: 'instance', owner: 0, depth: 0, artwork: 1, on: 'rest' }];
panelPorts.current = state('keyed-decorations');
await refresh();
assert.match(element('publishing-decorations-current').textContent, /by page/);
assert(element('publishing-decorations-add').disabled);
assert(element('publishing-decorations-remove').disabled);
decorationSubmit('publishing-decorations-add');
await drain();
assert.equal(composers.length, beforeDecorations);
assert.match(element('publishing-action-error').textContent, /Source/);
graph.nodes = [{ id: '', kind: 'instance', owner: 0, depth: 0, artwork: 1, on: 'all' }];
selectGate = deferred();
decorationSubmit('publishing-decorations-remove');
panelPorts.current = state('new-decorations-document');
await refresh();
selectGate.reject(Error('old decorations refusal'));
await drain();
assert.equal(element('publishing-action-error').textContent, '');
// A publication containing only repeated text still has usable page controls.
const savedStories = graph.stories,
    savedFrames = graph.frames;
graph.stories = [];
graph.frames = [];
panelPorts.current = state('furniture-only');
await refresh();
assert(!element('publishing-decorations-controls').disabled);
assert(!element('publishing-page-controls').disabled);
assert(!element('publishing-canvas').disabled);
assert(element('publishing-select').disabled);
assert(element('publishing-frame-controls').disabled);
graph.stories = savedStories;
graph.frames = savedFrames;
console.log(
    'PASS decorations panel: source-only admission, captured owner and list, keyed decorations left to source, independent query feedback, composition refusal, document retirement and text-only page controls',
);

panelPorts.current = state('decorations-capacity');
panelPorts.upToDate = () => true;
{
    panelPorts.frame.contentWindow.litrynPreview.publishing = () => [
        { id: 'a', overset: false },
        { id: 'b', overset: false },
        { id: '@p/base/header', overset: true },
    ];
    await refresh();
    assert.match(element('publishing-capacity').textContent, /1 overset/);
    const last = element('publishing-story-status').children.at(-1);
    assert.equal(last.children.length, 1);
    assert.match(last.children[0].textContent, /overset.*Repeated text, read-only/);
}

// Real graphic panel captures signed exact values; query/document ownership is shared.
panelPorts.current = state('graphics');
// A drawn shape has no id: it is `#N`, its node.
graph.graphics = [
    {
        id: '',
        page: 0,
        shape: 'line',
        lengths: [1, 1, 2, 0, 1].map((n, i) => ({
            numerator: String(n),
            denominator: i === 4 ? '72' : '1',
            negative: false,
        })),
        rgb: [10, 20, 30],
        paint: 2,
        node: 0,
    },
];
await refresh();
assert.equal(element('publishing-graphic').value, '#0');
assert(!element('publishing-graphic-apply').disabled);
const graphicSubmit = (id) => {
    const e = new Event('submit', { cancelable: true });
    Object.defineProperty(e, 'submitter', { value: { id } });
    element('publishing-graphic-form').dispatchEvent(e);
};
element('publishing-graphic-width').value = '-1/2';
selectGate = deferred();
graphicSubmit('publishing-graphic-apply');
assert.deepEqual(composers.at(-1), [
    {
        kind: 'graphic-edit',
        operation: 'update',
        graphicId: '#0',
        pageId: 'p',
        shape: 'line',
        lengths: [
            { numerator: '1', denominator: '1', negative: false },
            { numerator: '1', denominator: '1', negative: false },
            { numerator: '1', denominator: '2', negative: true },
            { numerator: '0', denominator: '1', negative: false },
            { numerator: '1', denominator: '72', negative: false },
        ],
        rgb: [10, 20, 30],
    },
    'graphics',
    '1',
]);
element('publishing-graphic-width').value = '999';
selectGate.reject(new Refusal('Graphic source superseded'));
await drain();
await refresh();
assert.match(element('publishing-action-error').textContent, /Graphic source superseded/);
selectGate = deferred();
graphicSubmit('publishing-graphic-delete');
assert.deepEqual(composers.at(-1)[0], {
    kind: 'page-tree',
    action: 'delete',
    ids: ['#0'],
});
selectGate.resolve();
await drain();
assert.equal(element('publishing-action-error').textContent, '');
// A new shape is written with no id.
selectGate = deferred();
graphicSubmit('publishing-graphic-create');
assert.equal(composers.at(-1)[0].operation, 'create');
assert.equal(composers.at(-1)[0].graphicId, '');
selectGate.resolve();
await drain();
const beforeGraphic = composers.length;
for (const kind of ['source', 'native', 'continuation']) {
    panelPorts.sourceComposition = kind === 'source';
    panelPorts.continuation.active = kind === 'continuation';
    panelPorts.frame.contentWindow.litrynPreview.observe = () => ({
        input: { hasIntent: kind === 'native' },
    });
    graphicSubmit('publishing-graphic-delete');
    await drain();
    assert.equal(composers.length, beforeGraphic);
    assert.match(element('publishing-action-error').textContent, /composing|still updating/);
}
panelPorts.sourceComposition = false;
panelPorts.continuation.active = false;
panelPorts.frame.contentWindow.litrynPreview.observe = () => ({ input: {} });
selectGate = deferred();
graphicSubmit('publishing-graphic-delete');
panelPorts.current = state('after-graphics');
await refresh();
selectGate.reject(Error('old graphic refusal'));
await drain();
assert.equal(element('publishing-action-error').textContent, '');
console.log(
    'PASS graphic panel: exact signed captured intention, create/update/delete, source barrier and feedback ownership, preedit/continuation and old-document refusal',
);

// A rectangle stroked by edge (LANGUAGE §12): the Edge choice shows that edge, its controls
// write that edge, and the whole-stroke controls are off; Corner stays on, since an edge runs
// along a rounded corner's arc, and its Corners choice shows one corner's radius.
{
    const nodes = graph.nodes,
        graphics = graph.graphics;
    const third = { numerator: '1', denominator: '36', negative: false };
    graph.graphics = [
        {
            ...graphics[0],
            shape: 'rectangle',
            stroke: {
                painted: true,
                form: 'edges',
                width: { numerator: '1', denominator: '72', negative: false },
                cap: 'butt',
                join: 'miter',
                align: 'center',
                start: 'none',
                end: 'none',
                dash: 'solid',
            },
        },
    ];
    graph.nodes = [
        {
            id: '',
            kind: 'graphic',
            owner: 0,
            depth: 0,
            box: {
                fill: { kind: 'none' },
                stroke: { kind: 'none' },
                strokeForm: 'none',
                strokeWidth: null,
                corner: 'record',
                radius: { numerator: '0', denominator: '1', negative: false },
                radii: [
                    { numerator: '0', denominator: '1', negative: false },
                    { numerator: '1', denominator: '12', negative: false },
                    { numerator: '0', denominator: '1', negative: false },
                    { numerator: '0', denominator: '1', negative: false },
                ],
                styled: { fill: false, stroke: false, corner: false },
                edges: [
                    {
                        edge: 'top',
                        form: 'record',
                        paint: { kind: 'named', name: 'black' },
                        width: third,
                    },
                    { edge: 'right', form: 'none', paint: { kind: 'none' }, width: null },
                    { edge: 'bottom', form: 'none', paint: { kind: 'none' }, width: null },
                    { edge: 'left', form: 'named', paint: { kind: 'written' }, width: null },
                ],
            },
        },
    ];
    panelPorts.current = state('edges');
    await refresh();
    assert.equal(element('publishing-graphic-edge').value, 'top');
    assert.equal(element('publishing-graphic-edge-paint').value, 'black');
    assert.equal(element('publishing-graphic-edge-width').value, '2');
    assert(!element('publishing-graphic-edge-width').disabled);
    // Its corners round with its edges (each edge's line runs along the arcs).
    assert(!element('publishing-graphic-corner').disabled);
    assert.equal(element('publishing-graphic-corner').value, '');
    assert.equal(element('publishing-graphic-corner').placeholder, 'per corner');
    element('publishing-graphic-corner-which').value = 'top-right';
    element('publishing-graphic-corner-which').dispatchEvent(new Event('change'));
    assert.equal(element('publishing-graphic-corner').value, '6');
    assert.equal(element('publishing-graphic-corner').placeholder, '');
    assert(element('publishing-graphic-line-width').disabled);
    assert(element('publishing-graphic-stroke-paint').disabled);
    element('publishing-graphic-edge').value = 'left';
    element('publishing-graphic-edge').dispatchEvent(new Event('change'));
    assert(element('publishing-graphic-edge-paint').disabled);
    element('publishing-graphic-edge').value = 'bottom';
    element('publishing-graphic-edge').dispatchEvent(new Event('change'));
    assert.equal(element('publishing-graphic-edge-paint').value, 'none');
    assert(element('publishing-graphic-edge-width').disabled);
    selectGate = deferred();
    element('publishing-graphic-edge-paint').value = 'white';
    element('publishing-graphic-edge-paint').dispatchEvent(new Event('change'));
    assert.deepEqual(composers.at(-1), [
        { kind: 'box-edit', box: '#0', field: 'edge-paint', value: 'white', edge: 'bottom' },
        'edges',
        '1',
    ]);
    selectGate.resolve();
    await drain();
    // The chosen corner's radius is one edit of that corner.
    selectGate = deferred();
    element('publishing-graphic-corner').value = '4';
    element('publishing-graphic-corner').dispatchEvent(new Event('change'));
    assert.deepEqual(composers.at(-1), [
        { kind: 'box-edit', box: '#0', field: 'corner', value: '4', corner: 'top-right' },
        'edges',
        '1',
    ]);
    selectGate.resolve();
    await drain();
    element('publishing-graphic-corner-which').value = 'all';
    element('publishing-graphic-corner-which').dispatchEvent(new Event('change'));
    // An ellipse with no stroke: Stroke shows None and writes the whole stroke on its #N; its
    // width waits for a paint.
    graph.graphics = [
        {
            ...graphics[0],
            shape: 'ellipse',
            stroke: { ...graph.graphics[0].stroke, painted: false, form: 'none' },
        },
    ];
    graph.nodes = [{ id: '', kind: 'graphic', owner: 0, depth: 0 }];
    panelPorts.current = state('ellipse');
    await refresh();
    const strokePaint = element('publishing-graphic-stroke-paint');
    assert(!strokePaint.disabled);
    assert.equal(strokePaint.value, 'none');
    assert(element('publishing-graphic-line-width').disabled);
    selectGate = deferred();
    strokePaint.value = 'black';
    strokePaint.dispatchEvent(new Event('change'));
    assert.deepEqual(composers.at(-1), [
        { kind: 'box-edit', box: '#0', field: 'stroke', value: 'black' },
        'ellipse',
        '1',
    ]);
    selectGate.resolve();
    await drain();
    graph.nodes = nodes;
    graph.graphics = graphics;
}
console.log(
    'PASS edge controls: the chosen edge shown and written, whole-stroke controls off, one corner written; an ellipse takes a whole stroke',
);

// Actual image form, controlled File acquisition, unchanged session barrier.
const { createHash } = await import('node:crypto');
const originalCrypto = globalThis.crypto;
Object.defineProperty(globalThis, 'crypto', {
    configurable: true,
    value: {
        subtle: {
            digest: async (name, bytes) => {
                assert.equal(name, 'SHA-256');
                return Uint8Array.from(createHash('sha256').update(bytes).digest()).buffer;
            },
        },
    },
});
const png = await (await import('node:fs/promises')).readFile('examples/resources/gradient.png');
const digest = '27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019';
const whole = (n) => ({ numerator: String(n), denominator: '1', negative: false });
// An image has no id: the editor names it by its node, `#0`.
graph.images = [
    {
        id: '',
        page: 0,
        digest: digest,
        // x, y and a width; the height follows the picture's proportions.
        lengths: [...[1, 2, 4].map(whole), null],
        group: null,
        parent: null,
        window: [1, 2, 4, 2].map(whole),
        placed: [1, 2, 4, 2].map(whole),
        paint: 3,
        node: 0,
    },
];
panelPorts.current = state('images');
await refresh();
const imageSubmit = (id) => {
    const e = new Event('submit', { cancelable: true });
    Object.defineProperty(e, 'submitter', { value: { id } });
    element('publishing-image-form').dispatchEvent(e);
};
const fileGate = () => {
    const gate = deferred();
    let reads = 0;
    const file = {
        size: png.length,
        arrayBuffer: () => {
            reads++;
            return gate.promise;
        },
    };
    element('publishing-image-file').files = [file];
    element('publishing-image-file').value = 'selected.png';
    return {
        ...gate,
        file,
        reads: () => reads,
        complete: () => gate.resolve(Uint8Array.from(png).buffer),
    };
};
try {
    assert(!element('publishing-image-controls').disabled);
    assert.equal(element('publishing-image-digest').value, digest);
    const expected = {
        kind: 'image-edit',
        operation: 'update',
        imageId: '#0',
        pageId: 'p',
        digest: digest,
        lengths: [...[1, 2, 4].map(whole), null],
        png: png.toString('base64'),
    };
    assert.equal(element('publishing-image-height').value, '');
    assert.equal(element('publishing-image-fit').value, 'none');
    assert(element('publishing-image-fit-once').disabled, 'no group fits it');
    let read = fileGate();
    selectGate = deferred();
    const before = composers.length;
    imageSubmit('publishing-image-apply');
    assert.equal(read.reads(), 1);
    assert.equal(composers.length, before);
    const shownWidth = element('publishing-image-width').value;
    element('publishing-image-width').value = '999';
    const replacement = { size: 3 };
    element('publishing-image-file').files = [replacement];
    read.complete();
    await drain();
    assert.deepEqual(composers.at(-1), [expected, 'images', '1']);
    selectGate.resolve();
    await drain();
    assert.equal(
        element('publishing-image-file').value,
        'selected.png',
        'new selection not cleared by earlier successful import',
    );
    assert.equal(element('publishing-image-file').files[0], replacement);
    // Real barrier's explicit refusal is persistent across a successful query.
    await refresh();
    read = fileGate();
    selectGate = deferred();
    imageSubmit('publishing-image-apply');
    panelPorts.current = state('images', '2');
    read.complete();
    await drain();
    assert.equal(composers.at(-1)[2], '1', 'original revision passed to real barrier');
    selectGate.reject(new Refusal('Source changed before the publication action.'));
    await drain();
    await refresh();
    assert.match(element('publishing-action-error').textContent, /Source changed/);
    assert.equal(element('publishing-image-file').value, 'selected.png');
    // Superseding explicit action owns the result; old read never reaches dispatch.
    await refresh();
    read = fileGate();
    imageSubmit('publishing-image-apply');
    const beforeSecond = composers.length;
    selectGate = deferred();
    imageSubmit('publishing-image-delete');
    assert.equal(composers.length, beforeSecond + 1);
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'page-tree',
        action: 'delete',
        ids: ['#0'],
    });
    selectGate.reject(new Refusal('New deletion refused'));
    await drain();
    read.complete();
    await drain();
    assert.equal(composers.length, beforeSecond + 1);
    assert.match(element('publishing-action-error').textContent, /New deletion refused/);
    // New document retires read and its feedback, but does not invent a new operation.
    read = fileGate();
    imageSubmit('publishing-image-apply');
    const beforeOpen = composers.length;
    panelPorts.current = state('new-image-document');
    await refresh();
    read.complete();
    await drain();
    assert.equal(composers.length, beforeOpen);
    assert.equal(element('publishing-action-error').textContent, '');
    assert.equal(element('publishing-image-file').value, '');
    element('publishing-image-file').files = [];
    for (const kind of ['source', 'native', 'continuation']) {
        panelPorts.sourceComposition = kind === 'source';
        panelPorts.continuation.active = kind === 'continuation';
        panelPorts.frame.contentWindow.litrynPreview.observe = () => ({
            input: { hasIntent: kind === 'native' },
        });
        imageSubmit('publishing-image-delete');
        await drain();
        assert.equal(composers.length, beforeOpen);
        assert.match(element('publishing-action-error').textContent, /composing|still updating/);
    }
    panelPorts.sourceComposition = false;
    panelPorts.continuation.active = false;
    panelPorts.frame.contentWindow.litrynPreview.observe = () => ({ input: {} });
    await refresh();
    // The 999 typed after that Apply is a draft, which renders keep (form_draft.ts): withdrawn.
    element('publishing-image-width').value = shownWidth;
    // A new image is asked for with no key: it has no id.
    selectGate = deferred();
    imageSubmit('publishing-image-create');
    const { png: omitted, ...duplicated } = expected;
    assert.deepEqual(composers.at(-1)[0], {
        ...duplicated,
        operation: 'create',
        imageId: '',
    });
    selectGate.resolve();
    await drain();
    // Width and height together refuse: a box is a group's, and nothing is sent.
    await refresh();
    const sent = composers.length;
    element('publishing-image-height').value = '2';
    imageSubmit('publishing-image-apply');
    await drain();
    assert.equal(composers.length, sent);
    assert.match(element('publishing-action-error').textContent, /width or height, not both/);
    // Fit is one edit of the group holding the image, or of a new one around it.
    await refresh();
    element('publishing-image-fit').value = 'contain';
    element('publishing-image-content-align').value = 'top';
    selectGate = deferred();
    element('publishing-image-fit-apply').dispatchEvent(new Event('click'));
    await drain();
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'image-edit',
        operation: 'fit',
        imageId: '#0',
        fit: 'contain',
        contentAlign: 'top',
    });
    selectGate.resolve();
    await drain();
    console.log(
        'PASS image form: captured bytes/geometry/revision, no trust, superseded read/action/document, new file retained, explicit source refusal/query feedback, composition and resource-only duplication, one size, fit',
    );
} finally {
    Object.defineProperty(globalThis, 'crypto', { configurable: true, value: originalCrypto });
}

const objectGraph = { pages: [{ id: 'p' }] };
const imageObject = {
    id: '',
    node: 5,
    page: 0,
    digest: digest,
    lengths: [exact(1, 3), exact(2), exact(4), null].map((q) => q && { ...q, negative: false }),
    group: null,
    parent: null,
    window: [exact(1, 3), exact(2), exact(4), exact(2)].map((q) => ({ ...q, negative: false })),
    placed: [exact(1, 3), exact(2), exact(4), exact(2)].map((q) => ({ ...q, negative: false })),
    paint: 3,
};
assert.deepEqual(objectChange(imageObject, objectGraph, 1, -8, false), {
    kind: 'image-edit',
    operation: 'update',
    imageId: '#5',
    pageId: 'p',
    digest: digest,
    lengths: [exact(67, 192), exact(15, 8), exact(4), null].map(
        (q) => q && { ...q, negative: false },
    ),
});
// A resize writes one side, and the other follows: the written width, a height when only a
// vertical drag moves, and at the natural size the side native placed.
assert.deepEqual(
    objectChange(imageObject, objectGraph, 8, 16, true).lengths,
    [exact(1, 3), exact(2), exact(33, 8), null].map((q) => q && { ...q, negative: false }),
);
assert.deepEqual(objectChange(imageObject, objectGraph, 0, 16, true).lengths.slice(2), [
    null,
    { ...exact(9, 4), negative: false },
]);
assert.deepEqual(
    objectChange(
        { ...imageObject, lengths: [...imageObject.lengths.slice(0, 2), null, null] },
        objectGraph,
        -16,
        0,
        true,
    ).lengths.slice(2),
    [{ ...exact(15, 4), negative: false }, null],
);
// A group that fits the image places it: the group is what moves, by its id or `#N`, and resizing
// the image there refuses (the size is the group's box).
const fitted = { ...objectGraph, nodes: [{ kind: 'group', id: '', values: { fit: 'cover' } }] };
assert.deepEqual(objectChange({ ...imageObject, parent: 0, group: 0 }, fitted, 8, 0, false), {
    kind: 'page-tree',
    action: 'translate',
    ids: ['#0'],
    dx: { ...exact(1, 8), negative: false },
    dy: { ...exact(0, 1), negative: false },
});
assert.deepEqual(
    objectChange(
        { ...imageObject, parent: 0, group: 0 },
        { ...fitted, nodes: [{ ...fitted.nodes[0], id: 'plate' }] },
        0,
        8,
        false,
    ).ids,
    ['plate'],
);
assert.throws(
    () => objectChange({ ...imageObject, parent: 0, group: 0 }, fitted, 8, 0, true),
    /group fits/,
);
assert.equal(
    objectChange(
        { ...imageObject, parent: 0, group: 0 },
        { ...objectGraph, nodes: [{ kind: 'group', values: { fit: null } }] },
        8,
        0,
        false,
    ).kind,
    'image-edit',
);
// Off the page is a place: an image and a graphic may start at negative coordinates.
assert.equal(objectChange(imageObject, objectGraph, -64, 0, false).lengths[0].negative, true);
assert.throws(() => objectChange(imageObject, objectGraph, -256, 0, true), /width and height/);
const lineObject = {
    id: '',
    node: 3,
    page: 0,
    shape: 'line',
    lengths: [exact(3), exact(4), { ...exact(2), negative: true }, exact(1), exact(1, 72)].map(
        (q) => ({ negative: false, ...q }),
    ),
    rgb: [10, 20, 30],
    paint: 4,
};
assert.deepEqual(objectChange(lineObject, objectGraph, 64, -64, true), {
    kind: 'graphic-edit',
    operation: 'update',
    graphicId: '#3',
    pageId: 'p',
    shape: 'line',
    lengths: [exact(3), exact(4), { ...exact(1), negative: true }, exact(0), exact(1, 72)].map(
        (q) => ({ negative: false, ...q }),
    ),
    rgb: [10, 20, 30],
});
assert.throws(() => objectChange(lineObject, objectGraph, 128, -64, true), /cannot meet/);
assert.deepEqual(objectChange(lineObject, objectGraph, 192, 0, true).lengths[2], {
    ...exact(1),
    negative: false,
});
assert.equal(lineObject.lengths[2].negative, true, 'no graph mutation');
// An object with no id is addressed as `#N`, its node in this revision.
assert.equal(
    objectChange({ ...lineObject, id: '', node: 5 }, objectGraph, 64, 0, true).graphicId,
    '#5',
);
assert.equal(
    objectChange({ ...imageObject, id: '', node: 7 }, objectGraph, 8, 0, false).imageId,
    '#7',
);
const graphicObject = {
    ...lineObject,
    node: 6,
    shape: 'rectangle',
    lengths: [1, 1, 3, 2, 0].map((n) => ({ ...exact(n), negative: false })),
};
assert.throws(() => objectChange(graphicObject, objectGraph, -192, 0, true), /width and height/);
for (const delta of [NaN, Infinity, 0.25, 64000001])
    assert.throws(() => objectChange(imageObject, objectGraph, delta, 0, false), /too large/);
{
    const page = new SvgElement('svg'),
        doc = {
            querySelectorAll: () => [page],
            createElementNS: (_, name) => new SvgElement(name),
        };
    let c = {
        key: 'objects',
        document: 'objects',
        revision: '1',
        root: doc,
        graph: {
            bindings: [],
            values: [],
            fonts: [],
            ...objectGraph,
            frames: [],
            graphics: [lineObject, graphicObject],
            images: [imageObject],
            nodes: [],
            layers: [],
            inputs: [],
            useArguments: [],
            shapes: [],
        },
    };
    const changes = [],
        selected = [];
    let error = '';
    const owner = createCanvasOverlay({
        context: () => c,
        select: (o) => selected.push(o.id || `#${o.node}`),
        report: (s) => (error = s),
        change: async (i, captured) => changes.push({ i, captured }),
    });
    owner.sync(c);
    const controls = page.children.filter((e) => e.dataset.publishingObject),
        guide = page.children.find((e) => e.dataset.publishingGuides);
    assert.equal(controls.length, 3);
    assert(guide);
    assert.equal(guide.attrs['pointer-events'], 'none');
    assert.equal(guide.attrs['aria-hidden'], 'true');
    assert(guide.children.length <= 67, 'bounded label and path inventory');
    // The image has no id: the canvas keys it by its node.
    const image = controls.find((e) => e.dataset.publishingObject === '#5');
    image.event('pointerdown');
    image.event('pointermove', { clientX: 1.25 });
    assert.equal(changes.length, 0);
    image.event('pointerup');
    assert.equal(changes.length, 1);
    assert.equal(changes[0].i.kind, 'image-edit');
    assert.equal(changes[0].i.digest, digest);
    assert.equal(changes[0].captured, c);
    assert.equal(selected.at(-1), '#5');
    const line = controls.find((e) => e.dataset.publishingObject === '#3');
    assert(
        Number(line.children[0].attrs.width) > 0,
        'negative line deltas still have a nonnegative hit rectangle',
    );
    line.event('keydown', { key: 'ArrowRight', altKey: true });
    assert.equal(changes.at(-1).i.graphicId, '#3');
    assert.equal(changes.at(-1).i.lengths[2].numerator, '127');
    assert.equal(changes.at(-1).i.lengths[2].denominator, '64');
    assert(changes.at(-1).i.lengths[2].negative);
    image.event('pointerdown');
    image.event('pointermove', { clientX: 1.125 });
    c = { ...c, key: 'after-image-delete', revision: '2', graph: { ...c.graph, images: [] } };
    owner.sync(c);
    image.event('pointerup');
    assert.equal(changes.length, 2);
    assert.match(error, /changed meanwhile/);
    assert(!page.children.some((e) => e.dataset.publishingObject === '#5'));
    owner.sync(null);
    assert.equal(page.children.length, 0, 'all object and ruler layers retire');
    page.viewBox.baseVal = { width: 1e9, height: 1 };
    owner.sync(c);
    const coarse = page.children.find((e) => e.dataset.publishingGuides);
    assert(coarse.children.length <= 67);
    owner.sync(null);
    // An object with no id is its node, `#N`: its handle, selection and request all say so.
    page.viewBox.baseVal = { width: 6, height: 9 };
    c = {
        ...c,
        key: 'unnamed',
        revision: '3',
        graph: { ...c.graph, images: [], graphics: [{ ...graphicObject, id: '', node: 4 }] },
    };
    owner.sync(c);
    const unnamed = page.children.find((e) => e.dataset.publishingObject === '#4');
    assert(unnamed, 'an id-less graphic has a handle keyed by its node');
    unnamed.event('keydown', { key: 'ArrowRight' });
    assert.equal(changes.at(-1).i.graphicId, '#4');
    assert.equal(unnamed.attrs['aria-pressed'], 'true');
    owner.sync(null);
}
console.log(
    'PASS object canvas: exact image identity and one written size, signed line endpoints, shared source transactions, deletion cancellation, bounded rulers, full retirement and objects with no id by node',
);

// Proof panel feedback is publication-associated; late results never download a
// replaced document, acknowledge a newer action or erase a source-action refusal.
{
    let proofGate;
    const proofCalls = [],
        downloads = [];
    panelPorts.queryProof = (...args) => {
        proofCalls.push(args);
        return proofGate.promise;
    };
    panelPorts.bytes = (value) => new Uint8Array(Buffer.from(value, 'base64'));
    panelPorts.download = (bytes, name) => downloads.push({ bytes: [...bytes], name });
    panelPorts.current = proofState();
    panelPorts.upToDate = () => true;
    await refresh();
    const click = (id) => element('publishing-' + id).dispatchEvent(new Event('click'));
    const reply = { ...proofReply(), preflight: { pages: 3, blocked: 2, flags: [0, 5, 2] } };
    proofGate = deferred();
    click('preflight');
    await drain(); // The proof asks once pending pages are complete.
    assert.deepEqual(proofCalls.at(-1), [{ kind: 'preflight' }, '1', '1', '7']);
    proofGate.resolve(reply);
    await drain();
    assert.match(element('publishing-proof-result').textContent, /2 blocking/);
    const row = element('publishing-preflight-stories').children[0];
    assert.match(row.textContent, /b: overset, overfull/);
    row.children[0].dispatchEvent(new Event('click'));
    assert.equal(element('publishing-story').value, 'b');
    element('publishing-action-error').textContent = 'Preserved action refusal';
    await refresh();
    assert.match(element('publishing-proof-result').textContent, /2 blocking/);
    assert.equal(element('publishing-action-error').textContent, 'Preserved action refusal');
    proofGate = deferred();
    click('proof-pdf');
    proofGate.reject(new Refusal('Native blocked proof'));
    await drain();
    assert.match(element('publishing-proof-error').textContent, /Native blocked proof/);
    await refresh();
    assert.match(element('publishing-proof-error').textContent, /Native blocked proof/);
    assert.equal(downloads.length, 0);
    proofGate = deferred();
    click('proof-pdf');
    const encoded = Buffer.from('%PDF-1.7\nopaque').toString('base64');
    proofGate.resolve({ ...proofReply(), proof: encoded });
    await drain();
    assert.equal(downloads.length, 1);
    assert.equal(downloads[0].name, 'Proof.pdf');
    assert.deepEqual(downloads[0].bytes, [...Buffer.from(encoded, 'base64')]);
    assert.equal(element('publishing-proof-error').textContent, '');
    assert.equal(element('publishing-action-error').textContent, 'Preserved action refusal');
    proofGate = deferred();
    element('publishing-proof-page').value = '1';
    click('proof-svg');
    await drain();
    element('publishing-proof-page').value = '2';
    assert.deepEqual(proofCalls.at(-1), [{ kind: 'svg', page: 0 }, '1', '1', '7']);
    panelPorts.current = proofState('2');
    await refresh();
    proofGate.resolve({ ...proofReply(), proof: encoded });
    await drain();
    assert.equal(downloads.length, 1);
    assert.equal(element('publishing-proof-error').textContent, '');
    assert.equal(element('publishing-proof-result').textContent, '');
    panelPorts.current = proofState();
    await refresh();
    proofGate = deferred();
    click('proof-pdf');
    await drain();
    panelPorts.current = proofState('1', '1', '9');
    panel.refreshPublishing();
    proofGate.resolve({ ...proofReply(), proof: encoded });
    await drain();
    assert.equal(downloads.length, 1);
    assert.match(element('publishing-proof-error').textContent, /changed/);
    for (const kind of ['source', 'native', 'continuation']) {
        panelPorts.sourceComposition = kind === 'source';
        panelPorts.continuation.active = kind === 'continuation';
        panelPorts.frame.contentWindow.litrynPreview.observe = () => ({
            input: { hasIntent: kind === 'native' },
        });
        const count = proofCalls.length;
        click('proof-pdf');
        await drain();
        assert.equal(proofCalls.length, count);
        assert.match(element('publishing-proof-error').textContent, /composing|still updating/);
    }
    panelPorts.sourceComposition = false;
    panelPorts.continuation.active = false;
    panelPorts.frame.contentWindow.litrynPreview.observe = () => ({ input: {} });
    // Export after its own completion: the completed publication is shown and the graph read
    // its showing starts holds the session. Export waits for the session to settle and that read
    // to end, then exports the completed publication; it never refuses as still updating.
    panelPorts.current = proofState();
    await refresh();
    const completion = deferred();
    let settle = deferred();
    panelPorts.completePages = () => completion.promise;
    panelPorts.settled = () => settle.promise;
    proofGate = deferred();
    const asked = proofCalls.length;
    click('proof-pdf');
    await drain();
    panelPorts.current = proofState('1', '1', '8');
    // The completed publication is on its way to the page and its graph is read: Preflight and
    // Export stay offered, a click then is not lost, and what it asks waits for the page and the
    // read as this one does.
    panelPorts.upToDate = () => false;
    panelPorts.querying = true;
    queryGate = deferred();
    panel.refreshPublishing();
    await drain();
    assert.equal(
        element('publishing-proof-controls').disabled,
        false,
        'a publication still installing, or a read, does not take Preflight and Export away',
    );
    panelPorts.upToDate = () => true;
    completion.resolve();
    await drain();
    assert.equal(element('publishing-proof-error').textContent, '', 'no refusal while it reads');
    assert.equal(proofCalls.length, asked, 'nothing is asked of a session still reading');
    queryGate.resolve({ status: 0, publishing: graph });
    panelPorts.querying = false;
    await drain();
    assert.equal(proofCalls.length, asked, 'it waits for the session to settle');
    settle.resolve();
    settle = { promise: Promise.resolve() };
    await drain();
    assert.equal(element('publishing-proof-error').textContent, '');
    assert.deepEqual(proofCalls.at(-1), [{ kind: 'pdf' }, '1', '1', '8']);
    proofGate.resolve({ ...proofReply(), proofPublication: '8', proof: encoded });
    await drain();
    assert.equal(downloads.length, 2);
    assert.equal(element('publishing-proof-error').textContent, '');
    panelPorts.completePages = async () => {};
    panelPorts.settled = async () => {};
    console.log(
        'PASS proof owners: current identity, stale completion, source/preedit/continuation refusal, failure cleanup, navigable preflight, independent persistent feedback, captured page, exact download and the wait for its own completion',
    );
}

// A control's change asked while the graph of its source is on its way (a new revision's read)
// waits for that read and is then made; it is never refused as still updating.
{
    panelPorts.current = proofState();
    panelPorts.upToDate = () => true;
    await refresh();
    const asked = composers.length;
    panelPorts.current = proofState('1', '2', '8');
    queryGate = deferred();
    panel.refreshPublishing();
    await drain();
    panelPorts.querying = true;
    selectGate = deferred();
    const [last] = panelPorts.frame.contentDocument.querySelectorAll('svg.page');
    const shown = [];
    last.scrollIntoView = ({ block }) => shown.push(block);
    element('pages-add').dispatchEvent(new Event('click'));
    await drain();
    assert.equal(composers.length, asked, 'nothing is asked before the graph of its source');
    assert.equal(element('publishing-canvas-error').textContent, '', 'no refusal while it reads');
    queryGate.resolve({ status: 0, publishing: graph });
    panelPorts.querying = false;
    await drain();
    assert.deepEqual(composers.at(-1), [{ kind: 'page-create', pageId: 'p' }, '1', '2']);
    assert.deepEqual(shown, [], 'nothing is shown before the page is there');
    selectGate.resolve();
    await drain();
    assert.equal(element('publishing-canvas-error').textContent, '');
    assert.deepEqual(shown, ['start'], 'the page added is shown');
    // A read of the current source (the selection's typography once typing rests) leaves the
    // controls and tools offered: a click then is not lost.
    await refresh();
    panelPorts.querying = true;
    panel.refreshPublishing();
    await drain();
    for (const id of [
        'publishing-graphic-controls',
        'publishing-image-controls',
        'publishing-page-controls',
        'tool-rectangle',
    ])
        assert.equal(element(id).disabled, false, `${id} stays offered through a read`);
    panelPorts.querying = false;
    await refresh();
    console.log(
        'PASS a page added while its source is read is added once the read ends; a read takes no control away',
    );
}

// Draw owner stages only visual bounds, commits one grid intention on release,
// and retires a held gesture when its tool/source evidence changes.
{
    const page = new SvgElement('svg'),
        events = new Map();
    const doc = {
        querySelectorAll: () => [page],
        createElementNS: (_, name) => new SvgElement(name),
        addEventListener: (name, fn, options) => events.set(name, { fn, signal: options?.signal }),
    };
    let current = {
        key: 'draw:1',
        document: 'draw',
        revision: '1',
        root: doc,
        tool: 'frame',
        graph: { pages: [{ id: 'p' }], frames: [], images: [], graphics: [] },
    };
    const creations = [];
    let feedback = '',
        held = '';
    const owner = createCanvasOverlay({
        context: () => current,
        held: () => held,
        select() {},
        change() {
            throw Error('draw cannot mutate geometry');
        },
        report: (m) => (feedback = m),
        create: (...args) => creations.push(args),
    });
    owner.sync(current);
    let surface = page.children[0].children[0];
    surface.event('pointerdown');
    surface.event('pointermove', { clientX: 4, clientY: 3 });
    assert.equal(creations.length, 0);
    surface.event('pointerup');
    assert.equal(creations.length, 1);
    assert.deepEqual(creations[0].slice(0, 2), [0, [64, 64, 192, 128]]);
    surface.event('pointerup');
    assert.equal(creations.length, 1);
    surface.event('pointerdown');
    surface.event('pointermove', { clientX: 2, clientY: 2 });
    feedback = '';
    events.get('keydown').fn({ key: 'Escape' });
    surface.event('pointerup');
    assert.equal(creations.length, 1);
    assert.equal(feedback, '', 'Escape ends the drawing without a word');
    surface.event('pointerdown');
    surface.event('pointermove', { clientX: 2, clientY: 2 });
    current = { ...current, tool: 'rectangle' };
    owner.sync(current);
    surface.event('pointerup');
    assert.equal(creations.length, 1);
    surface = page.children[0].children[0];
    surface.event('pointerdown');
    surface.event('pointermove', { clientX: 2, clientY: 2 });
    current = { ...current, key: 'draw:2', revision: '2' };
    surface.event('pointerup');
    assert.equal(creations.length, 1);
    // A press while a read holds the session (no context, its publication and source held)
    // draws: a read refuses no gesture, and what it places waits the read out.
    current = { ...current, key: 'draw:3', revision: '3' };
    owner.sync(current);
    surface = page.children[0].children[0];
    held = current.key;
    const drawn = current;
    current = null;
    owner.sync(null, true, { tool: drawn.tool, guidesOnly: drawn.guidesOnly });
    feedback = '';
    surface.event('pointerdown');
    surface.event('pointermove', { clientX: 4, clientY: 3 });
    surface.event('pointerup');
    assert.equal(feedback, '', 'a read refuses no press');
    assert.equal(creations.length, 2);
    assert.equal(creations[1][2], drawn, 'placed on the publication it was drawn on');
    // A press while a publication of the source is on its way to the page (no context, none
    // held) waits for it: the drag made meanwhile is placed on the page that arrives.
    held = '';
    owner.sync(null, true, { tool: drawn.tool, guidesOnly: drawn.guidesOnly });
    surface.event('pointerdown');
    surface.event('pointerup', { clientX: 4, clientY: 3 });
    assert.equal(feedback, '', 'a publication on its way refuses no press');
    assert.equal(creations.length, 2);
    current = { ...drawn, key: 'draw:3:2' };
    owner.sync(current);
    await new Promise((done) => setTimeout(done, 0));
    assert.equal(creations.length, 3, 'the drag made meanwhile is placed');
    assert.deepEqual(creations[2].slice(0, 2), [0, [64, 64, 192, 128]]);
    assert.equal(creations[2][2], current, 'on the publication that took it');
    owner.sync(null);
    assert.equal(page.children.length, 0);
}
console.log(
    'PASS direct draw owner: one atomic intention, exact grid, Escape, duplicate release, tool/source retirement',
);

// A picture drawn while a background read holds the host is placed: the read changes nothing the
// drag was made on. Another document meanwhile still refuses it.
{
    const page = new SvgElement('svg');
    panelPorts.upToDate = () => true;
    panelPorts.frame.contentDocument = {
        addEventListener() {},
        querySelectorAll: () => [page],
        createElementNS: (_, name) => new SvgElement(name),
    };
    const picture = new File([new Uint8Array([0x89, 0x50, 0x4e, 0x47])], 'a.png', {
        type: 'image/png',
    });
    const turns = () => new Promise((next) => setTimeout(next, 20));
    const draw = async (meanwhile) => {
        element('place-image-file').files = [picture];
        element('place-image-file').dispatchEvent(new Event('change'));
        await turns();
        // The file's bytes arrive only once `meanwhile` has happened.
        const bytes = deferred();
        picture.arrayBuffer = () => bytes.promise;
        const surface = page.children[0].children[0];
        surface.event('pointerdown');
        surface.event('pointermove', { clientX: 4, clientY: 3 });
        surface.event('pointerup', { clientX: 4, clientY: 3 });
        meanwhile();
        bytes.resolve(new Uint8Array([0x89, 0x50, 0x4e, 0x47]).buffer);
        await turns();
        delete picture.arrayBuffer;
    };
    selectGate = deferred();
    const before = composers.length;
    await draw(() => (panelPorts.querying = true));
    assert.equal(element('publishing-canvas-error').textContent, '', 'a read refuses no picture');
    assert.equal(composers.length, before + 1, 'the picture is placed');
    assert.equal(composers.at(-1)[0].kind, 'image-edit');
    assert.equal(composers.at(-1)[0].operation, 'create');
    panelPorts.querying = false;
    selectGate.reject(new Refusal('not placed in this check'));
    await turns();
    await draw(() => (panelPorts.current = state('4')));
    assert.equal(composers.length, before + 1, 'another document takes no picture drawn before it');
}
console.log('PASS a picture drawn while a background read is under way is placed');

// Every document is a publication: its tools open once per document and query the
// graph; any nonzero graph outcome is a source-located refusal of the whole graph.
{
    let queries = 0;
    const gate = deferred();
    const refusedPorts = {
        ...panelPorts,
        current: state('31', '1'),
        readComposition: async () => null,
        readPublishing: () => {
            queries++;
            return gate.promise;
        },
    };
    const refusedPanel = createPublishing(refusedPorts);
    refusedPanel.refreshPublishing();
    await drain();
    assert.equal(element('publishing-panel').hidden, false, 'publication tools open');
    assert.equal(queries, 1, 'the open panel queries the current graph');
    gate.resolve({
        status: 0,
        publishing: {
            version: 1,
            outcome: 4,
            origin: { start: 12, length: 3 },
            styles: [],
            pages: [],
            flows: [],
            stories: [],
            frames: [],
            parents: [],
            furniture: [],
            instances: [],
            graphics: [],
            images: [],
            owners: [],
            nodes: [],
            layers: [],
            inputs: [],
            useArguments: [],
            shapes: [],
            values: [],
            bindings: [],
            fonts: [],
        },
    });
    await drain();
    assert.match(element('publishing-query-error').textContent, /\(missing reference\)/);
    console.log('PASS graph refusal: every nonzero outcome is a source-located refusal');
}

// Generated pages, the one Continuation control and flow edits. Each story here has its
// own declared flow.
{
    const exact = (n) => ({ numerator: String(n), denominator: '1', negative: false });
    const pageOf = (id, flow, occurrence) => ({
        id,
        flow,
        occurrence,
        written: null,
        inherits: false,
        side: null,
        width: exact(6),
        height: exact(9),
        margin: exact(0),
        // Bleed and slug by edge: top, right, bottom, left.
        bleed: [0, 0, 0, 0].map(exact),
        slug: [0, 0, 0, 0].map(exact),
        opening: null,
        spread: null,
    });
    const flowOf = (id, story, occurrences, firstPage) => ({
        id,
        lengths: [6, 9, 1, 1, 1, 1, 0].map(exact),
        columns: 1,
        story,
        minimum: story === null ? 0 : 1,
        occurrences,
        firstPage,
        bleed: [0, 0, 0, 0].map(exact),
    });
    const bodyFrame = (page, flow, occurrence, next) => ({
        id: `@${flow === 0 ? 'body' : 'text'}/${occurrence}`,
        generated: true,
        flow,
        occurrence,
        story: flow === 0 ? 1 : 0,
        page,
        next,
        columns: 1,
        paint: 0,
        node: null,
        lengths: [1, 1, 4, 7, 0, 0].map(exact),
    });
    const flowGraph = {
        values: [],
        bindings: [],
        fonts: [],
        version: 1,
        outcome: 0,
        origin: { start: 0, length: 0 },
        styles: [],
        parents: [],
        furniture: [],
        instances: [],
        graphics: [],
        images: [],
        owners: [],
        nodes: [],
        layers: [],
        inputs: [],
        useArguments: [],
        shapes: [],
        pages: [
            pageOf('cover', null, 0),
            pageOf('@body/1', 0, 1),
            pageOf('@body/2', 0, 2),
            pageOf('@text/1', 1, 1),
        ],
        flows: [flowOf('body', 1, 2, 1), flowOf('text', 0, 1, 3)],
        stories: [
            {
                id: 'text',
                composer: 'paragraph',
                style: null,
                firstFrame: 2,
                flow: 1,
            },
            {
                id: 'article',
                composer: 'paragraph',
                style: null,
                firstFrame: 3,
                flow: 0,
                main: false,
            },
        ],
        frames: [
            bodyFrame(1, 0, 1, 1),
            bodyFrame(2, 0, 2, null),
            bodyFrame(3, 1, 1, null),
            {
                ...bodyFrame(0, 0, 0, 0),
                id: 'lead',
                generated: false,
                flow: null,
                occurrence: 0,
            },
        ],
    };
    // The decoder orders generated frames after source frames.
    flowGraph.frames = [flowGraph.frames[3], ...flowGraph.frames.slice(0, 3)];
    flowGraph.frames[0].next = 1;
    flowGraph.frames[1].next = 2;
    flowGraph.stories[0].firstFrame = 3;
    flowGraph.stories[1].firstFrame = 0;
    const changes = [];
    let flowGate = deferred();
    const flowPorts = {
        ...panelPorts,
        upToDate: () => true,
        current: {
            ...state('41', '1'),
            flow: { outcome: 'limit', failed: 0, passes: 2, unplaced: 0 },
        },
        readComposition: async () => null,
        readPublishing: () => flowGate.promise,
        changePublishing: async (...args) => {
            changes.push(args);
        },
    };
    const flowPanel = createPublishing(flowPorts);
    element('publishing-panel').hidden = false;
    flowPanel.refreshPublishing();
    await drain();
    flowGate.resolve({ status: 0, publishing: flowGraph });
    await drain();
    // Page order offers declaration units only: the cover page and each flow
    // with all its pages, not every generated page.
    assert.deepEqual(
        element('publishing-page-order').children.map((o) => o.value),
        ['cover', 'body', 'text'],
    );
    // Generated pages are labelled by flow occurrence; choosing one shows its paginate in
    // Properties (ui/properties/page_properties.ts).
    const items = element('page-list').children;
    assert.equal(items.length, 4);
    const generated = items[2].children[0];
    assert.equal(generated.dataset.generated, 'true');
    assert.equal(generated.children.at(-1).textContent, 'body · 2');
    assert.equal(items[0].children[0].dataset.generated, undefined);
    // Continuation failures are visible in the inspector.
    assert.match(
        element('publishing-flow').textContent,
        /Paginate body stopped at the most pages a page number can count/,
    );
    console.log('PASS flow panel: generated labels, flow units and visible limit');
}
