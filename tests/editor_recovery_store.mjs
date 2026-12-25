// Browser-free tests of the actual coalescing owner; storage completion is controlled.
import assert from 'node:assert/strict';
import { buildSync } from '../apps/editor/node_modules/esbuild/lib/main.js';
// The store's writer, the records' checks and the local recovery service, as the app bundles them.
const bundle = buildSync({
    stdin: {
        contents: [
            "export { RecoveryWriter } from './core/recovery_store';",
            "export { checkedRecovery, sourceDigest } from './core/recovery_records';",
            "export { createRecoveryService } from './core/recovery';",
        ].join('\n'),
        resolveDir: 'apps/editor/src',
        loader: 'ts',
    },
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
});
const { RecoveryWriter, checkedRecovery, sourceDigest, createRecoveryService } = await import(
    'data:text/javascript;base64,' + Buffer.from(bundle.outputFiles[0].contents).toString('base64')
);
const writes = [],
    waiters = [],
    messages = [];
const store = {
    write(record, expected) {
        return new Promise((resolve, reject) => {
            const w = { record, expected, resolve, reject };
            writes.push(w);
            waiters.shift()?.(w);
        });
    },
};
const next = () => new Promise((resolve) => waiters.push(resolve));
const snapshot = (document, revision, text) => ({
    document,
    revision,
    name: 'Exact.litryn',
    source: Buffer.from(text).toString('base64'),
});
const writer = new RecoveryWriter(store, (m) => messages.push(m));
writer.observe(snapshot('1', '1', 'ignored'));
assert.equal(writes.length, 0);
writer.enable(true);
let ready = next();
writer.observe(snapshot('1', '1', '\ufeffOne\r\n'));
const first = await ready;
writer.observe(snapshot('1', '2', 'Two'));
writer.observe(snapshot('1', '3', 'Three'));
assert.equal(writes.length, 1);
ready = next();
first.resolve();
const latest = await ready;
assert.equal(Buffer.from(latest.record.bytes).toString(), 'Three');
assert.equal(latest.expected, first.record.token);
assert.equal(latest.record.generation, 2);
assert.equal(first.record.sha256, await sourceDigest(first.record.bytes));
// Replacement while the second write is held creates a different record, not a
// revision ordering comparison across native sessions.
writer.observe(snapshot('2', '1', 'Replacement'));
ready = next();
latest.resolve();
const replacement = await ready;
assert.notEqual(replacement.record.id, latest.record.id);
assert.equal(replacement.expected, null);
assert.equal(replacement.record.generation, 1);
writer.enable(false);
replacement.resolve();
await new Promise((resolve) => setImmediate(resolve));
assert(!messages.at(-1).startsWith('Recovery checkpoint'));
const other = new RecoveryWriter(store, () => {});
other.enable(true);
ready = next();
other.observe(snapshot('2', '1', 'Other tab'));
const tab = await ready;
assert.notEqual(tab.record.owner, replacement.record.owner);
assert.notEqual(tab.record.id, replacement.record.id);
tab.resolve();
await checkedRecovery({ id: tab.record.id, value: tab.record });
// A name of any length is kept whole, here 300 characters.
const named = `${'n'.repeat(293)}.litryn`;
assert.equal(
    (await checkedRecovery({ id: tab.record.id, value: { ...tab.record, name: named } })).name,
    named,
);
await assert.rejects(checkedRecovery({ id: tab.record.id, value: { ...tab.record, version: 99 } }));
await assert.rejects(
    checkedRecovery({ id: tab.record.id, value: { ...tab.record, bytes: new Uint8Array([0]) } }),
);
writer.enable(true);
ready = next();
writer.observe(snapshot('2', '2', 'Failure'));
const failed = await ready;
failed.reject(Error('quota'));
await new Promise((resolve) => setImmediate(resolve));
assert(messages.at(-1).includes('Recovery failed'));
writer.observe(snapshot('2', '3', 'No silent retry'));
assert.equal(writes.length, 5);
console.log(
    'PASS recovery acknowledged bytes, bounded coalescing, replacement/disable, distinct tab owners, schema/digest refusal and explicit failure',
);

// Dependency checkpoints share the old source allowance, never persist trust or
// journal state, and cannot silently truncate a missing/too-large PNG inventory.
const raw = Buffer.from([239, 187, 191, 65, 13, 10, 0, 255]),
    profile = Buffer.from('{"profile":"literal-witness"}\n');
