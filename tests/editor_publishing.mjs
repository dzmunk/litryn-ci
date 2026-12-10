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
    });
    return import(
        'data:text/javascript;base64,' +
            Buffer.from(built.outputFiles[0].contents).toString('base64')
    );
};
globalThis.window = { addEventListener() {}, setTimeout };
globalThis.location = { href: 'http://localhost/editor/' };
const deferred = () => {
    let resolve, reject;
    const promise = new Promise((r, j) => {
        resolve = r;
        reject = j;
    });
    return { promise, resolve, reject };
};
const { createSession } = await load('session');
let preedit = false,
    retired = 0;
const prepared = [],
    calls = [],
    replies = [];
const ports = {
    upToDate: () => true,
    checkpoint() {},
    sourceComposition: false,
    continuation: { active: false },
    frame: {
        src: '',
        contentWindow: {
            litrynPreview: { observe: () => ({ input: { hasIntent: preedit } }) },
            litrynPreviewInstallation: { sections: 1 },
        },
    },
    status() {},
    message() {},
    sourcePosition() {},
    refreshFormats() {},
    retire() {
        retired++;
    },
    prepareFrame: (url) => prepared.push(url),
    stageTiming: {},
    post: async (route, body) => {
        calls.push({ route, body });
        return replies.shift().promise;
    },
};
const session = createSession(ports);
Object.defineProperties(ports, Object.getOwnPropertyDescriptors(session));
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
await assert.rejects(pending, /Source changed/);
assert(!session.querying);
// A query cannot install its result across a document replacement either.
gate = deferred();
replies.push(gate);
pending = session.queryPublishing();
session.current = state('2');
gate.resolve(state('1', '2'));
await assert.rejects(pending, /Source changed/);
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
await assert.rejects(blocked, /Wait for current source/);
session.current = state('1', '2');
gate.resolve({ ...state(), composition: { objective: 2 } });
await assert.rejects(pending, /Source changed/);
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
// Captured selection waits for the source owner, then refuses a changed revision.
session.busy = true;
pending = session.selectStory('a', '1', '1');
assert.equal(session.barrierWaiters.length, 1);
session.current = state('1', '2');
session.busy = false;
session.barrierWaiters.shift()();
await assert.rejects(pending, /Source changed/);
assert.equal(calls.filter((c) => c.route === 'render').length, 0);
session.current = state();
for (const kind of ['source', 'native', 'continuation']) {
    ports.sourceComposition = kind === 'source';
    preedit = kind === 'native';
    ports.continuation.active = kind === 'continuation';
    await assert.rejects(session.selectStory('a', '1', '1'), /composition|visual input/);
}
ports.sourceComposition = false;
preedit = false;
ports.continuation.active = false;
// Untrusted, a story is selected and composed like any other: its Lua calls stand as Needs
// trust blocks (LANGUAGE_12 §9a), so selection never waits for trust.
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
await assert.rejects(pending, /Source changed/);
for (const kind of ['source', 'native', 'continuation']) {
    ports.sourceComposition = kind === 'source';
    preedit = kind === 'native';
    ports.continuation.active = kind === 'continuation';
    await assert.rejects(
        session.changePublishing({ kind: 'page-tree', action: 'delete', ids: ['f'] }, '1', '2'),
        /composition|visual input/,
    );
}
ports.sourceComposition = false;
preedit = false;
ports.continuation.active = false;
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
ports.sourceComposition = true;
session.busy = false;
session.barrierWaiters.shift()();
await assert.rejects(pending, /Source barrier unavailable/);
assert.equal(calls.length, beforeDeclarationCalls);
ports.sourceComposition = false;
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
    if (changed === 'continuation') ports.continuation.active = true;
    if (changed === 'reader') ports.upToDate = () => false;
    gate.resolve(proofReply());
    await assert.rejects(pending, /changed during proof/);
    assert(!session.querying);
    session.pending = [];
    session.disconnected = false;
    ports.continuation.active = false;
    ports.upToDate = () => true;
}
session.current = proofState();
for (const changed of ['untrusted', 'selected', 'preedit', 'native', 'continuation', 'reader']) {
    session.current = proofState();
    session.current.trusted = session.current.authorized = changed !== 'untrusted';
    session.current.selectedStory = changed === 'selected' ? 'a' : null;
    ports.sourceComposition = changed === 'preedit';
    preedit = changed === 'native';
    ports.continuation.active = changed === 'continuation';
    ports.upToDate = () => changed !== 'reader';
    const count = calls.length;
    await assert.rejects(
        session.queryProof({ kind: 'pdf' }, '1', '1', '7'),
        /current complete publication/,
    );
    assert.equal(calls.length, count);
}
ports.sourceComposition = false;
preedit = false;
ports.continuation.active = false;
ports.upToDate = () => true;
session.current = proofState();
gate = deferred();
replies.push(gate);
pending = session.queryProof({ kind: 'pdf' }, '1', '1', '7');
gate.resolve({ ...proofReply(), status: 3, proofPublication: '0', preflight: null, proof: null });
await assert.rejects(
    pending,
    /Native proof query refused/,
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
assert.equal(session.current.highWater, '0');
assert.equal(session.current.artifact.publication, '7');
session.current = state();
// Any finished query gives a selection that changed meanwhile its skipped format refresh.
{
    const formats = ports.refreshFormats;
    let refreshes = 0;
    ports.refreshFormats = () => {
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
    ports.refreshFormats = formats;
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
    }
    replaceChildren() {
        this.children = [];
        this.value = '';
    }
    append(...children) {
        for (const child of children) {
            this.children.push(child);
            if (!this.value) this.value = child.value;
        }
    }
    setAttribute() {}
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
const { createPublishing } = await load('publishing');
let queryGate,
    selectGate,
    queryCalls = 0;
const selections = [],
    composers = [];
let outlineReads = 0;
const panelPorts = {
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
    queryPublishing: () => {
        queryCalls++;
        return queryGate.promise;
    },
    selectStory: async (...args) => {
        selections.push(args);
        return selectGate.promise;
    },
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
                composer: 'paragraph',
                breakBefore: 'none',
                keepWithNext: false,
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
                composer: 'paragraph',
                breakBefore: 'none',
                keepWithNext: false,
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
            composer: 'paragraph',
            style: null,
            firstFrame: 0,
            flow: null,
            main: false,
        },
        { id: 'b', composer: 'line', style: 1, firstFrame: 1, flow: null, main: false },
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
selectGate = deferred();
element('publishing-story').value = 'b';
element('publishing-story-form').dispatchEvent(new Event('submit', { cancelable: true }));
assert.deepEqual(selections, [['b', '1', '1']]);
element('publishing-story').value = 'a';
selectGate.reject(Error('source changed during barrier'));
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
assert.deepEqual(composers, [[{ kind: 'story-composer', story: 'a', composer: 'line' }, '1', '1']]);
element('publishing-composer').value = 'paragraph';
selectGate.reject(Error('composer source changed'));
await drain();
assert.match(element('publishing-action-error').textContent, /composer source changed/);
element('publishing-refresh').dispatchEvent(new Event('click'));
await refresh();
assert.match(element('publishing-action-error').textContent, /composer source changed/);
// Named text style uses the same source-only barrier and document/attempt feedback owner.
assert.equal(element('publishing-style').children.length, 3);
selectGate = deferred();
element('publishing-style').value = 'caption';
element('publishing-style-form').dispatchEvent(new Event('submit', { cancelable: true }));
assert.deepEqual(composers.at(-1), [
    { kind: 'story-style', story: 'a', style: 'caption' },
    '1',
    '1',
]);
element('publishing-style').value = 'body';
selectGate.reject(Error('style source superseded'));
await drain();
element('publishing-refresh').dispatchEvent(new Event('click'));
await refresh();
assert.match(element('publishing-action-error').textContent, /style source superseded/);
selectGate = deferred();
element('publishing-style').value = '';
element('publishing-style-form').dispatchEvent(new Event('submit', { cancelable: true }));
assert.deepEqual(composers.at(-1), [{ kind: 'story-style', story: 'a', style: '' }, '1', '1']);
selectGate.resolve();
await drain();
assert.equal(element('publishing-action-error').textContent, '');
const beforeStyle = composers.length;
element('publishing-style').value = 'missing';
element('publishing-style-form').dispatchEvent(new Event('submit', { cancelable: true }));
await drain();
assert.equal(composers.length, beforeStyle);
assert.match(element('publishing-action-error').textContent, /Publication changed/);
// Native application captures the real current publication token before waiting.
const submitSelection = (id = 'publishing-style-selection') => {
    const event = new Event('submit', { cancelable: true });
    Object.defineProperty(event, 'submitter', { value: { id } });
    element('publishing-style-form').dispatchEvent(event);
};
let token = ['1', '2', '1', '3', '4', '5', '6', '7', '8', '9'];
panelPorts.upToDate = () => true;
panelPorts.frame.contentWindow.litrynPreview = {
    selectionState: () => ({ nativeSelection: null }),
    publication: '4',
    observe: () => ({ input: {} }),
    commandSelection: () => token,
};
element('publishing-style').value = 'caption';
selectGate = deferred();
submitSelection();
assert.deepEqual(composers.at(-1), [
    { kind: 'text-style', style: 'caption', target: [...token] },
    '1',
    '1',
]);
token[8] = '99';
assert.equal(composers.at(-1)[0].target[8], '8', 'captured token is not borrowed mutable state');
// A refused outline read holds the query turn, so it waits for the next revision.
await drain();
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
selectGate.reject(Error('selection retired'));
await drain();
await refresh();
assert.match(element('publishing-action-error').textContent, /selection retired/);
const beforeRange = composers.length;
token[8] = token[9];
element('publishing-style').value = 'caption';
submitSelection();
await drain();
assert.equal(composers.length, beforeRange);
assert.match(element('publishing-action-error').textContent, /select current native/);
token[8] = '8';
selectGate = deferred();
element('publishing-style').value = 'caption';
submitSelection('publishing-style-paragraph');
assert.deepEqual(composers.at(-1), [
    { kind: 'paragraph-style', style: 'caption', target: [...token] },
    '1',
    '1',
]);
selectGate.reject(Error('Select one whole authored paragraph'));
await drain();
await refresh();
assert.match(element('publishing-action-error').textContent, /whole authored paragraph/);
panelPorts.upToDate = () => false;
delete panelPorts.frame.contentWindow.litrynPreview;
// Declaration fields capture exact points and never borrow refreshed control values.
const declare = (inherit = false) => {
    const event = new Event('submit', { cancelable: true });
    Object.defineProperty(event, 'submitter', {
        value: { id: inherit ? 'publishing-declaration-inherit' : 'publishing-declaration-apply' },
    });
    element('publishing-declaration-form').dispatchEvent(event);
};
element('publishing-declaration').value = 'caption';
element('publishing-declaration-field').value = 'leading';
element('publishing-declaration-length').value = '18';
selectGate = deferred();
declare();
assert.deepEqual(composers.at(-1), [
    {
        kind: 'style-paragraph',
        style: 'caption',
        field: 'leading',
        inherit: false,
        value: { numerator: '1', denominator: '4' },
    },
    '1',
    '1',
]);
element('publishing-declaration-length').value = '22';
selectGate.reject(Error('declaration superseded'));
await drain();
await refresh();
assert.equal(element('publishing-declaration-length').value, '22');
assert.match(element('publishing-action-error').textContent, /declaration superseded/);
selectGate = deferred();
declare(true);
assert.deepEqual(composers.at(-1)[0], {
    kind: 'style-paragraph',
    style: 'caption',
    field: 'leading',
    inherit: true,
});
selectGate.resolve();
await drain();
element('publishing-declaration-field').value = 'composer';
element('publishing-declaration-composer').value = 'line';
selectGate = deferred();
declare();
assert.deepEqual(composers.at(-1)[0], {
    kind: 'style-paragraph',
    style: 'caption',
    field: 'composer',
    inherit: false,
    composer: 'line',
});
selectGate.resolve();
await drain();
for (const value of ['none', 'column', 'frame', 'page']) {
    element('publishing-declaration-field').value = 'break-before';
    element('publishing-declaration-break').value = value;
    selectGate = deferred();
    declare();
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'style-paragraph',
        style: 'caption',
        field: 'break-before',
        inherit: false,
        breakBefore: value,
    });
    element('publishing-declaration-break').value = 'changed';
    selectGate.resolve();
    await drain();
    selectGate = deferred();
    declare(true);
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'style-paragraph',
        style: 'caption',
        field: 'break-before',
        inherit: true,
    });
    selectGate.resolve();
    await drain();
}
for (const [field, property, value] of [
    ['keep-with-next', 'keepWithNext', true],
    ['orphans', 'count', 2],
    ['widows', 'count', 8],
]) {
    element('publishing-declaration-field').value = field;
    element('publishing-declaration-boolean').checked = true;
    element('publishing-declaration-number').value = String(value);
    selectGate = deferred();
    declare();
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'style-paragraph',
        style: 'caption',
        field,
        inherit: false,
        [property]: value,
    });
    element('publishing-declaration-boolean').checked = false;
    element('publishing-declaration-number').value = '0';
    selectGate.resolve();
    await drain();
    selectGate = deferred();
    declare(true);
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'style-paragraph',
        style: 'caption',
        field,
        inherit: true,
    });
    selectGate.resolve();
    await drain();
}
for (const value of ['9', '-1', '1.5', '2pt']) {
    element('publishing-declaration-field').value = 'widows';
    element('publishing-declaration-number').value = value;
    const before = composers.length;
    declare();
    await drain();
    assert.equal(composers.length, before);
    assert.match(element('publishing-action-error').textContent, /0 to 8/);
}
for (const [alignment, value] of [
    ['start', 0],
    ['justify', 1],
]) {
    element('publishing-declaration-field').value = 'composition-align';
    element('publishing-declaration-alignment').value = alignment;
    selectGate = deferred();
    declare();
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'style-composition',
        style: 'caption',
        field: 'align',
        inherit: false,
        value,
    });
    element('publishing-declaration-alignment').value = 'changed';
    selectGate.resolve();
    await drain();
    selectGate = deferred();
    declare(true);
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'style-composition',
        style: 'caption',
        field: 'align',
        inherit: true,
    });
    selectGate.resolve();
    await drain();
}
element('publishing-declaration-field').value = 'space-before';
element('publishing-declaration-length').value = '0';
selectGate = deferred();
declare();
assert.deepEqual(composers.at(-1)[0].value, { numerator: '0', denominator: '1' });
selectGate.resolve();
await drain();
element('publishing-declaration-field').value = 'leading';
for (const bad of ['0', '-1', '1/0', '1em', '18446744073709551615/18446744073709551614']) {
    const before = composers.length;
    element('publishing-declaration-length').value = bad;
    declare();
    await drain();
    assert.equal(composers.length, before);
    assert(element('publishing-action-error').textContent);
}
for (const refusal of ['sourceComposition', 'continuation']) {
    const before = composers.length;
    element('publishing-declaration-length').value = '18';
    if (refusal === 'sourceComposition') panelPorts.sourceComposition = true;
    else panelPorts.continuation.active = true;
    declare();
    await drain();
    assert.equal(composers.length, before);
    assert.match(element('publishing-action-error').textContent, /Finish composition/);
    panelPorts.sourceComposition = false;
    panelPorts.continuation.active = false;
}
// A newer explicit attempt owns feedback even if a preceding one completes late.
selectGate = deferred();
declare();
const oldDeclaration = selectGate;
selectGate = deferred();
declare();
selectGate.resolve();
await drain();
oldDeclaration.reject(Error('obsolete declaration'));
await drain();
assert.equal(element('publishing-action-error').textContent, '');
for (const [field, extra, expected] of [
    ['font-size', {}, { value: { numerator: '1', denominator: '4' } }],
    ['font-family', { text: 'Tinos' }, { text: 'Tinos' }],
    ['language', { text: 'en' }, { text: 'en' }],
    ['font-weight', { boolean: true }, { boolean: true }],
    ['italic', { boolean: false }, { boolean: false }],
]) {
    element('publishing-declaration-field').value = field;
    element('publishing-declaration-length').value = '18';
    element('publishing-declaration-text').value = extra.text ?? '';
    element('publishing-declaration-boolean').checked = extra.boolean ?? false;
    selectGate = deferred();
    declare();
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'style-property',
        style: 'caption',
        field,
        inherit: false,
        ...expected,
    });
    element('publishing-declaration-text').value = 'changed';
    selectGate.resolve();
    await drain();
    selectGate = deferred();
    declare(true);
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'style-property',
        style: 'caption',
        field,
        inherit: true,
    });
    selectGate.resolve();
    await drain();
}
// Each range part is entered in its source units and travels as its exact source value.
for (const [field, entered] of [
    ['hyphenate', ''],
    ['word-spacing.min', '80'],
    ['word-spacing.max', '133'],
    ['letter-spacing.min', '-0.4'],
    ['letter-spacing.max', '0.8'],
    ['glyph-scaling.min', '99.9999'],
    ['glyph-scaling.max', '101'],
    ['protrusion', ''],
]) {
    const toggle = ['hyphenate', 'protrusion'].includes(field);
    element('publishing-declaration-field').value = `composition-${field}`;
    element('publishing-declaration-boolean').checked = true;
    element('publishing-declaration-number').value = entered;
    selectGate = deferred();
    declare();
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'style-composition',
        style: 'caption',
        field,
        inherit: false,
        value: toggle ? 1 : `${entered}%`,
    });
    element('publishing-declaration-number').value = '30';
    selectGate.resolve();
    await drain();
    selectGate = deferred();
    declare(true);
    assert.deepEqual(composers.at(-1)[0], {
        kind: 'style-composition',
        style: 'caption',
        field,
        inherit: true,
    });
    selectGate.resolve();
    await drain();
}
// Outside a part's range, or finer than its unit, refuses before dispatch.
for (const [field, bad] of [
    ['glyph-scaling.max', '102.5'],
    ['glyph-scaling.max', '100.00001'],
    ['glyph-scaling.min', '97'],
    ['glyph-scaling.min', ''],
    ['letter-spacing.min', '5.01'],
    ['letter-spacing.min', '-0.001'],
    ['letter-spacing.max', '-6'],
    ['letter-spacing.desired', '0.001'],
    ['word-spacing.desired', '201'],
    ['word-spacing.min', '1.5'],
    ['word-spacing.min', '49'],
    ['word-spacing.max', '201'],
    ['word-spacing.max', '1e2'],
]) {
    element('publishing-declaration-field').value = `composition-${field}`;
    element('publishing-declaration-number').value = bad;
    const before = composers.length;
    declare();
    await drain();
    assert.equal(composers.length, before);
    assert.match(element('publishing-action-error').textContent, /percentage/);
}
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
    },
    '1',
    '1',
]);
element('publishing-x').value = '9';
selectGate.reject(Error('frame source superseded'));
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

