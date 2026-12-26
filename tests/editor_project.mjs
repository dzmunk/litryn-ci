// Independent package admission and exact-byte controls; no mirrored parser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { createHash } from 'node:crypto';
import { ChangeSet } from '../apps/editor/node_modules/@codemirror/state/dist/index.js';
import {
    readProjectEntries,
    writeProjectEntries,
    encodeProject,
    decodeProject,
    requireProjectProfile,
    PROJECT_LIMIT,
    base64Text,
} from '../apps/editor/host/project.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
const json = (x) => Buffer.from(JSON.stringify(x, null, 2) + '\n');
// Canonical base64 is told without backtracking: 64 MiB of text (a large TIFF's bytes) reads,
// where a pattern repeating per quantum overflows the expression stack; padding only at the end.
assert(base64Text('A'.repeat(64 * 1024 * 1024)));
for (const good of ['', 'AAAA', 'AA==', 'AAA=', 'ab+/'])
    assert(base64Text(good), JSON.stringify(good));
for (const bad of ['A', 'AA=', '====', 'A===', 'AB=C', 'AAAA=', 'AA-_', 'AA==AAAA'])
    assert(!base64Text(bad), JSON.stringify(bad));

const hash = (x) => createHash('sha256').update(x).digest('hex');
const source = Buffer.from([
    239, 187, 191, 37, 32, 99, 13, 10, 0, 255, 128, 92, 108, 117, 97, 123, 125,
]);
const header = await fs.readFile('tests/test_png_fixture.h', 'utf8');
const literal = header.match(/test_png_bytes\[\] = \{([\s\S]*?)\}/);
assert(literal);
const png = Buffer.from(literal[1].match(/\d+/g).map(Number));
assert(png.length > 8);
const font = await fs.readFile('dependencies/fonts/tinos/Tinos-Regular.ttf');
const license = Buffer.from('Literal license witness.\n');
const profile = json({
    format: 'litryn-layout-profile',
    version: 3,
    language: { version: 1 },
    layout: {},
    resources: { fonts: [{ sha256: hash(font) }], fontLicense: hash(license) },
    build: {},
});
// An image's file travels with the path its image names.
const image = 'images/p.png';
const original = await writeProjectEntries({
    source,
    profile,
    assets: [{ path: image, bytes: png }],
    fonts: [font],
    licenses: [license],
});
assert.equal(original.manifest.source.sha256, hash(source));
assert.equal(original.manifest.assets[0].sha256, hash(png));
assert.equal(original.manifest.assets[0].source, image);
assert.equal(original.manifest.fonts[0].sha256, hash(font));
assert(!('resources' in original.manifest) && !('resources' in original));
requireProjectProfile(original, profile);
const transfer = await encodeProject(original),
    decoded = await decodeProject(transfer);
assert.deepEqual([...decoded.entries].sort(), [...original.entries].sort());
assert.deepEqual(await encodeProject(decoded), transfer);
assert.deepEqual(decoded.entries.get('source.litryn'), source);
assert.deepEqual(Buffer.from(decoded.assets[0].bytes), png);
assert.equal(decoded.assets[0].path, image);
assert.deepEqual(decoded.missing, []);
assert.throws(() => requireProjectProfile(decoded, Buffer.from('{}')), /no supported identities/);

// Byte ownership is captured before async hashing, including binary invalid source.
const mutableSource = Buffer.from(source),
    mutableProfile = Buffer.from(profile),
    mutablePng = Buffer.from(png);
const pending = writeProjectEntries({
    source: mutableSource,
    profile: mutableProfile,
    assets: [{ path: image, bytes: mutablePng }],
});
mutableSource.fill(0);
mutableProfile.fill(0);
mutablePng.fill(0);
const captured = await pending;
assert.deepEqual(captured.entries.get('source.litryn'), source);
assert.deepEqual(captured.entries.get('profile.json'), profile);
assert.deepEqual(captured.entries.get(`assets/${hash(png)}.png`), png);
const incoming = new Map(original.entries),
    incomingSource = Buffer.from(source);
incoming.set('source.litryn', incomingSource);
const reading = readProjectEntries(incoming);
incomingSource.fill(0);
assert.deepEqual((await reading).entries.get('source.litryn'), source);

// Listed files that are absent remain exact requirements, not recovered ones.
const incomplete = new Map(original.entries);
incomplete.delete(`assets/${hash(png)}.png`);
incomplete.delete(`fonts/${hash(font)}.ttf`);
const missing = await readProjectEntries(incomplete);
assert.deepEqual(missing.missing.sort(), [`assets/${hash(png)}.png`, `fonts/${hash(font)}.ttf`]);
assert.equal(missing.assets[0].bytes, null);
assert.throws(() => requireProjectProfile(missing, profile), /missing required entries/);
assert.deepEqual(
    (await decodeProject(await encodeProject(missing))).entries.get('source.litryn'),
    source,
);

const badEntries = async (edit, pattern) => {
    const entries = new Map(original.entries);
    await edit(entries);
    await assert.rejects(readProjectEntries(entries), pattern);
};
const badManifest = async (edit, pattern) =>
    badEntries((entries) => {
        const m = JSON.parse(entries.get('project.json'));
        edit(m);
        entries.set('project.json', json(m));
    }, pattern);
for (const name of [
    '../source.litryn',
    '/source.litryn',
    'SOURCE.litryn',
    'assets/../source.litryn',
    'fonts\\x.ttf',
    'assets/' + hash(png).toUpperCase() + '.png',
    // The digest-named PNG group is no entry of a project.
    `resources/${hash(png)}.png`,
])
    await badEntries((e) => e.set(name, Buffer.from('x')), /name/);
await badEntries((e) => e.set('source.litryn', Buffer.from('changed')), /identity mismatch/);
await badEntries((e) => e.set(`assets/${'0'.repeat(64)}.png`, png), /unlisted/);
await badEntries((e) => e.delete('source.litryn'), /source\/profile absent/);
// No entry size ceiling (DEVELOPMENT "No artificial limits"): a large entry is refused only for not being its pinned bytes.
await badEntries((e) => e.set('source.litryn', Buffer.alloc(1048577)), /identity mismatch/);
await badEntries(
    (e) => e.set('project.json', Buffer.from('{"version":1,"version":1}')),
    /unexpected fields/,
);
await badEntries(
    (e) =>
        e.set(
            'project.json',
            Buffer.from(
                e
                    .get('project.json')
                    .toString()
                    .replace('"version": 5', '"version": 5, "version": 5'),
            ),
        ),
    /duplicate/,
);
await badEntries(
    (e) => e.set('project.json', Buffer.from(e.get('project.json').toString().trim())),
    /noncanonical/,
);
// A project of an earlier version is refused by its version; source extraction stays available.
await badManifest((m) => (m.version = 3), /unsupported/);
await badManifest((m) => (m.resources = []), /unexpected fields/);
await badManifest((m) => (m.source.sha256 = 42), /descriptor/);
await badManifest((m) => (m.source.size = -1), /descriptor/);
await badManifest((m) => (m.source.size = 1.5), /descriptor/);
await badManifest((m) => (m.source.path = 'profile.json'), /descriptor/);
await badManifest((m) => m.assets.push(m.assets[0]), /duplicate|unordered/);
await badManifest((m) => (m.assets[0].sha256 = '0'.repeat(64)), /mismatched/);
await badManifest((m) => (m.links = []), /unexpected fields/);
await badManifest((m) => (m.profile.size = 65537), /identity mismatch/);
await assert.rejects(
    writeProjectEntries({
        source,
        profile,
        assets: [
            { path: image, bytes: png },
            { path: image, bytes: png },
        ],
    }),
    /identical bytes|duplicate/,
);
await assert.rejects(
    writeProjectEntries({ source, profile, fonts: [Buffer.alloc(0)] }),
    /invalid fonts/,
);
await assert.rejects(writeProjectEntries({ source, profile: Buffer.alloc(0) }), /source\/profile/);