const png = await (await import('node:fs/promises')).readFile('examples/resources/gradient.png');
// The project's files with their paths: an image's file, and the same bytes at a second path.
const dependencyInput = {
    generation: 2,
    profile: profile.toString('base64'),
    files: [
        { path: 'images/a.png', bytes: png.toString('base64') },
        { path: 'images/b.png', bytes: png.toString('base64') },
    ],
};
const collected = [],
    notices = [];
const immediate = {
    write: async (record, expected) => {
        collected.push({ record, expected });
    },
};
const resourceWriter = new RecoveryWriter(immediate, (message) => notices.push(message));
resourceWriter.enable(true);
const waitFor = async (predicate) => {
    const deadline = Date.now() + 5000;
    while (!predicate()) {
        assert(Date.now() < deadline, 'checkpoint completion');
        await new Promise((resolve) => setImmediate(resolve));
    }
};
const nextRecord = async (value, dependencies) => {
    const n = collected.length,
        said = notices.length;
    resourceWriter.observe(value, dependencies);
    await waitFor(() => collected.length > n || notices.at(-1).startsWith('Recovery failed'));
    assert.equal(collected.length, n + 1, notices.at(-1));
    await waitFor(() => notices.length > said && notices.at(-1).startsWith('Recovery checkpoint'));
    return collected.at(-1).record;
};
const exact = snapshot('resource-doc', '1', raw);
const resourceRecord = await nextRecord(exact, dependencyInput);
assert.equal(resourceRecord.version, 3);
assert.deepEqual(resourceRecord.bytes, new Uint8Array(raw));
assert.deepEqual(resourceRecord.dependencies.profile, new Uint8Array(profile));
assert.deepEqual(
    resourceRecord.dependencies.files.map((f) => [f.path, f.sha256]),
    [
        ['images/a.png', await sourceDigest(png)],
        ['images/b.png', await sourceDigest(png)],
    ],
);
assert.deepEqual(resourceRecord.dependencies.files[0].bytes, new Uint8Array(png));
assert.equal(resourceRecord.dependencies.profileSha256, await sourceDigest(profile));
await checkedRecovery({ id: resourceRecord.id, value: resourceRecord });
const beforeCopy = structuredClone(resourceRecord),
    checking = checkedRecovery({ id: resourceRecord.id, value: resourceRecord });
