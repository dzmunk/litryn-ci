import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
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
