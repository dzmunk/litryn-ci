// Browser-free tests execute the actual UI owner with DOM and async port adapters.
// No copy of settings eligibility, query adoption or submission logic lives here.
import assert from 'node:assert/strict';
import { buildSync } from '../apps/editor/node_modules/esbuild/lib/main.js';
const bundle = buildSync({
    entryPoints: ['apps/editor/src/ui.ts'],
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
    loader: {
        '.litryn': 'text',
        '.png': 'base64',
        '.jpg': 'base64',
        '.tif': 'base64',
        '.icc': 'base64',
        '.pdf': 'base64',
        '.svg': 'base64',
        '.ttf': 'base64',
    },
});
const { createUi } = await import(
    'data:text/javascript;base64,' + Buffer.from(bundle.outputFiles[0].contents).toString('base64')
);
const deferred = () => {
    let resolve, reject;
    const promise = new Promise((r, j) => {
        resolve = r;
        reject = j;
    });
    return { promise, resolve, reject };
};
class Element extends EventTarget {
    constructor() {
        super();
        this.value = '';
        this.hidden = false;
        this.disabled = false;
        this.textContent = '';
        this.dataset = {};
        this.style = { setProperty() {} };
        this.options = [{}, {}];
        this.children = [];
    }
    get textContent() {
        return this.text || '';
    }
    set textContent(value) {
        this.text = value;
        this.writes = (this.writes || 0) + 1;
    }
    setAttribute() {}
    getAttribute() {
        return null;
    }
    append(...children) {
        this.children.push(...children);
    }
    replaceChildren() {
        this.children = [];
    }
    getBoundingClientRect() {
        return { bottom: 0 };
    }
    focus() {}
    querySelector() {
        return input;
    }
}
const elements = new Map();
const element = (id) => {
    if (!elements.has(id)) elements.set(id, new Element());
    return elements.get(id);
};
const preset = new Element();
preset.dataset.compositionPreset = '0';
const form = new Element(),
    input = element('composition-hyphenation');
form.dataset.setting = 'hyphenate';
globalThis.document = {
    getElementById: element,
    querySelector: element,
    querySelectorAll(selector) {
        if (selector === '[data-composition-preset]') return [preset];
        if (selector === '#typography-panel form[data-setting]') return [form];
        if (selector === '.setting-error') return form.children;
        if (selector.startsWith('#typography-panel input')) return [input];
        return [];
    },
    createElement: () => new Element(),
    addEventListener() {},
    documentElement: new Element(),
    body: new Element(),
};
// This harness tests settings ownership; browser journeys exercise availability paint.
globalThis.MutationObserver = class {
    observe() {}
};
globalThis.window = { addEventListener() {}, setTimeout };
globalThis.innerHeight = 1000;
const state = {
    present: true,
    objective: 2,
    scoring: [10, 0],
    optimized: true,
    justify: true,
    hyphenation: true,
    language: { text: 'en-us' },
    wordSpacing: { min: '75%', desired: '100%', max: '150%' },
    glyphScaling: { min: '99%', desired: '100%', max: '101%' },
    letterSpacing: { min: '-0.4%', desired: '0%', max: '0.8%' },
    capabilities: 7,
    outcome: 0,
};
const snapshot = (revision = '1', publication = '1') => ({
    document: '1',
    revision,
    artifact: { publication },
    flow: { outcome: 'ready', failed: null, passes: 0, unplaced: 0 },
    preview: 'outdated',
    trusted: false,
    cursor: 0,
    steps: 0,
    projection: 'source',
    usage: { lineDetails: [] },
    fonts: [],
    policies: {},
    protocols: {},
    workerBuild: 'worker',
});
const calls = [];
let query,
    barrier = Promise.resolve();
const ports = {
    refreshPublishing() {},
    current: snapshot(),
    busy: false,
    querying: false,
    disconnected: false,
    pending: [],
    sourceComposition: false,
    continuation: { active: false, recoveryActions: [] },
    frame: { contentWindow: {} },
    renderSchedule: { pending: false },
    barrierWaiters: [],
    queryWaiters: [],
    upToDate: () => false,
    post: async () => query.promise,
    pump() {},
    dispatch() {},
    sourceBarrier: () => barrier,
    interruptContinuation() {},
    command: async (kind, payload) => {
        calls.push({ kind, payload });
        return { status: 0 };
    },
};
const ui = createUi(ports),
    error = form.children[0];
