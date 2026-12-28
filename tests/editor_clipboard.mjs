// Controlled promises execute the real visual input service and Cut dispatch.
import assert from 'node:assert/strict';
import { buildSync } from '../apps/editor/node_modules/esbuild/lib/main.js';
const built = buildSync({
    entryPoints: ['apps/editor/src/core/visual_input.ts'],
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
    // The app's stylesheets are the browser's; a module test bundles none.
    loader: { '.css': 'empty' },
});
const { createVisualInputService } = await import(
    'data:text/javascript;base64,' + Buffer.from(built.outputFiles[0].contents).toString('base64')
);
const deferred = () => {
    let resolve, reject;
    const promise = new Promise((r, j) => {
        resolve = r;
        reject = j;
    });
    return { promise, resolve, reject };
};
globalThis.window = new EventTarget();
globalThis.document = Object.assign(new EventTarget(), { hasFocus: () => true });
const writes = [],
    commands = [],
    messages = [],
    queries = [];
let writeGate,
    queryGate,
    target = ['1', '1', '1', '1', '1', '1', '1', '0', '0', '5'],
    input = false;
const preview = {
    isActive: () => true,
    commandSelection: () => target,
    // The range `target` names, by its stops and by its ends' places in the text.
    selectionState: () => {
        const [story, anchor, focus] = target.slice(7).map(Number);
        return {
            nativeSelection: { collapsed: false, target: story, anchor, focus },
            places: [anchor, focus].map((logical) => ({
                target: story,
                page: 0,
                logical,
                after: false,
            })),
        };
    },
    identity: { publication: '1' },
    observe: () => ({ input: { hasIntent: input } }),
    publication: 'token',
};
const win = { litrynPreview: preview };
const ports = {
    frame: { contentWindow: win },
    current: { document: '1', revision: '1', artifact: { generation: '1', publication: '1' } },
    upToDate: () => true,
    sourceComposition: false,
    querying: false,
    queryWaiters: [],
    pending: [],
    status() {},
    pump() {},
    message: (s) => messages.push(s),
    ask: async (route, body) => {
        queries.push({ route, body });
        return queryGate ? queryGate.promise : { status: 0, clipboard: 'Café\nText\u2029End' };
    },
    command: async (kind, body) => {
        commands.push({ kind, body });
        return { status: 0, committed: true, revision: '2' };
    },
};
Object.defineProperty(globalThis, 'navigator', {
    configurable: true,
    value: {
        clipboard: {
            writeText: async (text) => {
                writes.push(text);
                if (writeGate) await writeGate.promise;
            },
        },
    },
});
// The service's dependencies over the fake session, publication and source above.
const owner = createVisualInputService({
    session: {
        get current() {
            return ports.current;
        },
        busy: false,
        get querying() {
            return ports.querying;
        },
        typingRuns: 2,
        command: (kind, body) => ports.command(kind, body),
        giving: false,
        note() {},
        answered() {},
        give: (run, turn) => turn(run),
        waitSlot: async () => {},
        ask: async (run) => {
            ports.querying = true;
            try {
                return await run();
            } finally {
                ports.querying = false;
            }
        },
    },
    publication: { frame: ports.frame, adoptingFrame: false, upToDate: () => ports.upToDate() },
    source: {
        ready: true,
        get composing() {
            return ports.sourceComposition;
        },
        selection: () => ({ from: 0, to: 0 }),
    },
    onPage: () => true,
    rest: { typed() {}, typing: false, onRest: () => () => {} },
    takePage() {},
    moved() {},
    shortcut: () => false,
    history() {},
    ask: (route, body) => ports.ask(route, body),
    showFormats() {},
    message: (text) => ports.message(text),
    status() {},
});
owner.watchInput();
// Resolves once the copy under way has reached its clipboard write.
const writing = async () => {
    const before = writes.length;
    for (let i = 0; i < 100 && writes.length === before; i++) await Promise.resolve();
    assert(writes.length > before, 'the copy reaches its clipboard write');
};
const copy = (cut = false) => window.litrynEditorFrame.clipboard(win, cut);
await copy();
assert.deepEqual(writes, ['Café\vText\nEnd'], 'a line break within a paragraph, and its end');
assert.equal(commands.length, 0);
assert.equal(queries[0].route, 'extract-text');
writeGate = deferred();
let operation = copy(true);
await writing();
writeGate.reject(Error('permission denied'));
await operation;
assert.equal(commands.length, 0);
assert.match(messages.at(-1), /did not let/);
writeGate = null;
queryGate = deferred();
operation = copy(true);
target = [...target.slice(0, 9), '6'];
queryGate.resolve({ status: 0, clipboard: 'old' });
await operation;
assert.equal(commands.length, 0);
assert(!writes.includes('old'));
assert.match(messages.at(-1), /selection changed/);
assert(!ports.querying);
queryGate = null;
writeGate = deferred();
operation = copy(true);
await writing();
target = [...target.slice(0, 9), '7'];
writeGate.resolve();
await operation;
assert.equal(commands.length, 0);
assert.match(messages.at(-1), /copied but not cut/);
writeGate = null;
await copy(true);
assert.deepEqual(commands, [{ kind: 'visual', body: { target, action: 0, text: '' } }]);
owner.continuation.finish();
for (const kind of ['source', 'native']) {
    ports.sourceComposition = kind === 'source';
    input = kind === 'native';
    const count = queries.length;
    await copy();
    assert.equal(queries.length, count);
    assert.match(messages.at(-1), /still updating/);
    owner.continuation.finish();
}
ports.sourceComposition = false;
input = false;
// Pressed on the page behind typed input, it waits its turn; that input not landing, it is not
// made, and that is said.
{
    const count = queries.length;
    document.activeElement = ports.frame;
    owner.continuation.begin('1', '1');
    operation = copy();
    owner.interrupt('cancelled');
    await operation;
    document.activeElement = null;
    assert.equal(queries.length, count);
    assert.match(messages.at(-1), /was not done/);
}
// Old-document clipboard completion cannot release a new operation or write its feedback.
writeGate = deferred();
const oldGate = writeGate;
operation = copy();
await writing();
ports.current = { ...ports.current, document: '2' };
target = ['2', ...target.slice(1)];
writeGate = deferred();
const fresh = copy();
await writing();
const notice = messages.length;
oldGate.resolve();
await operation;
assert.equal(messages.length, notice);
const count = queries.length;
await copy();
assert.equal(queries.length, count, 'new document still owns its pending clipboard write');
writeGate.resolve();
await fresh;
assert.match(messages.at(-1), /Copied/);
console.log(
    'PASS native clipboard owner: exact extraction, read-only Copy, checked Cut, denial, selection/document changes, pending input and old-completion isolation',
);