const badTransfer = async (edit, pattern) => {
    const value = JSON.parse(transfer);
    edit(value);
    await assert.rejects(decodeProject(json(value)), pattern);
};
await badTransfer((t) => (t.version = 2), /unsupported/);
await badTransfer((t) => t.entries.reverse(), /transfer entry/);
await badTransfer((t) => t.entries.splice(1, 0, t.entries[0]), /transfer entry/);
await badTransfer((t) => (t.entries[0].path = '../outside'), /transfer entry/);
await badTransfer((t) => (t.entries[0].link = 'source.litryn'), /unexpected fields/);
await badTransfer((t) => (t.entries[0].bytes += '!'), /transfer entry/);
await badTransfer((t) => (t.entries[0].bytes = 'Zh=='), /noncanonical base64/);
// A large entry is refused only for not being its pinned bytes (DEVELOPMENT "No artificial limits": no size ceiling).
await badTransfer((t) => (t.entries[0].bytes = 'A'.repeat(1398108)), /identity mismatch/);
await assert.rejects(decodeProject(Buffer.from([255])), /encoded data/);
for (const end of [0, 1, 20, transfer.length - 1])
    await assert.rejects(decodeProject(transfer.subarray(0, end)));
// Revalidation refuses mutable/adulterated returned objects at the next boundary.
const altered = await decodeProject(transfer);
altered.entries.get('source.litryn')[0] ^= 1;
await assert.rejects(encodeProject(altered), /identity mismatch/);
console.log(
    'project exact bytes, ownership, missing dependencies and closed bounded transport PASS',
);

// Exact profile identity is independent of compiler/runtime/host observations,
// while font, provider and layout changes refuse rather than substituting.
const { projectProfile } = await import('../apps/editor/host/project_profile.mjs');
const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'];
const fontFiles = await Promise.all(
    faces.map((f) => fs.readFile(`dependencies/fonts/tinos/Tinos-${f}.ttf`)),
);
const ofl = await fs.readFile('dependencies/fonts/tinos/OFL.txt');
// The build's served files a project carries, read by name when a project is first written.
const served = new Map([
    ...fontFiles.map((bytes, i) => [`Tinos-${faces[i]}.ttf`, bytes]),
    ['Tinos-OFL.txt', ofl],
]);
const read = async (name) => served.get(name);
const identities = fontFiles.map((bytes, i) => ({
    name: `Tinos-${faces[i]}.ttf`,
    sha256: hash(bytes),
}));
const manifest = {
    nativeBuild: {
        layoutInputs: 'a'.repeat(64),
        providers: {
            harfbuzz: 'vendored',
            harfbuzzEnabled: 'ON',
            luajit: 'ON',
            luaProvider: 'luajit',
            liang: 'ON',
            png: 'ON',
        },
    },
    policies: {
        hyphenation: ['da', 'en-us'].map((language) => ({
            language,
            sha256: 'b'.repeat(64),
        })),
        words: ['khmr', 'thai'].map((script) => ({ script, sha256: 'd'.repeat(64) })),
    },
    fonts: identities,
    fontLicense: { name: 'Tinos-OFL.txt', sha256: hash(ofl) },
};
const native = await projectProfile(manifest, identities, 'Tinos', read);
const wasmManifest = structuredClone(manifest);
wasmManifest.nativeBuild.providers.luaProvider = 'lua51';
wasmManifest.nativeBuild.compiler = { id: 'Clang' };
wasmManifest.workerSha256 = 'c'.repeat(64);
assert.deepEqual(
    (await projectProfile(wasmManifest, identities, 'Tinos', read)).profile,
    native.profile,
);
assert.deepEqual(await native.files(), { fonts: fontFiles, licenses: [ofl] });
await assert.rejects(projectProfile({}, identities, 'Tinos', read), /layout identity/);
await assert.rejects(projectProfile(manifest, identities, 'Custom', read), /pinned Tinos/);
await assert.rejects(projectProfile(manifest, identities, 'Tinos', undefined), /pinned Tinos/);
for (const field of ['harfbuzz', 'harfbuzzEnabled', 'luajit', 'luaProvider', 'liang', 'png']) {
    const changed = structuredClone(manifest);
    changed.nativeBuild.providers[field] = 'unknown';
    await assert.rejects(
        projectProfile(changed, identities, 'Tinos', read),
        /pinned editor providers/,
    );
}
const otherFont = structuredClone(identities);
otherFont[0].sha256 = 'd'.repeat(64);
await assert.rejects(projectProfile(manifest, otherFont, 'Tinos', read), /font mismatch/);
// Bytes are checked when a project is written; a failed read is tried again then.
let corrupt = true;
const corrupted = await projectProfile(manifest, identities, 'Tinos', async (name) => {
    const bytes = Buffer.from(served.get(name));
    if (corrupt && name === 'Tinos-Regular.ttf') bytes[bytes.length - 1] ^= 1;
    return bytes;
});
await assert.rejects(corrupted.files(), /font bytes mismatch/);
corrupt = false;
assert.deepEqual(await corrupted.files(), { fonts: fontFiles, licenses: [ofl] });
const absentLicense = structuredClone(manifest);
delete absentLicense.fontLicense;
await assert.rejects(
    projectProfile(absentLicense, identities, 'Tinos', read),
    /license unavailable/,
);
const mismatchedLicense = structuredClone(manifest);
mismatchedLicense.fontLicense.sha256 = 'd'.repeat(64);
await assert.rejects(
    (await projectProfile(mismatchedLicense, identities, 'Tinos', read)).files(),
    /license mismatch/,
);
const layoutChanged = structuredClone(manifest);
layoutChanged.nativeBuild.layoutInputs = 'e'.repeat(64);
assert.notDeepEqual(
    (await projectProfile(layoutChanged, identities, 'Tinos', read)).profile,
    native.profile,
);
const hyphenChanged = structuredClone(manifest);
hyphenChanged.policies.hyphenation[0].sha256 = 'e'.repeat(64);
assert.notDeepEqual(
    (await projectProfile(hyphenChanged, identities, 'Tinos', read)).profile,
    native.profile,
);
// A word list is a resource identity too: another list breaks Thai elsewhere.
const wordsChanged = structuredClone(manifest);
wordsChanged.policies.words[1].sha256 = 'e'.repeat(64);
assert.notDeepEqual(
    (await projectProfile(wordsChanged, identities, 'Tinos', read)).profile,
    native.profile,
);
const portable = await writeProjectEntries({
    source,
    profile: native.profile,
    ...(await native.files()),
    assets: [{ path: image, bytes: png }],
});
requireProjectProfile(portable, native.profile);
console.log(
    'project profile pinned fonts/providers, independent host/runtime identity and refusal PASS',
);