resourceRecord.bytes.fill(0);
resourceRecord.dependencies.profile.fill(0);
resourceRecord.dependencies.files[0].bytes.fill(0);
assert.deepEqual(await checking, beforeCopy, 'all byte ownership captured before digest awaits');
// Source-only completion first, then an available immutable inventory at the same
// source revision must advance persistence without any native source transaction.
const incomplete = await nextRecord(
    { ...exact, revision: '2' },
    { ...dependencyInput, files: null },
);
assert.equal(incomplete.dependencies.files, null);
assert(notices.at(-1).includes('without all its files'));
const completed = await nextRecord({ ...exact, revision: '2' }, dependencyInput);
assert.equal(completed.generation, incomplete.generation + 1);
assert.equal(completed.id, incomplete.id);
assert.equal(completed.dependencies.files.length, 2);
assert.equal(collected.at(-1).expected, incomplete.token);
const fullSource = await nextRecord(
    snapshot('resource-doc', '3', Buffer.alloc(1048576, 65)),
    dependencyInput,
);
// No shared allowance (DEVELOPMENT "No artificial limits"): a large source keeps its profile and files.
assert.equal(fullSource.bytes.length, 1048576);
assert.notEqual(fullSource.dependencies.profile, null);
assert.equal(fullSource.dependencies.files.length, 2);
await checkedRecovery({ id: fullSource.id, value: fullSource });
for (const change of [
    (r) => (r.dependencies.files = {}),
    (r) => (r.dependencies.profileSha256 = '0'.repeat(64)),
    (r) => (r.dependencies.files[0].sha256 = '0'.repeat(64)),
    (r) => (r.dependencies.files[0].bytes = new Uint8Array(1048576)),
    (r) => (r.dependencies.files[0].path = ''),
    (r) => r.dependencies.files.push(r.dependencies.files[0]),
    (r) => (r.dependencies.profile = new Uint8Array(65537)),
    (r) => (r.dependencies.profile = null),
]) {
    const bad = structuredClone(beforeCopy);
    change(bad);
    await assert.rejects(checkedRecovery({ id: bad.id, value: bad }));
}
// A file of a book keeps its book (LANGUAGE §7): its main file's path, one of its kept files,
// and its own; restored, it opens within its book again.
{
    const bookCollected = [],
        bookNotices = [];
    const bookWriter = new RecoveryWriter(
        { write: async (record) => bookCollected.push(record) },
        (message) => bookNotices.push(message),
    );
    bookWriter.enable(true);
    const main = Buffer.from('\\include("ch/one.litryn")\n').toString('base64');
    const book = { main: 'book.litryn', path: 'ch/one.litryn' };
    bookWriter.observe(snapshot('chapter-doc', '1', raw), {
        ...dependencyInput,
        files: [...dependencyInput.files, { path: 'book.litryn', bytes: main }],
        book,
    });
    await waitFor(() => bookNotices.at(-1).startsWith('Recovery checkpoint'));
    const kept = bookCollected.at(-1);
    assert.deepEqual(kept.dependencies.book, book);
    assert.deepEqual((await checkedRecovery({ id: kept.id, value: kept })).dependencies.book, book);
    // A record without one reads as no book.
    assert.equal(
        (await checkedRecovery({ id: fullSource.id, value: fullSource })).dependencies.book,
        undefined,
    );
    for (const change of [
        (r) => (r.dependencies.book = { main: 'gone.litryn', path: 'ch/one.litryn' }),
        (r) => (r.dependencies.book = { main: 'book.litryn', path: 'book.litryn' }),
        (r) => (r.dependencies.book = { main: 'book.litryn', path: '../one.litryn' }),
        (r) => (r.dependencies.book = { main: 'book.litryn', path: 'ch/one.txt' }),
        (r) => (r.dependencies.book = { ...book, extra: 1 }),
        (r) => (r.dependencies.book = 'book.litryn'),
    ]) {
        const bad = structuredClone(kept);
        change(bad);
        await assert.rejects(checkedRecovery({ id: bad.id, value: bad }), /recovery book/);
    }
}
// A record written before files had paths is read for its source alone: it still lists, downloads
// and restores as source.
const earlier = {
    ...structuredClone(beforeCopy),
    version: 2,
    dependencies: { expectedResources: 1, profile: null, profileSha256: null, resources: [] },
};
const earlierRead = await checkedRecovery({ id: earlier.id, value: earlier });
assert.equal(earlierRead.dependencies, undefined);
assert.deepEqual(earlierRead.bytes, beforeCopy.bytes);
// A file listed twice at one path fails, and leaves the last completed source checkpoint intact.
const badDependency = {
    ...dependencyInput,
    files: [dependencyInput.files[0], dependencyInput.files[0]],
};
const oldCount = collected.length;
resourceWriter.observe({ ...exact, revision: '4' }, badDependency);
await waitFor(() => notices.at(-1).startsWith('Recovery failed'));
assert.equal(collected.length, oldCount);
resourceWriter.observe({ ...exact, revision: '5' }, dependencyInput);
assert.equal(collected.length, oldCount, 'no hidden retry after failure');
console.log(
    'PASS recovery exact files by path/profile, same-source completion, source-first quota fallback and immutable async validation',
);

// The actual local recovery service with a storage adapter and deferred session query. No
// copied admission state machine: production checkpoint/epoch/Restore logic executes.
const records = new Map(),
    queries = [],
    opens = [];
let refusal = null;
const adapter = {
    list: async () => [...records].map(([id, value]) => ({ id, value })),
    write: async (r) => {
        records.set(r.id, r);
    },
    discard: async (id) => {
        records.delete(id);
    },
};
const snap = (doc, rev) => ({
    ...snapshot(doc, rev, 'Source ' + doc),
    filesGeneration: dependencyInput.generation,
});
// The recovery-files answer for the state `s`: what it describes and the files.
const filesOf = (s) => ({
    document: s.document,
    revision: s.revision,
    filesGeneration: s.filesGeneration,
    recoveryFiles: dependencyInput.files,
});
let confirms = 0,
    answer = () => {
        confirms++;
        return true;
    },
    changes = 0;
