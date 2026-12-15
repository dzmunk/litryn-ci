import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import fs from 'node:fs';
import vm from 'node:vm';
import { loadPublication, publicationLimit } from '../apps/editor/src/publication.ts';
const url = 'http://127.0.0.1:1/token/artifact/2/3/index.html',
    identity = { document: '2', revision: '7', publication: '3' };
let cancelled = 0;
function response(bytes, changes = {}, chunks = [bytes]) {
    const headers = {
        'X-Litryn-Document': '2',
        'X-Litryn-Revision': '7',
        'X-Litryn-Publication': '3',
        'X-Litryn-Artifact-Length': String(bytes.length),
        'X-Litryn-Artifact-Sha256': createHash('sha256').update(bytes).digest('hex'),
        ...changes,
    };
    const r = new Response(
        new ReadableStream({
            start(c) {
                for (const chunk of chunks) c.enqueue(chunk);
                c.close();
            },
            cancel() {
                cancelled++;
            },
        }),
        { headers },
    );
    Object.defineProperty(r, 'url', { value: url });
    return r;
}
const bytes = new TextEncoder().encode('A genuine complete publication'),
    signal = new AbortController().signal;
const load = (r, s = signal) => loadPublication(url, identity, s, async () => r);
assert.equal(await load(response(bytes)), new TextDecoder().decode(bytes));
let observed = null;
await loadPublication(
    url,
    identity,
    signal,
    async () => response(bytes),
    (value) => {
        observed = value;
    },
);
assert.equal(observed.bytes, bytes.length);
for (const key of ['transferMs', 'verificationMs', 'textDecodeMs'])
    assert(Number.isFinite(observed[key]) && observed[key] >= 0);
for (const change of [
    { 'X-Litryn-Document': '9' },
    { 'X-Litryn-Revision': '8' },
    { 'X-Litryn-Publication': '4' },
    { 'X-Litryn-Artifact-Length': '0' },
    { 'X-Litryn-Artifact-Length': String(publicationLimit + 1) },
    { 'X-Litryn-Artifact-Length': 'NaN' },
    { 'X-Litryn-Artifact-Sha256': '0'.repeat(64) },
])
    await assert.rejects(load(response(bytes, change)));
await assert.rejects(load(response(bytes, {}, [bytes.subarray(1)])), /Truncated/);
await assert.rejects(load(response(bytes, {}, [bytes, bytes])), /length exceeded/);
await assert.rejects(load(response(bytes, {}, [new Uint8Array(), bytes])), /length exceeded/);
const invalid = new Uint8Array([255]);
await assert.rejects(load(response(invalid)), /encoded data/);
const controller = new AbortController();
controller.abort();
let called = false;
await assert.rejects(
    loadPublication(url, identity, controller.signal, async () => {
        called = true;
        return response(bytes);
    }),
);
assert(!called);
// Superseding an installation revokes adoption without aborting the finite
// transport. A true transport error/deadline remains an error.
const superseded = new AbortController();
let transport;
await assert.rejects(
    loadPublication(url, identity, superseded.signal, async (_url, options) => {
        transport = options.signal;
        superseded.abort();
        assert(!transport.aborted);
        return response(bytes);
    }),
    /abort/i,
);
assert(!transport.aborted);
await assert.rejects(
    loadPublication(url, identity, signal, async () => {
        throw Error('transport failed');
    }),
    /transport failed/,
);
// No artificial ceiling (DEVELOPMENT "No artificial limits"): a publication larger than the former 128 MiB allowance
// loads; only a length the representation cannot hold refuses (above).
{
    const size = 134217728 + 16;
    const b = new Uint8Array(size).fill(65);
    assert.equal((await load(response(b))).length, size);
}
assert(cancelled > 0, 'Refused envelopes cancel unread response storage');
console.log(
    'PASS complete publication identities, digest, truncation, aggregate boundary, UTF-8 and cancellation',
);
// The worker's independent unpacking must preserve complete and region bytes.