// What the page's field hands over while an edit lands (EDITOR_APP "One keyboard owner"),
// through the bridge: the browser counterpart supplies real trusted gestures at a held reply.
const bridge = window.litrynEditorFrame,
    q = owner.continuation;
assert(q.begin('2', '1'));
assert(q.append('a'));
const beforeCommands = commands.length;
assert(bridge.continuing(win), 'the page asks whether the continuation holds its input');
bridge.pending(win, 'paste', { text: 'é\n\\strong{x}\u2029b\n', source: '\\strong{é}' });
assert(q.active);
assert.equal(commands.length, beforeCommands, 'capture does not use stale geometry or dispatch');
bridge.pending(win, 'text', 'next');
assert.equal(q.pending, 3, 'independent trusted typing follows paste');
assert.deepEqual(q.takeCommand(), { text: 'a', action: 0 });
assert.deepEqual(q.takeCommand(), {
    text: 'é\n\\strong{x}\u2029b\n',
    action: 0,
    paste: true,
    source: '\\strong{é}',
});
assert.deepEqual(q.takeCommand(), { text: 'next', action: 0 });
q.finish();
// Another window (a retired frame's) hands nothing over.
assert(q.begin('2', '1'));
bridge.pending({}, 'text', 'stale');
assert.equal(q.pending, 0);
q.finish();
for (const variant of ['document', 'composition', 'invalid']) {
    assert(q.begin('2', '1'));
    assert(q.append('retained'));
    if (variant === 'document') ports.current = { ...ports.current, document: '3' };
    ports.sourceComposition = variant === 'composition';
    bridge.pending(win, 'paste', { text: variant === 'invalid' ? '\0' : 'refused', source: '' });
    assert(!q.active);
    assert.equal(q.recovery, 'retained');
    assert.equal(commands.length, beforeCommands);
    assert.match(messages.at(-1), /not pasted/);
    q.recovery = '';
    ports.current = { ...ports.current, document: '2' };
    ports.sourceComposition = false;
}
// Escape ends the continuation, its input kept.
assert(q.begin('2', '1'));
assert(q.append('safe'));
bridge.pending(win, 'cancel');
assert(!q.active);
assert.equal(q.recovery, 'safe');
q.recovery = '';
console.log(
    'PASS real continuation input owner: the page hands typed text and a bounded paste over the bridge; no stale dispatch, another window, document or source composition refuses with earlier input retained; Escape ends it',
);