const session = {
    current: snap('a', '1'),
    // The lease's fixed part: the profile this build's session runs with.
    host: { policies: {}, projectProfile: dependencyInput.profile, projectError: '' },
    queryRecoveryFiles(document, revision) {
        return new Promise((resolve, reject) =>
            queries.push({ document, revision, resolve, reject }),
        );
    },
};
const status = [];
const recovery = createRecoveryService({
    session: {
        current: () => session.current,
        host: () => session.host,
        queryRecoveryFiles: (document, revision) => session.queryRecoveryFiles(document, revision),
    },
    download() {},
    replaceDocument: async (kind, body) => {
        opens.push({ kind, body });
        // A refusal is the session's answer to an Open with files; the document stays.
        return refusal && body.profile ? refusal : null;
    },
    storage: async () => adapter,
    report: (text) => status.push(text),
    changed: () => changes++,
    confirm: (text) => answer(text),
});
const enable = (value) => recovery.enable(value);
const copy = async (id) => (await recovery.copies()).find((c) => c.id === id);
enable(true);
await waitFor(() => queries.length === 1 && records.size === 1);
const obsoleteQuery = queries[0];
enable(false);
enable(true);
await Promise.resolve();
await Promise.resolve();
session.current = snap('b', '1');
recovery.checkpoint(session.current);
obsoleteQuery.resolve(filesOf(snap('a', '1')));
await waitFor(() => queries.length === 2);
assert.equal(queries[1].document, 'b');
await waitFor(() =>
    [...records.values()].some((r) => Buffer.from(r.bytes).toString() === 'Source b'),
);
let bRecord = [...records.values()].find((r) => Buffer.from(r.bytes).toString() === 'Source b');
assert.equal(bRecord.dependencies.files, null, 'obsolete result cannot enrich replacement source');
queries[1].resolve(filesOf(session.current));
await waitFor(() =>
    [...records.values()].some(
        (r) => Buffer.from(r.bytes).toString() === 'Source b' && r.dependencies.files?.length === 2,
    ),
);
bRecord = [...records.values()].find((r) => Buffer.from(r.bytes).toString() === 'Source b');
assert.match(
    (await copy(bRecord.id)).label,
    /^Exact\.litryn — checkpoint with files and matching profile$/,
);
const row = await copy(bRecord.id);
await recovery.restore(row);
assert.equal(opens.length, 1);
assert.equal(confirms, 0);
assert.deepEqual(opens[0], {
    kind: 'open',
    body: {
        bytes: session.current.source,
        name: session.current.name,
        profile: dependencyInput.profile,
        libraries: [],
        assets: dependencyInput.files,
    },
});
assert(!Object.hasOwn(opens[0].body, 'trusted'));
assert(!Object.hasOwn(opens[0].body, 'history'));
{
    // A file the session refuses refuses the whole Restore, names it and keeps the current
    // document; the exact source alone returns only after its own confirmation.
    const asked = [],
        counting = answer;
    answer = (text) => {
        asked.push(text);
        return true;
    };
    refusal = { ...session.current, status: 1, refusedFile: 'images/b.png' };
    await recovery.restore(row);
    assert.equal(opens.length, 3);
    assert.equal(asked.length, 1);
    assert(asked[0].includes('images/b.png') && asked[0].includes('the source only'), asked[0]);
    assert(status.at(-1).includes('images/b.png'));
    assert.deepEqual(opens[1].body, opens[0].body);
    assert.deepEqual(opens[2].body, { bytes: session.current.source, name: session.current.name });
    // Declining keeps the current document with no further Open.
    answer = () => false;
    await recovery.restore(row);
    assert.equal(opens.length, 4);
    refusal = null;
    opens.splice(1);
    answer = counting;
}
session.host = { ...session.host, projectProfile: 'e30=' };
await recovery.restore(row);
assert.equal(opens.length, 2);
assert.equal(confirms, 1);
assert.deepEqual(opens[1].body, { bytes: session.current.source, name: session.current.name });
// New files (one supplied, or acquired by the image tool) are read again at the same source.
session.current = { ...session.current, filesGeneration: dependencyInput.generation + 1 };
recovery.checkpoint(session.current);
await waitFor(() => queries.length === 3);
assert.equal(queries[2].revision, session.current.revision);
queries[2].resolve(filesOf(session.current));
// Re-enable forks persistence. A disabled late completion cannot resume writes.
enable(false);
enable(true);
await waitFor(() => queries.length === 4);
enable(false);
await Promise.resolve();
const countBefore = records.size;
queries[3].resolve(filesOf(session.current));
await new Promise((resolve) => setImmediate(resolve));
assert.equal(records.size, countBefore);
assert(!recovery.enabled);
console.log(
    'PASS actual recovery service deferred files/replacement/re-enable ownership, Restore by path and explicit source-only fallback',
);