// Execute the actual files service, with its typed dependencies over a fake session and deferred
// file/native adapters. Admission, barriers and late-save acknowledgement remain production code.
const { buildSync } = await import('../apps/editor/node_modules/esbuild/lib/main.js');
const bundle = buildSync({
    stdin: {
        contents: `export { createFilesService } from './core/files';`,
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
const { createFilesService } = await import(
    'data:text/javascript;base64,' + Buffer.from(bundle.outputFiles[0].contents).toString('base64')
);
// The files service's dependencies over a fake of the session and its neighbours, as the root
// composes them over the real ones (root/services.ts).
const filesDeps = (fake) => ({
    hosts: fake.hosts,
    session: {
        current: () => fake.current,
        host: () => fake.host ?? null,
        busy: () => fake.busy,
        querying: () => !!fake.querying,
        setBusy: (busy) => (fake.busy = busy),
        turn: () => fake.turn(),
        pending: () => fake.pending,
        giving: () => !!fake.giving,
        lost: () => !!fake.lost,
        unjoined: () => fake.unjoined ?? null,
        unanswered: () => fake.unanswered ?? null,
        composing: () => fake.sourceComposition,
        discardPending() {
            fake.pending = [];
            fake.pendingBytes = 0;
        },
        post: (route, body) => fake.post(route, body),
        adopt: (next, replaceSource) => fake.adopt(next, replaceSource),
        command: (kind, extra) => fake.command(kind, extra),
        sourceBarrier: () => fake.sourceBarrier(),
        captureProject: (document, revision, snapshot) =>
            fake.captureProject(document, revision, snapshot),
        scheduleRender: () => fake.scheduleRender(),
        pump: () => fake.pump(),
    },
    get continuation() {
        return fake.continuation;
    },
    draft: () => fake.view.state.doc.toString(),
    ahead: () => fake.ahead ?? null,
    retire: () => fake.retire(),
    // A new document's caret is placed when its first page is ready (load_caret.ts).
    loadBegins() {},
    checkpoint: (snapshot) => fake.checkpoint(snapshot),
    message: (text) => fake.message(text),
    status: () => fake.status(),
});
class Element extends EventTarget {
    constructor() {
        super();
        this.hidden = true;
        this.value = '';
        this.files = [];
    }
    click() {
        downloads.push({ url: this.href, name: this.download });
    }
    blur() {}
}
const elements = new Map(),
    element = (id) => {
        if (!elements.has(id)) elements.set(id, new Element());
        return elements.get(id);
    };
const downloads = [],
    blobs = new Map();
let urlIndex = 0;
globalThis.document = { getElementById: element, createElement: () => new Element() };
globalThis.window = {};
globalThis.confirm = () => true;
const timer = globalThis.setTimeout,
    createURL = URL.createObjectURL,
    revokeURL = URL.revokeObjectURL;
URL.createObjectURL = (blob) => {
    const key = 'blob:test-' + ++urlIndex;
    blobs.set(key, blob);
    return key;
};
URL.revokeObjectURL = () => {};
// A download's address is kept a minute; every other wait is Save's patience, which runs out when
// the test says so.
let runOut = null;
globalThis.setTimeout = (fn, ms) => {
    if (ms !== 60000) runOut = fn;
    return 0;
};
const deferred = () => {
    let resolve, reject;
    const promise = new Promise((a, b) => {
        resolve = a;
        reject = b;
    });
    return { promise, resolve, reject };
};
const fresh = () => ({
    document: '1',
    revision: '3',
    highWater: '5',
    source: source.toString('base64'),
    name: 'Project.litryn',
    snapshot: '1',
    status: 0,
    saved: true,
    exported: false,
});
// The lease's fixed part (replies.ts `HostFixed`): this build's profile.
const fixedHost = () => ({
    policies: {},
    projectProfile: native.profile.toString('base64'),
    projectError: '',
});
// The project the session captured for the export snapshot `current`: a query's answer.
const capturedFor = (current, bytes) => ({
    document: current.document,
    revision: current.revision,
    snapshot: current.snapshot,
    project: bytes.toString('base64'),
    projectWarnings: [],
});
let barriers = 0,
    posts = [],
    commands = [],
    messages = [],
    query,
    fileRead,
    fileOutcome,
    refuseFile = null;
const ports = {
    // The root's host elements (main.ts).
    hosts: {
        get name() {
            return element('document-name');
        },
        get openFile() {
            return element('open-file');
        },
        get extractSource() {
            return element('project-extract-source');
        },
    },
    current: fresh(),
    host: fixedHost(),
    busy: false,
    pending: [],
    sourceComposition: false,
    continuation: {
        recovery: '',
        recoveryActions: [],
        unsent: { text: '', keys: false },
        kept: null,
        forgetKept() {},
        left: null,
        leftOut(lacked, document) {
            this.left = { lacked, document };
        },
    },
    checkpoint() {},
    message: (m) => {
        messages.push(m);
        fileOutcome?.resolve();
    },
    status() {},
    pump() {},
    retire() {},
    adopt(next) {
        ports.current = next;
    },
    pendingBytes: 0,
    scheduleRender() {},
    view: { state: { doc: { toString: () => '' } } },
    captureProject: async (document, revision, snapshot) => {
        ports.busy = true;
        try {
            return await ports.post('project-snapshot', { document, revision, snapshot });
        } finally {
            ports.busy = false;
        }
    },
    sourceBarrier: async () => {
        barriers++;
    },
    command: async (kind, extra) => {
        commands.push({ kind, extra });
        return kind === 'export'
            ? { ...ports.current }
            : { ...ports.current, saved: false, exported: true };
    },
    post: async (route, body) => {
        posts.push({ route, body });
        if (route === 'project-snapshot') return query.promise;
        if (route === 'open') {
            fileOutcome?.resolve();
            // The engine refuses a file: one Open, so the current document stays and is named.
            if (refuseFile)
                return { ...ports.current, status: 1, highWater: '6', refusedFile: refuseFile };
            return {
                ...ports.current,
                document: String(BigInt(ports.current.document) + 1n),
                source: body.bytes,
                revision: '1',
                highWater: '0',
                snapshot: '0',
                saved: false,
                exported: false,
            };
        }
        throw Error(route);
    },
};
const owner = createFilesService(filesDeps(ports));
// What `work` first posts; it fails where the work ends without posting.
const posted = async (work) => {
    let ended = false;
    const end = () => (ended = true);
    work.then(end, end);
    while (!posts.length && !ended) await Promise.resolve();
    assert(posts.length, `nothing was posted: ${messages.at(-1)}`);
};
try {
    const packageBytes = await encodeProject(portable);
    query = deferred();
    const saving = owner.save(true, true);
    await posted(saving);
    assert(ports.busy);
    assert(owner.saving);
    const captured = capturedFor(ports.current, packageBytes);
    query.resolve(captured);
    await saving;
    assert(!ports.busy);
    assert(!owner.saving);
    assert.equal(downloads[0].name, 'Project.litryn-project');
    assert.deepEqual(Buffer.from(await blobs.get(downloads[0].url).arrayBuffer()), packageBytes);
    assert.deepEqual(
        commands.map((c) => c.kind),
        ['export', 'mark'],
    );
    assert.equal(barriers, 2);
    assert(messages.at(-1).includes('Downloaded the project'));
    // A late old-document copy may finish, but it must never mark the new document.
    commands = [];
    posts = [];
    ports.current = fresh();
    query = deferred();
    const oldSave = owner.save(true, true);
    await posted(oldSave);
    const oldCapture = capturedFor(ports.current, packageBytes);
    ports.current = { ...fresh(), document: '2' };
    query.resolve(oldCapture);
    await oldSave;
    assert.deepEqual(
        commands.map((c) => c.kind),
        ['export'],
    );
    assert(messages.at(-1).includes('written for the document open before this one'));
    // Failed capture does not download, mark, retain busy or suppress source input.
    ports.current = fresh();
    commands = [];
    posts = [];
    query = deferred();
    const count = downloads.length;
    const badSave = owner.save(true, true);
    await posted(badSave);
    query.reject(Error('Fixture missing resource'));
    await badSave;
    assert.equal(downloads.length, count);
    assert.deepEqual(
        commands.map((c) => c.kind),
        ['export'],
    );
    assert(!ports.busy);
    assert(!owner.saving);
    assert(messages.at(-1).includes('The document was not saved'));
    {
        // A session that is lost, or does not answer, keeps no one from saving the source: the
        // file holds the text the page shows, its untouched bytes as they were, and what it
        // lacks is named. The document is not marked saved.
        const { barrier, command } = { barrier: ports.sourceBarrier, command: ports.command };
        const never = () => new Promise(() => {}),
            lose = () => {
                ports.lost = true;
                throw Error('Connection lost');
            };
        const held = Buffer.concat([
            Buffer.from([0xef, 0xbb, 0xbf]),
            Buffer.from('a\r\nb\n'),
            Buffer.from([0, 0xff]),
        ]);
        const typed = ChangeSet.of({ from: 1, insert: '!\n' }, 6);
        const saved = async (project = false) => {
            commands = [];
            const before = downloads.length,
                done = owner.save(true, project);
            for (let i = 0; i < 40; i++) await Promise.resolve();
            runOut?.();
            await done;
            assert(!owner.saving);
            return downloads.length === before
                ? null
                : Buffer.from(await blobs.get(downloads.at(-1).url).arrayBuffer());
        };
        const expected = Buffer.concat([
            held.subarray(0, 4),
            Buffer.from('!\r\n'),
            held.subarray(4),
        ]);
        const cases = {
            'lost before': () => (ports.lost = true),
            'lost as it waits': () => (ports.sourceBarrier = async () => lose()),
            'lost as it exports': () => (ports.command = async () => lose()),
            'the queue never empties': () => (ports.sourceBarrier = never),
            'the export never answers': () => (ports.command = never),
        };
        const restore = () => {
            ports.lost = false;
            ports.unjoined = null;
            ports.unanswered = null;
            ports.pending = [];
            ports.ahead = null;
            ports.continuation.unsent = { text: '', keys: false };
            ports.continuation.left = null;
            ports.sourceBarrier = barrier;
            ports.command = command;
            runOut = null;
        };
        const shown = { ...ports.view };
        const showing = (text) => {
            ports.current = {
                ...fresh(),
                source: held.toString('base64'),
                projection: 'a\nb\n\ufffd\ufffd',
                atoms: [4, 8, 1, 5, 9, 1],
                eol: 'CRLF',
                bom: true,
            };
            ports.pending = [{ set: typed }];
            ports.view = { state: { doc: { toString: () => text } } };
        };
        for (const [name, arrange] of Object.entries(cases)) {
            showing('a!\n\nb\n\ufffd\ufffd');
            if (name === 'lost before')
                ports.sourceBarrier = async () => {
                    throw Error('lost');
                };
            arrange();
            const bytes = await saved();
            assert.deepEqual(bytes, expected, name);
            assert.match(messages.at(-1), /^Downloaded from this page, .*not saved\.$/, name);
            // What the page could not put in the source is named, exactly.
            ports.continuation.unsent = { text: 'later', keys: true };
            ports.unanswered = { text: '“sent” ' };
            await saved();
            assert.match(messages.at(-1), /Not in the file: ““sent” later”/, name);
            // An engine that may still answer: Problems keeps it until it lands.
            assert.deepEqual(
                ports.continuation.left,
                ports.lost ? null : { lacked: { text: '“sent” later', keys: true }, document: '1' },
                name,
            );
            assert.match(messages.at(-1), /deletions or line breaks/, name);
            ports.continuation.unsent = { text: '', keys: false };
            ports.unanswered = { text: '' };
            await saved();
            assert.match(messages.at(-1), /The last change may not be in the file/, name);
            assert(!commands.some(({ kind }) => kind === 'mark'), name);
            // A project is packed by the session: refused, naming what can be saved.
            assert.equal(await saved(true), null, name);
            assert.match(messages.at(-1), /Save the source instead/, name);
            restore();
        }
        // A command the session made and Source could not take is not in the file, and is named:
        // the bytes are the shown text's, with what was typed on it since.
        for (const [sent, said] of [
            ['', /Not in the file: the last change, which this page could not show/],
            ['x', /Not in the file: “x”, which was typed last/],
        ]) {
            showing('a!\n\nb\n\ufffd\ufffd');
            ports.unjoined = ports.current;
            ports.current = {
                ...fresh(),
                source: Buffer.from('a\nbold\n').toString('base64'),
                projection: 'a\nbold\n',
                atoms: [],
                eol: 'LF',
                bom: false,
            };
            ports.unanswered = { text: sent };
            cases['lost as it waits']();
            assert.deepEqual(await saved(), expected);
            assert.match(messages.at(-1), said);
            restore();
        }
        // What Source shows ahead of its turn, behind something not answered, is in the file, and
        // every byte between as it was.
        showing('^a!\n\nb\n\ufffd\ufffd$');
        ports.ahead = ChangeSet.of(
            [
                { from: 0, insert: '^' },
                { from: 8, insert: '$' },
            ],
            8,
        );
        cases['the export never answers']();
        assert.deepEqual(
            await saved(),
            Buffer.concat([
                expected.subarray(0, 3),
                Buffer.from('^'),
                expected.subarray(3),
                Buffer.from('$'),
            ]),
        );
        assert.match(messages.at(-1), /^Downloaded from this page, .*not saved\.$/);
        restore();
        // Healthy, the bytes are the session's own whatever the page would make of them.
        ports.current = { ...fresh(), projection: 'other', atoms: [], eol: 'LF', bom: false };
        assert.deepEqual(await saved(), source);
        assert.deepEqual(
            commands.map(({ kind }) => kind),
            ['export', 'mark'],
        );
        assert.equal(messages.at(-1), 'Downloaded a copy of the source.');
        // Written and then lost: the file is there, and said to be.
        ports.command = async (kind) => (kind === 'export' ? { ...ports.current } : lose());
        assert.deepEqual(await saved(), source);
        assert.match(messages.at(-1), /^The file was written, but/);
        restore();
        ports.view = shown;
    }
    const open = (name, bytes) => {
        fileOutcome = deferred();
        fileRead = deferred();
        fileRead.done = fileOutcome.promise;
        const input = element('open-file');
        input.files = [{ name, size: bytes.length, arrayBuffer: () => fileRead.promise }];
        input.dispatchEvent(new Event('change'));
        return fileRead;
    };
    const settle = async () => {
        for (let i = 0; i < 8; i++) await Promise.resolve();
    };
    ports.current = fresh();
    posts = [];
    const firstOpen = open('Exact.litryn-project', packageBytes);
    firstOpen.resolve(packageBytes);
    await firstOpen.done;
    await settle();
    assert.equal(posts.length, 1);
    assert.equal(posts[0].route, 'open');
    assert.equal(posts[0].body.name, 'Exact.litryn');
    assert.equal(posts[0].body.bytes, source.toString('base64'));
    assert.deepEqual(posts[0].body.assets, [{ path: image, bytes: png.toString('base64') }]);
    assert(!Object.hasOwn(posts[0].body, 'resources'));
    assert.equal(posts[0].body.profile, native.profile.toString('base64'));
    assert(element('project-extract-source').hidden);
    {
        // A refused file refuses the whole Open: the current document stays and the file is named.
        ports.current = fresh();
        posts = [];
        messages = [];
        refuseFile = image;
        const refused = open('Refused.litryn-project', packageBytes);
        refused.resolve(packageBytes);
        await refused.done;
        await settle();
        refuseFile = null;
        assert.equal(posts.length, 1);
        assert.equal(ports.current.document, '1');
        assert.equal(ports.current.source, source.toString('base64'));
        assert.equal(ports.current.revision, '3');
        assert(
            messages.some((m) => m.includes(image) && m.startsWith('Open refused')),
            messages,
        );
        assert(!messages.some((m) => m.startsWith('Opened')));
    }
    {
        // An Open made while a query is in flight waits for it and is posted after it, never
        // refused (EDITOR_APP "Protocol"): a completion's reads hold the session a while.
        ports.current = fresh();
        posts = [];
        messages = [];
        ports.querying = true;
        const turn = deferred();
        ports.turn = () => turn.promise;
        const waiting = open('Waiting.litryn-project', packageBytes);
        waiting.resolve(packageBytes);
        await settle();
        await settle();
        assert.equal(posts.length, 0, 'the query in flight is waited out');
        assert.deepEqual(messages, []);
        ports.querying = false;
        turn.resolve();
        await waiting.done;
        await settle();
        assert.equal(posts.length, 1);
        assert.equal(posts[0].route, 'open');
        assert.equal(posts[0].body.name, 'Waiting.litryn');
    }
    ports.current = fresh();
    posts = [];
    const delayed = open('Late.litryn-project', packageBytes);
    ports.current = { ...fresh(), revision: '4' };
    delayed.resolve(packageBytes);
    await settle();
    assert.equal(posts.length, 0);
    assert(messages.at(-1).includes('changed meanwhile'));
    ports.current = fresh();
    posts = [];
    messages = [];
    const oldFile = open('Other.litryn-project', packageBytes);
    ports.current = { ...fresh(), document: '8' };
    oldFile.resolve(packageBytes);
    await settle();
    assert.equal(posts.length, 0);
    assert.deepEqual(messages, []);
    ports.current = fresh();
    posts = [];
    const firstFile = open('First.litryn-project', packageBytes),
        secondFile = open('Second.litryn-project', packageBytes);
    secondFile.resolve(packageBytes);
    await secondFile.done;
    await settle();
    firstFile.resolve(packageBytes);
    await settle();
    assert.equal(posts.length, 1);
    assert.equal(posts[0].body.name, 'Second.litryn');
    // Profile mismatch leaves document and source untouched, with explicit extraction.
    ports.current = fresh();
    ports.host = { ...fixedHost(), projectProfile: Buffer.from('{}').toString('base64') };
    posts = [];
    const mismatchOpen = open('Mismatch.litryn-project', packageBytes);
    mismatchOpen.resolve(packageBytes);
    await mismatchOpen.done;
    await settle();
    assert.equal(posts.length, 0);
    assert.equal(ports.current.document, '1');
    assert(!element('project-extract-source').hidden);
    element('project-extract-source').dispatchEvent(new Event('click'));
    assert.deepEqual(Buffer.from(await blobs.get(downloads.at(-1).url).arrayBuffer()), source);
    assert.equal(downloads.at(-1).name, 'Mismatch.litryn');
    // Ordinary source Open remains byte-preserving and carries no implicit files/profile.
    ports.current = fresh();
    ports.host = fixedHost();
    posts = [];
    open('Plain.litryn', source).resolve(source);
    await settle();
    assert.equal(posts.length, 1);
    assert.equal(posts[0].body.bytes, source.toString('base64'));
    assert(!Object.hasOwn(posts[0].body, 'assets'));
    assert(!Object.hasOwn(posts[0].body, 'profile'));
} finally {
    globalThis.setTimeout = timer;
    URL.createObjectURL = createURL;
    URL.revokeObjectURL = revokeURL;
}
console.log(
    'actual file owner project save/Open, explicit extraction, late/superseded/refused work and source-only compatibility PASS',
);

if (!process.argv.includes('--capture-interleaving')) {
    const stripped = new Map(portable.entries),
        m = JSON.parse(stripped.get('project.json'));
    for (const item of [...m.fonts, ...m.licenses]) stripped.delete(item.path);
    m.fonts = [];
    m.licenses = [];
    stripped.set('project.json', json(m));
    const unprovided = await readProjectEntries(stripped);
    assert.deepEqual(
        unprovided.missing,
        [],
        'manifest alone does not state its omitted profile dependencies',
    );
    assert.throws(
        () => requireProjectProfile(unprovided, native.profile),
        /profile dependency inventory/,
    );
    const wrong = await writeProjectEntries({
        source,
        profile: native.profile,
        fonts: [Buffer.from('wrong font bytes')],
        licenses: [ofl],
    });
    assert.throws(
        () => requireProjectProfile(wrong, native.profile),
        /profile dependency inventory/,
    );
}
if (!process.argv.includes('--profile-inventory')) {
    const sessionBundle = buildSync({
        entryPoints: ['apps/editor/src/core/session.ts'],
        bundle: true,
        platform: 'node',
        format: 'esm',
        write: false,
        // The app's stylesheets are the browser's; a module test bundles none.
        loader: { '.css': 'empty' },
    });
    const fileDocument = globalThis.document;
    delete globalThis.document;
    const { createSessionService } = await import(
        'data:text/javascript;base64,' +
            Buffer.from(sessionBundle.outputFiles[0].contents).toString('base64')
    );
    globalThis.document = fileDocument;
    const { ChangeSet } = await import(
        '../apps/editor/node_modules/@codemirror/state/dist/index.js'
    );
    globalThis.window = { setTimeout, addEventListener() {} };
    globalThis.location = { href: 'http://localhost/editor/' };
    const exportGate = deferred(),
        sourceGate = deferred(),
        requests = [];
    const s = {
        document: '1',
        revision: '1',
        trusted: false,
        preview: 'unavailable',
        projection: 'Source',
        source: 'U291cmNl',
        highWater: '0',
        cursor: 0,
        steps: 0,
        artifact: null,
        committed: false,
        usage: {},
        problems: [],
        snapshot: '0',
        name: 'Race.litryn',
        saved: false,
        exported: false,
    };
    const sessionPorts = {
        // The root's host elements (main.ts).
        hosts: {
            get name() {
                return element('document-name');
            },
            get openFile() {
                return element('open-file');
            },
            get extractSource() {
                return element('project-extract-source');
            },
        },
        events: { on: () => () => {}, emit: () => false },
        checkpoint() {},
        stageTiming: {},
        sourceComposition: false,
        continuation: { active: false },
        frame: { src: '', contentWindow: {} },
        status() {},
        message() {},
        retire() {},
        sourcePosition() {},
        refreshFormats() {},
        problemUpdate() {},
        post: async (route, body) => {
            requests.push({ route, body });
            if (route === 'command' && body.kind === 'export') return exportGate.promise;
            if (route === 'command' && body.kind === 'source') return sourceGate.promise;
            throw Error('native owner occupied');
        },
    };
    // The session service over the fake ports, as the root composes it.
    const session = createSessionService({
        source: {
            ready: false,
            get composing() {
                return sessionPorts.sourceComposition;
            },
            position() {},
        },
        publication: {
            ...sessionPorts,
            base: () => null,
            pendingPages: () => null,
            upToDate: () => true,
            retire: () => sessionPorts.retire(),
        },
        input: {
            active: false,
            holding: false,
            onPage: false,
            interrupt() {},
            watchInput() {},
            refreshFormats: () => sessionPorts.refreshFormats(),
        },
        writer: 'w',
        page: 'p',
        stageTiming: sessionPorts.stageTiming,
        events: sessionPorts.events,
        post: (route, body) => sessionPorts.post(route, body),
        // The fake host answers a query as it answers any request.
        ask: (route, body) => sessionPorts.post(route, body),
        // A host that renders only on request: a command's exchange holds its reply alone.
        exchange: async (body) => ({
            reply: await sessionPorts.post('command', body),
            rendered: Promise.resolve(null),
        }),
        checkpoint() {},
        declarations: () => 'readable',
        showSource() {},
        message: (text) => sessionPorts.message(text),
        status: () => sessionPorts.status(),
    });
    Object.defineProperties(sessionPorts, Object.getOwnPropertyDescriptors(session));
    session.current = s;
    const files = createFilesService(filesDeps(sessionPorts));
    const pendingSave = files.save(true, true);
    for (let n = 0; n < 12; n++) await Promise.resolve();
    assert.equal(requests[0].body.kind, 'export');
    assert(session.busy);
    // Accepted source input waits behind export. command() itself releases export
    // and starts this actual source pump before the file owner resumes.
    session.pending = [
        {
            set: ChangeSet.of({ from: 6, insert: '!' }, 6),
            changes: [{ from: 6, to: 6, text: '!' }],
            bytes: 1,
            queuedAt: performance.now(),
        },
    ];
    session.pendingBytes = 1;
    exportGate.resolve({ ...s, highWater: '1', snapshot: '1' });
    await pendingSave;
    const observation = {
        captures: requests.filter((r) => r.route === 'project-snapshot').length,
        busy: session.busy,
        sourceCommands: requests.filter((r) => r.body.kind === 'source').length,
        pending: session.pending.length,
    };
    console.log('export to source ownership observation', JSON.stringify(observation));
    assert.deepEqual(observation, { captures: 0, busy: true, sourceCommands: 1, pending: 1 });
    sourceGate.resolve({
        ...s,
        source: Buffer.from('Source!').toString('base64'),
        projection: 'Source!',
        committed: true,
        revision: '2',
        highWater: '2',
    });
    for (let n = 0; n < 12; n++) await Promise.resolve();
    assert(!session.busy);
    assert(!session.disconnected);
    assert.equal(session.pending.length, 0);
    assert.equal(session.current.projection, 'Source!');
    session.current = { ...session.current, snapshot: '4' };
    for (const blocked of ['busy', 'composition']) {
        if (blocked === 'composition') sessionPorts.sourceComposition = true;
        else session[blocked] = true;
        await assert.rejects(session.captureProject('1', '2', '4'), /changed meanwhile/);
        if (blocked === 'composition') sessionPorts.sourceComposition = false;
        else {
            assert(session[blocked]);
            session[blocked] = false;
        }
    }
    await assert.rejects(session.captureProject('1', '1', '4'), /changed meanwhile/);
    // Export adoption can immediately refresh formats. Capture waits for that
    // existing query, but cannot take a source slot that starts as it finishes.
    session.querying = true;
    const supersededQuery = session.captureProject('1', '2', '4');
    assert.equal(session.queryWaiters.length, 1);
    assert(!session.busy);
    session.querying = false;
    session.busy = true;
    session.queryWaiters.splice(0).forEach((resolve) => resolve());
    await assert.rejects(supersededQuery, /changed meanwhile/);
    assert(session.busy);
    session.busy = false;
    const queryCaptureGate = deferred();
    sessionPorts.post = async () => queryCaptureGate.promise;
    session.querying = true;
    const afterQuery = session.captureProject('1', '2', '4');
    assert.equal(session.queryWaiters.length, 1);
    assert(!session.busy);
    session.querying = false;
    session.queryWaiters.splice(0).forEach((resolve) => resolve());
    await Promise.resolve();
    assert(session.busy);
    queryCaptureGate.resolve({ ...session.current, project: 'e30=' });
    await afterQuery;
    assert(!session.busy);
    const captureGate = deferred();
    sessionPorts.post = async (route, body) => {
        requests.push({ route, body });
        return captureGate.promise;
    };
    const capture = session.captureProject('1', '2', '4');
    assert(session.busy);
    // A command is refused meanwhile; an Undo waits for its turn, and has no step to take then.
    const asked = requests.length;
    assert.equal(await session.command('story-style'), null);
    const undone = session.command('undo');
    captureGate.reject(Error('Capture refused'));
    await assert.rejects(capture, /Capture refused/);
    assert.equal(await undone, null);
    assert.equal(requests.length, asked);
    assert(!session.busy);
    assert(!session.disconnected);
    const validGate = deferred();
    sessionPorts.post = async () => validGate.promise;
    const validCapture = session.captureProject('1', '2', '4');
    assert(session.busy);
    const result = { ...session.current, project: 'e30=' };
    validGate.resolve(result);
    assert.equal(await validCapture, result);
    assert(!session.busy);
    const lateGate = deferred();
    sessionPorts.post = async () => lateGate.promise;
    const lateCapture = session.captureProject('1', '2', '4');
    session.current = { ...session.current, document: '2' };
    lateGate.resolve(result);
    await assert.rejects(lateCapture, /changed meanwhile/);
    assert(!session.busy);
    assert.equal(session.current.document, '2');
    // Reading the recovery files is a read-only operation under the same session slot.
    // It cannot release someone else's work or install a publication from its reply.
    // It waits out an exchange in flight (an edit's snapshots are adopted while its exchange
    // holds the session, and no later one need follow), and reads only the revision it was asked.
    session.current = { ...s, filesGeneration: 1 };
    session.busy = true;
    const movedOn = session.queryRecoveryFiles('1', '1');
    session.current = { ...s, revision: '2', filesGeneration: 1 };
    session.busy = false;
    session.barrierWaiters.splice(0).forEach((resolve) => resolve());
    await assert.rejects(movedOn, /idle source/);
    assert(!session.busy);
    session.current = { ...s, filesGeneration: 1 };
    session.querying = true;
    const inventoryGate = deferred();
    let inventoryCalls = 0;
    sessionPorts.post = async (route) => {
        assert.equal(route, 'recovery-files');
        inventoryCalls++;
        return inventoryGate.promise;
    };
    const inventoryQuery = session.queryRecoveryFiles('1', '1');
    assert.equal(inventoryCalls, 0);
    session.querying = false;
    session.queryWaiters.splice(0).forEach((resolve) => resolve());
    await Promise.resolve();
    assert(session.busy);
    assert.equal(inventoryCalls, 1);
    const inventoryResult = {
        ...s,
        filesGeneration: 1,
        recoveryFiles: [{ path: image, bytes: png.toString('base64') }],
    };
    inventoryGate.resolve(inventoryResult);
    assert.equal(await inventoryQuery, inventoryResult);
    assert(!session.busy);
    assert.equal(session.current.artifact, null);
    assert(!session.current.recoveryFiles);
    session.busy = true;
    sessionPorts.post = async (route) => {
        assert.equal(route, 'recovery-files');
        inventoryCalls++;
        return inventoryResult;
    };
    const afterExchange = session.queryRecoveryFiles('1', '1');
    await Promise.resolve();
    assert.equal(inventoryCalls, 1, 'no read while the exchange holds the session');
    session.busy = false;
    session.barrierWaiters.splice(0).forEach((resolve) => resolve());
    assert.equal(await afterExchange, inventoryResult);
    assert.equal(inventoryCalls, 2);
    assert(!session.busy);
    const obsoleteInventory = deferred();
    sessionPorts.post = async () => obsoleteInventory.promise;
    const obsolete = session.queryRecoveryFiles('1', '1');
    session.current = { ...s, document: '2' };
    obsoleteInventory.resolve(inventoryResult);
    await assert.rejects(obsolete, /changed meanwhile/);
    assert.equal(session.current.document, '2');
    assert(!session.busy);
    const failedInventory = deferred();
    sessionPorts.post = async () => failedInventory.promise;
    const failedRead = session.queryRecoveryFiles('2', '1');
    failedInventory.reject(Error('inventory unavailable'));
    await assert.rejects(failedRead, /inventory unavailable/);
    assert(!session.busy);
    assert(!session.disconnected);
    // A library read (Repair image…, Dependencies) waits out a render however long it runs:
    // it once polled 200 times 25 ms and refused a press made during a slow render.
    // This fake render consumes the scheduled render from the source edit above.
    session.renderSchedule.consume();
    session.wantedRender = false;
    session.current = { ...s };
    session.busy = true;
    let reads = 0;
    sessionPorts.post = async (route) => {
        assert.equal(route, 'library-read');
        reads++;
        return { resource: { bytes: Buffer.from('jpeg').toString('base64') } };
    };
    const slowRender = session.readLibrary('resources/harbour.jpg');
    await new Promise((resolve) => setTimeout(resolve, 6000));
    assert.equal(reads, 0, 'no read while the render runs');
    session.busy = false;
    session.barrierWaiters.splice(0).forEach((resolve) => resolve());
    assert.equal(Buffer.from(await slowRender).toString(), 'jpeg');
    assert.equal(reads, 1);
    assert(!session.querying);
    const copyPath = 'images/copy.jpg';
    const copy = Buffer.from('jpeg').toString('base64');
    const seen = [];
    sessionPorts.post = async (route, body) => {
        seen.push(route);
        assert(session.querying);
        if (route === 'library-state')
            return { commandSchema: JSON.stringify({ assets: [{ path: copyPath }] }) };
        assert.equal(route, 'library-read');
        assert.equal(body.path, copyPath);
        return { resource: { bytes: copy } };
    };
    await session.supplyLibrary(copyPath, copy, 'copy');
    await assert.rejects(
        session.supplyLibrary(copyPath, Buffer.from('other').toString('base64'), 'copy'),
        /different file/,
    );
    assert.deepEqual(seen, ['library-state', 'library-read', 'library-state', 'library-read']);
    assert(!session.querying);
    console.log(
        'session recovery inventory ownership, existing-query ordering, failure and obsolete completion, library reads after a slow render PASS',
    );
}

// Canonical directory tooling uses held Linux directory descriptors and closed
// entry names. No package content can become a symlink, executable or lookup.
{
    const os = await import('node:os'),
        path = await import('node:path');
    const { spawnSync } = await import('node:child_process');
    const {
        readProjectDirectory,
        writeProjectDirectory,
        readProjectFile,
        writeProjectFile,
        writeOutputFile,
    } = await import('../tools/project.mjs');
    const root = temporaryDirectory('litryn-project-test-');
    try {
        const platform = Object.getOwnPropertyDescriptor(process, 'platform');
        try {
            Object.defineProperty(process, 'platform', { value: 'unqualified' });
            await assert.rejects(
                readProjectFile(path.join(root, 'absent')),
                /qualified only on Linux/,
            );
            await assert.rejects(readProjectDirectory(root), /qualified only on Linux/);
        } finally {
            Object.defineProperty(process, 'platform', platform);
        }
        const folder = path.join(root, 'project'),
            packageFile = path.join(root, 'copy.litryn-project');
        await writeProjectDirectory(folder, portable);
        assert.deepEqual(
            [...(await readProjectDirectory(folder)).entries].sort(),
            [...portable.entries].sort(),
        );
        await fs.mkdir(path.join(folder, '.git'));
        await fs.writeFile(path.join(folder, '.git', 'private'), 'not serialized');
        assert.equal((await readProjectDirectory(folder)).entries.size, portable.entries.size);
        await writeProjectFile(packageFile, await encodeProject(portable));
        assert.deepEqual(
            [...(await readProjectFile(packageFile)).entries].sort(),
            [...portable.entries].sort(),
        );
        const packageBefore = await fs.readFile(packageFile);
        await assert.rejects(writeProjectFile(packageFile, Buffer.from('replace')), /EEXIST/);
        assert.deepEqual(await fs.readFile(packageFile), packageBefore);
        await assert.rejects(writeProjectDirectory(folder, portable), /EEXIST/);
        const mutable = Buffer.from('Exact output');
        const writing = writeProjectFile(path.join(root, 'owned'), mutable);
        mutable.fill(0);
        await writing;
        assert.equal(await fs.readFile(path.join(root, 'owned'), 'utf8'), 'Exact output');
        const outside = path.join(root, 'outside');
        await fs.mkdir(outside);
        await fs.writeFile(path.join(outside, 'source.litryn'), 'untouched');
        const linkedRoot = path.join(root, 'link');
        await fs.symlink(folder, linkedRoot);
        await assert.rejects(readProjectDirectory(linkedRoot));
        await assert.rejects(writeProjectDirectory(linkedRoot, portable), /EEXIST/);
        const linkedFile = path.join(root, 'linked-file');
        await fs.symlink(packageFile, linkedFile);
        await assert.rejects(readProjectFile(linkedFile), /ELOOP/);
        await assert.rejects(writeProjectFile(linkedFile, Buffer.from('replace')), /EEXIST/);
        // Actual shared file owner: complete proof appears only after its staged
        // bytes are flushed, and a failed/competing write cannot replace a destination.
        const proof = Buffer.from('%PDF-1.7\nfixture bytes'),
            proofPath = path.join(root, 'proof.pdf');
        let staged = 0;
        const realLink = fs.link;
        try {
            fs.link = async (...args) => {
                if (args[1].endsWith('/proof.pdf')) {
                    assert.deepEqual(await fs.readFile(args[0]), proof);
                    await assert.rejects(fs.stat(proofPath), /ENOENT/);
                    staged++;
                }
                return realLink(...args);
            };
            await writeOutputFile(proofPath, proof);
            assert.equal(staged, 1);
        } finally {
            fs.link = realLink;
        }
        await assert.rejects(writeOutputFile(proofPath, Buffer.from('different')), /EEXIST/);
        assert.deepEqual(await fs.readFile(proofPath), proof);
        const failedProof = path.join(root, 'failed.pdf');
        try {
            fs.link = async (...args) => {
                if (args[1].endsWith('/failed.pdf'))
                    throw Error('Fixture proof publication refused');
                return realLink(...args);
            };
            await assert.rejects(writeOutputFile(failedProof, proof), /Fixture proof publication/);
        } finally {
            fs.link = realLink;
        }
        await assert.rejects(fs.stat(failedProof), /ENOENT/);
        assert.deepEqual(await fs.readFile(proofPath), proof);
        assert(
            !(await fs.readdir(root)).some((name) => name.startsWith('.litryn-write-')),
            'failed proof stage cleaned',
        );
        const originalOpen = fs.open;
        try {
            fs.open = async (...args) => {
                const h = await originalOpen(...args);
                if (String(args[0]).includes('/.litryn-write-')) {
                    const write = h.writeFile.bind(h);
                    h.writeFile = async (bytes) => {
                        await write(bytes.subarray(0, 3));
                        throw Error('Fixture partial write refused');
                    };
                }
                return h;
            };
            await assert.rejects(writeOutputFile(failedProof, proof), /Fixture partial write/);
        } finally {
            fs.open = originalOpen;
        }
        await assert.rejects(fs.stat(failedProof), /ENOENT/);
        assert.deepEqual(await fs.readFile(proofPath), proof);
        assert(
            !(await fs.readdir(root)).some((name) => name.startsWith('.litryn-write-')),
            'partial staging bytes never become destination',
        );
        const competing = path.join(root, 'competing.pdf');
        try {
            fs.link = async (...args) => {
                if (args[1].endsWith('/competing.pdf'))
                    await fs.writeFile(competing, 'other writer', { flag: 'wx' });
                return realLink(...args);
            };
            await assert.rejects(writeOutputFile(competing, proof), /EEXIST/);
        } finally {
            fs.link = realLink;
        }
        assert.equal(await fs.readFile(competing, 'utf8'), 'other writer');
        // An output of any size: past 16 MiB, written whole.
        const large = path.join(root, 'large-proof');
        await writeOutputFile(large, new Uint8Array(16777217).fill(7));
        const written = await fs.readFile(large);
        assert(written.length === 16777217 && written.every((b) => b === 7));
        await fs.unlink(large);
        const imagePath = portable.manifest.assets[0].path;
        await fs.rename(path.join(folder, 'assets'), path.join(root, 'saved-assets'));
        await fs.symlink(outside, path.join(folder, 'assets'));
        await assert.rejects(readProjectDirectory(folder));
        await fs.unlink(path.join(folder, 'assets'));
        await fs.rename(path.join(root, 'saved-assets'), path.join(folder, 'assets'));
        await fs.rename(path.join(folder, 'source.litryn'), path.join(root, 'saved-source'));
        await fs.symlink(path.join(outside, 'source.litryn'), path.join(folder, 'source.litryn'));
        await assert.rejects(readProjectDirectory(folder), /nonregular/);
        await fs.unlink(path.join(folder, 'source.litryn'));
        await fs.rename(path.join(root, 'saved-source'), path.join(folder, 'source.litryn'));
        await fs.rename(path.join(folder, 'source.litryn'), path.join(root, 'saved-source'));
        const fifo = spawnSync('mkfifo', [path.join(folder, 'source.litryn')], {
            encoding: 'utf8',
        });
        assert.equal(fifo.status, 0, fifo.stderr);
        await assert.rejects(readProjectDirectory(folder), /nonregular/);
        await fs.unlink(path.join(folder, 'source.litryn'));
        await fs.rename(path.join(root, 'saved-source'), path.join(folder, 'source.litryn'));
        await fs.writeFile(path.join(folder, 'SOURCE.litryn'), 'case collision');
        await assert.rejects(readProjectDirectory(folder), /unlisted/);
        await fs.unlink(path.join(folder, 'SOURCE.litryn'));
        await fs.mkdir(path.join(folder, 'assets', 'nested'));
        await assert.rejects(readProjectDirectory(folder), /unlisted/);
        await fs.rmdir(path.join(folder, 'assets', 'nested'));
        // A digest-named PNG group is no part of a project directory.
        await fs.mkdir(path.join(folder, 'resources'));
        await assert.rejects(readProjectDirectory(folder), /unlisted/);
        await fs.rmdir(path.join(folder, 'resources'));
        assert.equal(await fs.readFile(path.join(outside, 'source.litryn'), 'utf8'), 'untouched');
        const result = spawnSync(
            process.execPath,
            ['tools/project.mjs', 'pack', folder, path.join(root, 'cli.litryn-project')],
            { encoding: 'utf8' },
        );
        assert.equal(result.status, 0, result.stderr);
        assert.equal(JSON.parse(result.stdout).evaluation, false);
        const unpacked = path.join(root, 'unpacked');
        const unpack = spawnSync(
            process.execPath,
            ['tools/project.mjs', 'unpack', path.join(root, 'cli.litryn-project'), unpacked],
            { encoding: 'utf8' },
        );
        assert.equal(unpack.status, 0, unpack.stderr);
        assert.deepEqual(
            (await readProjectDirectory(unpacked)).entries,
            await readProjectEntries(portable.entries).then((p) => p.entries),
        );
        const extract = spawnSync(
            process.execPath,
            ['tools/project.mjs', 'extract-source', packageFile, path.join(root, 'exact.litryn')],
            { encoding: 'utf8' },
        );
        assert.equal(extract.status, 0, extract.stderr);
        assert.deepEqual(await fs.readFile(path.join(root, 'exact.litryn')), source);
        const repeat = spawnSync(
            process.execPath,
            ['tools/project.mjs', 'unpack', packageFile, unpacked],
            { encoding: 'utf8' },
        );
        assert.equal(repeat.status, 1);
        assert.match(repeat.stderr, /EEXIST/);
        assert.equal(
            spawnSync(process.execPath, ['tools/project.mjs', 'unknown', packageFile, unpacked], {
                encoding: 'utf8',
            }).status,
            1,
        );
        // A missing image file leaves the source available for exact extraction,
        // while the transport reports the unmet dependency without claiming layout.
        await fs.unlink(path.join(unpacked, imagePath));
        const incomplete = await readProjectDirectory(unpacked);
        assert.deepEqual(incomplete.missing, [imagePath]);
        assert.deepEqual(incomplete.entries.get('source.litryn'), source);
        // A late write failure leaves inspectable staged bytes without a manifest;
        // neither an old output nor unrelated files are removed to hide the failure.
        const partial = path.join(root, 'partial'),
            link = fs.link;
        try {
            fs.link = async (...args) => {
                if (args[1].endsWith('/project.json'))
                    throw Error('Fixture manifest write refused');
                return link(...args);
            };
            await assert.rejects(writeProjectDirectory(partial, portable), /Fixture manifest/);
        } finally {
            fs.link = link;
        }
        await assert.rejects(fs.stat(path.join(partial, 'project.json')), /ENOENT/);
        await assert.rejects(readProjectDirectory(partial), /JSON size/);
        assert.deepEqual(await fs.readFile(path.join(partial, 'source.litryn')), source);
        assert.deepEqual(await fs.readFile(packageFile), packageBefore);
        assert.equal(await fs.readFile(path.join(outside, 'source.litryn'), 'utf8'), 'untouched');
        assert(!(await fs.readdir(partial)).some((name) => name.startsWith('.litryn-write-')));
        assert(!(await fs.readdir(root)).some((name) => name.startsWith('.litryn-write-')));
    } finally {
        await fs.rm(root, { recursive: true, force: true });
    }
    console.log(
        'canonical project directory/CLI exact roundtrip, exclusive outputs, missing assets and symlink/path refusal PASS',
    );
}

// A project from another engine profile refuses visibly; no upgrade copy is
// offered. Every pre-UF1 project carries the retired publishing identity.
const projectModule = await import('../apps/editor/host/project.mjs');
assert(!('previewProjectUpgrade' in projectModule));
const prior = await writeProjectEntries({
    source,
    profile: native.profile,
    assets: [{ path: image, bytes: png }],
    fonts: fontFiles,
    licenses: [ofl],
});
const priorBytes = await encodeProject(prior);
// Only the language refuses. Another build, layout or resource identity is reported,
// and the stored project bytes never change.
const storedProfile = JSON.parse(prior.entries.get('profile.json'));
for (const [edit, identity] of [
    [(p) => (p.build.inputs = 'd'.repeat(64)), 'build'],
    [(p) => (p.layout.defaults.flowBody = { measure: '1pt', extent: '1pt' }), 'layout'],
    [(p) => (p.resources.providers.png = 'other'), 'resources'],
]) {
    const other = structuredClone(storedProfile);
    edit(other);
    assert.deepEqual(requireProjectProfile(prior, json(other)).differs, [identity]);
}
const reader = structuredClone(storedProfile);
assert.deepEqual(requireProjectProfile(prior, json(reader)).differs, []);
for (const language of [0, reader.language.version + 1]) {
    const reading = structuredClone(storedProfile);
    reading.language.version = language;
    const unsupported = await writeProjectEntries({
        source,
        profile: json(reading),
        fonts: [...prior.entries].filter(([n]) => n.startsWith('fonts/')).map(([, b]) => b),
        licenses: [...prior.entries].filter(([n]) => n.startsWith('licenses/')).map(([, b]) => b),
    });
    assert.throws(
        () => requireProjectProfile(unsupported, json(storedProfile)),
        /language version .* not supported .* nothing is migrated/,
    );
}
assert.deepEqual(JSON.parse(native.profile).layout.defaults.flowBody, {
    measure: '171.9mm',
    extent: '258.9mm',
});
assert.deepEqual(await encodeProject(prior), priorBytes);
console.log('project identities: language refuses, layout, resources and build are stated PASS');