// Suppress automatic follow-up queries in status; explicit queries still execute real code.
async function refresh(reply = state) {
    query = deferred();
    element('typography-panel').hidden = false;
    const done = ui.refreshTypography();
    element('typography-panel').hidden = true;
    query.resolve({ status: 0, composition: reply });
    await done;
}
const submit = () => form.dispatchEvent(new Event('submit', { cancelable: true }));
const drain = async () => {
    for (let i = 0; i < 8; i++) await Promise.resolve();
};
await refresh();
assert.equal(input.value, '1');
// A late query cannot overwrite a newer source revision. Layout/publication identity
// alone does not invalidate a source-only configuration query.
ui.typographyKey = '';
query = deferred();
element('typography-panel').hidden = false;
let pending = ui.refreshTypography();
element('typography-panel').hidden = true;
ports.current = snapshot('2', '2');
query.resolve({ status: 0, composition: { ...state, hyphenation: false } });
await pending;
assert.equal(ui.typographyKey, '');
assert.equal(input.value, '1');
await refresh();
ui.typographyKey = '';
query = deferred();
element('typography-panel').hidden = false;
pending = ui.refreshTypography();
element('typography-panel').hidden = true;
ports.current = snapshot('2', '3');
query.resolve({ status: 0, composition: state });
await pending;
assert.equal(
    ui.typographyKey,
    '1:2',
    'Publication replacement does not grant or invalidate source configuration authority',
);
// Submit captures the value before awaiting; subsequent DOM refresh cannot change it.
let gate = deferred();
barrier = gate.promise;
input.value = '0';
submit();
input.value = '1';
gate.resolve();
await drain();
assert.deepEqual(calls, [{ kind: 'composition', payload: { field: 'hyphenate', value: 0 } }]);
// Composition and continuation preserve their existing explicit refusal.
for (const flag of ['sourceComposition', 'continuation']) {
    if (flag === 'continuation') ports.continuation.active = true;
    else ports.sourceComposition = true;
    submit();
    await drain();
    assert.equal(calls.length, 1);
    assert.match(error.textContent, /pending input/);
    assert.equal(error.hidden, false);
    ports.sourceComposition = false;
    ports.continuation.active = false;
}
// Native preedit arising after the barrier also refuses without a command.
await refresh();
barrier = Promise.resolve();
ports.frame.contentWindow.litrynPreview = {
    observe: () => ({ input: { hasIntent: true } }),
    selectionState: () => null,
};
submit();
await drain();
assert.equal(calls.length, 1);
assert.match(error.textContent, /document composition/);
assert.equal(error.hidden, false);
ports.frame.contentWindow = {};
// An accepted source change overtakes the awaiting settings operation; refusal must
// survive the subsequent successful query (the historical missing diagnostic).
await refresh();
gate = deferred();
barrier = gate.promise;
input.value = '0';
submit();
ports.current = snapshot('3', '4');
gate.resolve();
await drain();
assert.equal(calls.length, 1);
assert.match(error.textContent, /Settings changed/);
assert.equal(error.hidden, false);
await refresh();
assert.match(error.textContent, /Settings changed/, 'Query must not erase an action refusal');
assert.equal(error.hidden, false);
// Only a subsequent user submission acknowledges the per-form refusal.
barrier = Promise.resolve();
input.value = '0';
submit();
await drain();
assert.equal(error.textContent, '');
assert.equal(error.hidden, true);
assert.equal(calls.length, 2);
console.log(
    'PASS settings owner: late query identity, publication independence, captured value, overtaking source, composition/continuation refusal and persistent action result',
);

// Presets use the real handler and barrier. A late successful query owns only its
// configuration status; it cannot acknowledge the refused preset action.
await refresh();
gate = deferred();
barrier = gate.promise;
const presetCalls = calls.length;
preset.dispatchEvent(new Event('click'));
ports.current = snapshot('4', '5');
gate.resolve();
await drain();
const panelResult = () => elements.get('typography-action-error') || element('typography-error');
assert.match(panelResult().textContent, /Settings changed/);
assert.equal(calls.length, presetCalls);
await refresh();
assert.match(
    panelResult().textContent,
    /Settings changed/,
    'Query must not erase a preset action refusal',
);
console.log('PASS preset refusal survives native query completion');

// Each channel owns its own result; routine queries never reannounce an unchanged action.
const panel = panelResult(),
    originalRefusal = panel.textContent,
    writes = panel.writes;