const { createPublishingCanvas, frameDisplacement } = await load('publishing_canvas');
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
assert.throws(() => frameDisplacement(canvasFrame, -22, 0, false), /nonnegative/);
assert.throws(() => frameDisplacement(canvasFrame, -128, 0, true), /positive/);
assert.deepEqual(
    canvasFrame.lengths[0],
    exact(1, 3),
    'pointer intent never mutates the native graph',
);
// Small DOM/event adapter executes the real gesture owner. Real trusted input,
// SVG transforms and focus remain independently exercised in the browser suite.
class SvgElement {
    constructor(name) {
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
        const l = this.listeners.get(name);
        if (l && !l.signal?.aborted)
            l.fn({
                isTrusted: true,
                button: 0,
                pointerId: 7,
                clientX: 1,
                clientY: 1,
                target: this,
                preventDefault() {},
                stopImmediatePropagation() {},
                ...props,
            });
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
const canvas = createPublishingCanvas({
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
canvas.sync(null);
assert.equal(svg.children.length, 0);
assert.match(feedback, /cancelled/);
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
    const owner = createPublishingCanvas({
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
await control('a query started by a press keeps the handle, a moved gesture cancels', () => {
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
    const reports = [];
    let live = c;
    const owner = createPublishingCanvas({
        context: () => live,
        select() {},
        report: (message) => reports.push(message),
        change: async () => {},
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
    layer.event('pointerdown', { pointerId: 2 });
    layer.event('pointermove', { pointerId: 2, clientX: 1.125 });
    live = null;
    owner.sync(null, true);
    assert.match(reports.at(-1), /gesture cancelled/);
});
await control('a press on a handle standing without a current graph waits for it', async () => {
    const page = new SvgElement('svg'),
        doc = {
            addEventListener() {},
            querySelectorAll: () => [page],
            createElementNS: (_, name) => new SvgElement(name),
        };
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
    const owner = createPublishingCanvas({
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
    layer.event('pointerup', { pointerId: 4 });
    assert.equal(changes.length, 1);
    assert.deepEqual(changes[0].i.values, { x: exact(11, 24), y: exact(1) });
    assert.equal(changes[0].c, live, 'committed against the graph it was taken in');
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
    assert.match(reports.at(-1), /not in the current publication/);
    // A press the graph never comes for, or that another tool supersedes, says so.
    live = null;
    owner.sync(null, true);
    page.children[0].event('pointerdown', { pointerId: 6 });
    live = { ...at('6'), tool: 'rectangle' };
    owner.sync(live);
    assert.match(reports.at(-1), /tool changed/);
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
    const owner = createPublishingCanvas({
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
assert.match(element('publishing-capacity').textContent, /1 overset.*current native/);
assert.match(element('publishing-story-status').children[0].children[0].textContent, /overset/);
panelPorts.upToDate = () => false;
panel.refreshPublishing();
await drain();
assert.match(element('publishing-capacity').textContent, /composition incomplete or unavailable/);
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
assert.match(element('publishing-capacity').textContent, /0 overset.*current native/);
element('publishing-story-status').children[1].children[1].dispatchEvent(new Event('click'));
assert.equal(
    element('publishing-story').value,
    'b',
    'capacity result navigates real existing story controls',
);
console.log(
    'PASS story capacity panel: current native overset, stale results unavailable, recovery and story controls',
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
selectGate.reject(Error('Source changed before page move'));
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
    assert.match(element('publishing-action-error').textContent, /composition|visual input/);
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
selectGate.reject(Error('Source changed during decorations action'));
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
    assert.match(element('publishing-action-error').textContent, /composition|visual input/);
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
    assert.match(last.children[0].textContent, /overset.*read-only repeated text/);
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
selectGate.reject(Error('Graphic source superseded'));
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
    assert.match(element('publishing-action-error').textContent, /composition|visual input/);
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

// A rectangle stroked by edge (LANGUAGE_12 §12): the Edge choice shows that edge, its controls
// write that edge, and the whole-stroke controls are off; Corner stays on, since an edge runs
// along a rounded corner's arc, and its Corners choice shows one corner's radius (protocol 126).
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
    // Its corners round with its edges (G44a: each edge's line runs along the arcs).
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
    selectGate.reject(Error('Source changed before the publication action.'));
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
    selectGate.reject(Error('New deletion refused'));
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
        assert.match(element('publishing-action-error').textContent, /composition|visual input/);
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

const { objectChange } = await load('publishing_canvas');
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
assert.throws(() => objectChange(imageObject, objectGraph, -256, 0, true), /positive/);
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
assert.throws(() => objectChange(lineObject, objectGraph, 128, -64, true), /distinct endpoints/);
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
assert.throws(() => objectChange(graphicObject, objectGraph, -192, 0, true), /positive/);
for (const delta of [NaN, Infinity, 0.25, 64000001])
    assert.throws(() => objectChange(imageObject, objectGraph, delta, 0, false), /range/);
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
    const owner = createPublishingCanvas({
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
    assert.match(error, /cancelled/);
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
    proofGate.reject(Error('Native blocked proof'));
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
        assert.match(element('publishing-proof-error').textContent, /pending input/);
    }
    panelPorts.sourceComposition = false;
    panelPorts.continuation.active = false;
    panelPorts.frame.contentWindow.litrynPreview.observe = () => ({ input: {} });
    console.log(
        'PASS proof owners: current identity, stale completion, source/preedit/continuation refusal, failure cleanup, navigable preflight, independent persistent feedback, captured page and exact download',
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
    let feedback = '';
    const owner = createPublishingCanvas({
        context: () => current,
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
    events.get('keydown').fn({ key: 'Escape' });
    surface.event('pointerup');
    assert.equal(creations.length, 1);
    assert.match(feedback, /cancelled/);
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
    owner.sync(null);
    assert.equal(page.children.length, 0);
}
console.log(
    'PASS direct draw owner: one atomic intention, exact grid, Escape, duplicate release, tool/source retirement',
);

// Every document is a publication: its tools open once per document and query the
// graph; any nonzero graph outcome is a source-located refusal of the whole graph.
{
    let queries = 0;
    const gate = deferred();
    const refusedPorts = {
        ...panelPorts,
        current: state('31', '1'),
        queryPublishing: () => {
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
    assert.match(element('publishing-summary').textContent, /refused/);
    assert.match(
        element('publishing-query-error').textContent,
        /missing reference\) at source byte 12/,
    );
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
        // Bleed and slug by edge (protocol 116): top, right, bottom, left.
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
        queryPublishing: () => flowGate.promise,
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
    // Generated pages are labelled by flow occurrence and offer Edit pages.
    const items = element('page-list').children;
    assert.equal(items.length, 4);
    const generated = items[2].children[0];
    assert.equal(generated.dataset.generated, 'true');
    assert.equal(generated.children.at(-1).textContent, 'body · 2');
    assert.equal(items[2].children[1].textContent, 'Edit pages');
    assert.equal(items[0].children.length, 1, 'a declared page has no flow action');
    assert.equal(items[0].children[0].dataset.generated, undefined);
    // Continuation failures are visible in the inspector.
    assert.match(
        element('publishing-flow').textContent,
        /on paginate body at the most pages a page number can count/,
    );
    // Edit pages changes one property of every occurrence.
    element('publishing-flow-choice').value = 'body';
    element('publishing-flow-field').value = 'columns';
    element('publishing-flow-columns').value = '2';
    element('publishing-flow-form').dispatchEvent(new Event('submit', { cancelable: true }));
    await drain();
    assert.deepEqual(changes.at(-1)[0], {
        kind: 'flow-set',
        flow: 'body',
        field: 'columns',
        columns: 2,
    });
    element('publishing-flow-field').value = 'margin.left';
    element('publishing-flow-length').value = '1.25';
    element('publishing-flow-form').dispatchEvent(new Event('submit', { cancelable: true }));
    await drain();
    assert.deepEqual(changes.at(-1)[0], {
        kind: 'flow-set',
        flow: 'body',
        field: 'margin.left',
        value: { numerator: '5', denominator: '4' },
    });
    assert.equal(changes.length, 2);
    console.log('PASS flow panel: generated labels, flow units, flow edits and visible limit');
}
