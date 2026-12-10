// Controlled promises execute the real visual input owner and Cut dispatch.
import assert from 'node:assert/strict';
import { buildSync } from '../apps/editor/node_modules/esbuild/lib/main.js';
const built = buildSync({
    entryPoints: ['apps/editor/src/visual_input.ts'],
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
});
const { createVisualInput } = await import(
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
class Element extends EventTarget {
    style = {};
    listeners = new Map();
    setAttribute() {}
    focus() {
        document.activeElement = this;
    }
    addEventListener(type, fn, options) {
        super.addEventListener(type, fn, options);
        const list = this.listeners.get(type) || [];
        list.push(fn);
        this.listeners.set(type, list);
    }
    emit(type, values = {}) {
        const event = {
            isTrusted: true,
            cancelable: true,
            preventDefault() {
                this.prevented = true;
            },
            ...values,
        };
        for (const fn of this.listeners.get(type) || []) fn(event);
        return event;
    }
}
globalThis.window = new EventTarget();
globalThis.document = Object.assign(new EventTarget(), {
    createElement: () => new Element(),
    body: { append() {} },
    hasFocus: () => true,
});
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
    post: async (route, body) => {
        queries.push({ route, body });
        return queryGate ? queryGate.promise : { status: 0, clipboard: 'Café\nText' };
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
const owner = createVisualInput(ports);
owner.installContinuationSink();
const copy = (cut = false) => window.litrynEditorFrame.clipboard(win, [...target], cut);
await copy();
assert.deepEqual(writes, ['Café\nText']);
assert.equal(commands.length, 0);
assert.equal(queries[0].route, 'extract-text');
writeGate = deferred();
let operation = copy(true);
await Promise.resolve();
await Promise.resolve();
writeGate.reject(Error('permission denied'));
await operation;
assert.equal(commands.length, 0);
assert.match(messages.at(-1), /permission denied/);
writeGate = null;
queryGate = deferred();
operation = copy(true);
target = [...target.slice(0, 9), '6'];
queryGate.resolve({ status: 0, clipboard: 'old' });
await operation;
assert.equal(commands.length, 0);
assert(!writes.includes('old'));
assert.match(messages.at(-1), /Selection changed/);
assert(!ports.querying);
queryGate = null;
writeGate = deferred();
operation = copy(true);
await Promise.resolve();
await Promise.resolve();
target = [...target.slice(0, 9), '7'];
writeGate.resolve();
await operation;
assert.equal(commands.length, 0);
assert.match(messages.at(-1), /selection changed before Cut/);
writeGate = null;
await copy(true);
assert.deepEqual(commands, [{ kind: 'visual', body: { target, action: 0, text: '' } }]);
owner.continuation.finish();
for (const kind of ['source', 'native', 'continuation']) {
    ports.sourceComposition = kind === 'source';
    input = kind === 'native';
    if (kind === 'continuation') owner.continuation.begin('1', '1');
    const count = queries.length;
    await copy();
    assert.equal(queries.length, count);
    assert.match(messages.at(-1), /finish pending input/);
    owner.continuation.finish();
}
ports.sourceComposition = false;
input = false;
// Old-document clipboard completion cannot release a new operation or write its feedback.
writeGate = deferred();
const oldGate = writeGate;
operation = copy();
await Promise.resolve();
await Promise.resolve();
ports.current = { ...ports.current, document: '2' };
target = ['2', ...target.slice(1)];
writeGate = deferred();
const fresh = copy();
await Promise.resolve();
await Promise.resolve();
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

// Run the actual sink handler with controlled event admission. The browser
// counterpart supplies real trusted clipboard gestures at a held reply boundary.
const sink = owner.continuationSink,
    q = owner.continuation;
assert(q.begin('2', '1'));
sink.focus();
assert(q.append('a'));
const beforeCommands = commands.length;
sink.emit('paste', {
    clipboardData: {
        getData: (type) => {
            assert.equal(type, 'text/plain');
            return 'é\r\n\\strong{x}\r';
        },
    },
});
assert(q.active);
assert.equal(commands.length, beforeCommands, 'capture does not use stale geometry or dispatch');
sink.emit('beforeinput', { inputType: 'insertFromPaste', data: 'duplicate', isComposing: false });
sink.emit('input');
assert.equal(q.pending, 2, 'trailing paste/default input is not another intention');
sink.emit('beforeinput', { inputType: 'insertText', data: 'next', isComposing: false });
assert.equal(q.pending, 3, 'independent trusted typing follows paste');
assert.deepEqual(q.takeCommand(), { text: 'a', action: 0 });
assert.deepEqual(q.takeCommand(), { text: 'é\n\\strong{x}\n', action: 0 });
assert.deepEqual(q.takeCommand(), { text: 'next', action: 0 });
q.finish();
for (const variant of ['untrusted', 'uncancelable']) {
    assert(q.begin('2', '1'));
    sink.focus();
    sink.emit('paste', {
        isTrusted: variant !== 'untrusted',
        cancelable: variant !== 'uncancelable',
        clipboardData: { getData: () => 'ignored' },
    });
    assert.equal(q.pending, 0);
    q.finish();
}
for (const variant of ['focus', 'document', 'composition', 'invalid', 'missing']) {
    assert(q.begin('2', '1'));
    sink.focus();
    assert(q.append('retained'));
    if (variant === 'focus') document.activeElement = null;
    if (variant === 'document') ports.current = { ...ports.current, document: '3' };
    ports.sourceComposition = variant === 'composition';
    sink.emit('paste', {
        clipboardData:
            variant === 'missing'
                ? null
                : { getData: () => (variant === 'invalid' ? '\0' : 'refused') },
    });
    assert(!q.active);
    assert.equal(q.recovery, 'retained');
    assert.equal(commands.length, beforeCommands);
    assert.match(messages.at(-1), /Paste refused/);
    q.recovery = '';
    ports.current = { ...ports.current, document: '2' };
    ports.sourceComposition = false;
}
for (const kind of ['cut', 'copy', 'drop', 'compositionstart']) {
    assert(q.begin('2', '1'));
    sink.focus();
    assert(q.append('safe'));
    sink.emit(kind);
    assert(!q.active);
    assert.equal(q.recovery, 'safe');
    q.recovery = '';
}
console.log(
    'PASS real continuation paste owner: trusted bounded normalization, no stale dispatch, source/document/focus refusal, retained earlier input and unchanged Cut/Copy/composition cancellation',
);