ui.typographyKey = '';
await refresh({ ...state, outcome: 7 });
assert.match(element('typography-error').textContent, /refusal \(7\)/);
assert.equal(panel.textContent, originalRefusal);
assert.equal(panel.writes, writes);
ports.sourceComposition = true;
preset.dispatchEvent(new Event('click'));
await drain();
assert.match(panel.textContent, /Finish or cancel composition/);
assert.match(element('typography-error').textContent, /refusal \(7\)/);
ports.sourceComposition = false;
barrier = Promise.resolve();
preset.dispatchEvent(new Event('click'));
await drain();
assert.equal(panel.textContent, '');
assert.equal(calls.length, presetCalls + 1);
assert.match(
    element('typography-error').textContent,
    /refusal \(7\)/,
    'Action success cannot hide native configuration error',
);
await refresh();
assert.equal(element('typography-error').textContent, '');
ports.continuation.active = true;
preset.dispatchEvent(new Event('click'));
await drain();
ports.continuation.active = false;
const continuationRefusal = panel.textContent;
assert.match(continuationRefusal, /Finish or cancel composition/);
ui.typographyKey = '';
query = deferred();
element('typography-panel').hidden = false;
pending = ui.refreshTypography();
element('typography-panel').hidden = true;
query.reject(Error('controlled query failure'));
await pending;
assert.match(element('typography-error').textContent, /controlled query failure/);
assert.equal(panel.textContent, continuationRefusal);
ui.typographyKey = '';
await refresh();
assert.equal(element('typography-error').textContent, '');
assert.equal(panel.textContent, continuationRefusal);
// Actual close/open and source-reveal handlers use the same UI-owned action result.
const actionBundle = buildSync({
    entryPoints: ['apps/editor/src/actions.ts'],
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
});
const { createActions } = await import(
    'data:text/javascript;base64,' +
        Buffer.from(actionBundle.outputFiles[0].contents).toString('base64')
);
Object.defineProperties(ports, Object.getOwnPropertyDescriptors(ui));
ports.view = { focus() {}, dispatch() {} };
const { dispatch } = createActions(ports);
await dispatch('typography');
await dispatch('typography');
ports.current = { ...ports.current, artifact: { publication: 'new-publication' } };
ui.status();
assert.equal(
    panel.textContent,
    continuationRefusal,
    'Close/open and publication status preserve action result',
);
ports.sourceBarrier = async () => {
    throw Error('source reveal refused');
};
await dispatch('typography-source');
assert.match(panel.textContent, /source reveal refused/);
ui.typographyKey = '';
await refresh();
assert.match(panel.textContent, /source reveal refused/);
// The captured panel pointer guard is production code, not a synthetic state machine.
ports.frame.contentWindow.litrynPreview = {
    observe: () => ({ input: { hasIntent: true } }),
    selectionState: () => null,
};
const pointer = new Event('pointerdown', { cancelable: true });
element('typography-panel').dispatchEvent(pointer);
assert(pointer.defaultPrevented);
assert.match(panel.textContent, /document composition/);
ui.typographyKey = '';
await refresh();
assert.match(panel.textContent, /document composition/);
ports.frame.contentWindow = {};
// Old-document and superseded-attempt completion cannot overwrite a newer refusal.
ports.sourceBarrier = () => barrier;
barrier = Promise.resolve();
let commandGate = deferred();
ports.command = () => commandGate.promise;
preset.dispatchEvent(new Event('click'));
await drain();
ports.sourceComposition = true;
preset.dispatchEvent(new Event('click'));
await drain();
ports.sourceComposition = false;
const latest = panel.textContent;
commandGate.resolve({ status: 9 });
await drain();
assert.equal(panel.textContent, latest, 'Superseded attempt cannot overwrite new refusal');
commandGate = deferred();
preset.dispatchEvent(new Event('click'));
await drain();
ports.current = { ...snapshot(), document: '2' };
ui.status();
assert.equal(panel.textContent, '');
ports.sourceComposition = true;
preset.dispatchEvent(new Event('click'));
await drain();
ports.sourceComposition = false;
commandGate.resolve({ status: 9 });
await drain();
assert.match(
    panel.textContent,
    /Finish or cancel composition/,
    'Old-document command completion cannot leak refusal',
);
// Document changes also retire pending barrier failures and query exceptions.
gate = deferred();
barrier = gate.promise;
preset.dispatchEvent(new Event('click'));
ports.current = { ...snapshot(), document: '3' };
ui.status();
gate.resolve();
await drain();
assert.equal(panel.textContent, '');
ui.typographyKey = '';
query = deferred();
element('typography-panel').hidden = false;
pending = ui.refreshTypography();
element('typography-panel').hidden = true;
ports.current = { ...snapshot(), document: '4' };
ui.status();
query.reject(Error('old document query'));
await pending;
assert.equal(element('typography-error').textContent, '');
assert.equal(panel.textContent, '');
// A late source-reveal failure is guarded by the same document/attempt token.
gate = deferred();
ports.sourceBarrier = () => gate.promise;
pending = dispatch('typography-source');
ports.current = { ...snapshot(), document: '5' };
ui.status();
gate.reject(Error('old source action'));
await pending;
assert.equal(panel.textContent, '');
console.log(
    'PASS panel action/query ownership, independent recovery, close/open, document replacement, late completion and accessible pointer refusal',
);