// The page reaches the editor through its own copy of the frame bridge (app/evaluated_preview.js
// `editorHost`), which asks first whether the page is still the one shown. That script is not type
// checked, so each call is made here: every argument the interface names reaches the editor.
{
    const body = (text, open) => {
        const start = text.indexOf(open);
        assert(start >= 0 && text.indexOf(open, start + 1) < 0, `one ${open}`);
        let at = start + open.length;
        for (let depth = 1; depth; ++at) depth += { '{': 1, '}': -1 }[text[at]] ?? 0;
        return text.slice(start + open.length, at - 1);
    };
    const bridge = fs.readFileSync('apps/editor/src/native_bridge.ts', 'utf8');
    const declared = new Map(
        [...body(bridge, 'litrynEditorFrame?: {').matchAll(/^ {12}(\w+): \(([^)]*)\) =>/gm)].map(
            ([, name, list]) => [name, list.match(/\w+\??: /g)?.length ?? 0],
        ),
    );
    const received = [];
    const raw = Object.fromEntries(
        [...declared.keys()].map((name) => [name, (...args) => void received.push(args)]),
    );
    const page = fs.readFileSync('app/evaluated_preview.js', 'utf8');
    const wrapped = new Function(
        'rawEditorHost',
        'associated',
        `return {${body(page, 'const editorHost = rawEditorHost\n        ? Object.freeze({')}}`,
    )(raw, () => true);
    for (const [name, call] of Object.entries(wrapped)) {
        assert(declared.get(name), `${name} is declared`);
        const args = Array.from({ length: declared.get(name) }, (_, i) => `argument ${i}`);
        received.length = 0;
        call(...args);
        assert.deepEqual(received, [args], `${name} passes every argument on`);
    }
    assert(wrapped.submit && wrapped.defer);
    console.log(`PASS the page passes every argument of ${Object.keys(wrapped).length} calls on`);
}

// The page view's asking (app/evaluated_preview.js `litrynView`): what the person does asks for the
// caret, and only a scroll of theirs after it ends that. A browser reports a scroll at its next
// frame, so one heard in the frame the asking began was made before it, or by it; and a frame that
// takes another's place, restored where the other stood, is the editor's move.
{
    const page = fs.readFileSync('app/evaluated_preview.js', 'utf8');
    const begin = page.indexOf('window.litrynView = (() => {');
    const end = page.indexOf('\n})();\n', begin);
    assert(begin >= 0 && end > begin, 'the page view');
    const view = (scrollY = 0) => {
        const listeners = new Map(),
            frames = [];
        const window = {
            scrollX: 0,
            scrollY,
            performance: { now: () => 0 },
            requestAnimationFrame: (callback) => frames.push(callback),
            addEventListener: (type, listener) =>
                listeners.set(type, [...(listeners.get(type) ?? []), listener]),
            litrynCaretKey: () => true,
        };
        window.window = window;
        vm.runInNewContext(page.slice(begin, end + 6), window);
        return {
            window,
            view: window.litrynView,
            scroll(y) {
                window.scrollY = y;
                for (const listener of listeners.get('scroll') ?? []) listener({});
            },
            frame: () => frames.splice(0).forEach((callback) => callback()),
        };
    };
    const shown = view();
    shown.view.act();
    shown.scroll(0);
    assert.equal(shown.view.left(), false, 'a scroll heard in the frame of the asking');
    shown.frame();
    shown.scroll(400);
    assert.equal(shown.view.left(), true, 'a scroll in a later frame ends the asking');
    shown.view.act();
    shown.frame();
    const next = view(400);
    next.view.follow(shown.view.state());
    next.scroll(400);
    assert.equal(next.view.left(), false, 'the frame that takes the place is where it was put');
    next.scroll(800);
    assert.equal(next.view.left(), true, 'and the person scrolling it ends the asking');
    console.log('PASS the page view asks once; only a scroll the person made after that ends it');
}
