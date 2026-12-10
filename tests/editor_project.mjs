// Independent package admission and exact-byte controls; no mirrored parser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { createHash } from 'node:crypto';
import {
    readProjectEntries,
    writeProjectEntries,
    encodeProject,
    decodeProject,
    requireProjectProfile,
    PROJECT_LIMIT,
    base64Text,
} from '../apps/editor/host/project.mjs';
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
const font = await fs.readFile('tests/fonts/tinos/Tinos-Regular.ttf');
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
// No entry size ceiling (ROADMAP D11): a large entry is refused only for not being its pinned bytes.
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
                    .replace('"version": 4', '"version": 4, "version": 4'),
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
// A large entry is refused only for not being its pinned bytes (ROADMAP D11: no size ceiling).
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
    faces.map((f) => fs.readFile(`tests/fonts/tinos/Tinos-${f}.ttf`)),
);
const ofl = await fs.readFile('tests/fonts/tinos/OFL.txt');
const assets = {
    version: 1,
    fonts: fontFiles.map((bytes, i) => ({
        name: `Tinos-${faces[i]}.ttf`,
        sha256: hash(bytes),
        bytes: bytes.toString('base64'),
    })),
    license: { sha256: hash(ofl), bytes: ofl.toString('base64') },
};
const identities = assets.fonts.map(({ name, sha256 }) => ({ name, sha256 }));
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
        hyphenation: ['en-us', 'da'].map((language) => ({
            language,
            generatedSha256: 'b'.repeat(64),
        })),
    },
};
const native = await projectProfile(manifest, identities, 'Tinos', assets);
const wasmManifest = structuredClone(manifest);
wasmManifest.nativeBuild.providers.luaProvider = 'lua51';
wasmManifest.nativeBuild.compiler = { id: 'Clang' };
wasmManifest.workerSha256 = 'c'.repeat(64);
assert.deepEqual(
    (await projectProfile(wasmManifest, identities, 'Tinos', assets)).profile,
    native.profile,
);
assert.deepEqual(native.fonts, fontFiles);
assert.deepEqual(native.licenses, [ofl]);
await assert.rejects(projectProfile({}, identities, 'Tinos', assets), /layout identity/);
await assert.rejects(projectProfile(manifest, identities, 'Custom', assets), /pinned Tinos/);
for (const field of ['harfbuzz', 'harfbuzzEnabled', 'luajit', 'luaProvider', 'liang', 'png']) {
    const changed = structuredClone(manifest);
    changed.nativeBuild.providers[field] = 'unknown';
    await assert.rejects(
        projectProfile(changed, identities, 'Tinos', assets),
        /pinned editor providers/,
    );
}
const otherFont = structuredClone(identities);
otherFont[0].sha256 = 'd'.repeat(64);
await assert.rejects(projectProfile(manifest, otherFont, 'Tinos', assets), /font mismatch/);
const corrupted = structuredClone(assets);
corrupted.fonts[0].bytes = corrupted.fonts[0].bytes.slice(0, -4) + 'AAAA';
await assert.rejects(
    projectProfile(manifest, identities, 'Tinos', corrupted),
    /font bytes mismatch/,
);
const absentLicense = structuredClone(assets);
delete absentLicense.license;
await assert.rejects(
    projectProfile(manifest, identities, 'Tinos', absentLicense),
    /license unavailable/,
);
const mismatchedLicense = structuredClone(assets);
mismatchedLicense.license.sha256 = 'd'.repeat(64);
await assert.rejects(
    projectProfile(manifest, identities, 'Tinos', mismatchedLicense),
    /license mismatch/,
);
const layoutChanged = structuredClone(manifest);
layoutChanged.nativeBuild.layoutInputs = 'e'.repeat(64);
assert.notDeepEqual(
    (await projectProfile(layoutChanged, identities, 'Tinos', assets)).profile,
    native.profile,
);
const hyphenChanged = structuredClone(manifest);
hyphenChanged.policies.hyphenation[0].generatedSha256 = 'e'.repeat(64);
assert.notDeepEqual(
    (await projectProfile(hyphenChanged, identities, 'Tinos', assets)).profile,
    native.profile,
);
const portable = await writeProjectEntries({
    source,
    ...native,
    assets: [{ path: image, bytes: png }],
});
requireProjectProfile(portable, native.profile);
console.log(
    'project profile pinned fonts/providers, independent host/runtime identity and refusal PASS',
);

// Execute the actual file owner with deferred file/native adapters. Admission,
// barriers and late-save acknowledgement remain production code.
const { buildSync } = await import('../apps/editor/node_modules/esbuild/lib/main.js');
const bundle = buildSync({
    entryPoints: ['apps/editor/src/file_operations.ts'],
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
});
const { createFileOperations } = await import(
    'data:text/javascript;base64,' + Buffer.from(bundle.outputFiles[0].contents).toString('base64')
);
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
globalThis.setTimeout = (fn, ms) => {
    assert.equal(ms, 60000);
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
    projectProfile: native.profile.toString('base64'),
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
    current: fresh(),
    busy: false,
    pending: [],
    sourceComposition: false,
    continuation: { recovery: '', recoveryActions: [] },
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
    compositionStart: null,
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
const owner = createFileOperations(ports);
try {
    const packageBytes = await encodeProject(portable);
    query = deferred();
    const saving = owner.save(true, true);
    while (!posts.length) await Promise.resolve();
    assert(ports.busy);
    assert(owner.saving);
    const captured = { ...ports.current, project: packageBytes.toString('base64') };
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
    assert(messages.at(-1).includes('Project download requested'));
    // A late old-document copy may finish, but it must never mark the new document.
    commands = [];
    posts = [];
    ports.current = fresh();
    query = deferred();
    const oldSave = owner.save(true, true);
    while (!posts.length) await Promise.resolve();
    const oldCapture = { ...ports.current, project: packageBytes.toString('base64') };
    ports.current = { ...fresh(), document: '2' };
    query.resolve(oldCapture);
    await oldSave;
    assert.deepEqual(
        commands.map((c) => c.kind),
        ['export'],
    );
    assert(messages.at(-1).includes('Earlier document copy completed'));
    // Failed capture does not download, mark, retain busy or suppress source input.
    ports.current = fresh();
    commands = [];
    posts = [];
    query = deferred();
    const count = downloads.length;
    const badSave = owner.save(true, true);
    while (!posts.length) await Promise.resolve();
    query.reject(Error('Fixture missing resource'));
    await badSave;
    assert.equal(downloads.length, count);
    assert.deepEqual(
        commands.map((c) => c.kind),
        ['export'],
    );
    assert(!ports.busy);
    assert(!owner.saving);
    assert(messages.at(-1).includes('Fixture missing resource'));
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
            messages.some((m) => m.includes(image) && m.includes('unchanged')),
            messages,
        );
        assert(!messages.some((m) => m.startsWith('Opened')));
    }
    ports.current = fresh();
    posts = [];
    const delayed = open('Late.litryn-project', packageBytes);
    ports.current = { ...fresh(), revision: '4' };
    delayed.resolve(packageBytes);
    await settle();
    assert.equal(posts.length, 0);
    assert(messages.at(-1).includes('Document changed'));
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
    ports.current = { ...fresh(), projectProfile: Buffer.from('{}').toString('base64') };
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
        entryPoints: ['apps/editor/src/session.ts'],
        bundle: true,
        platform: 'node',
        format: 'esm',
        write: false,
    });
    const fileDocument = globalThis.document;
    delete globalThis.document;
    const { createSession } = await import(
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
    const session = createSession(sessionPorts);
    Object.defineProperties(sessionPorts, Object.getOwnPropertyDescriptors(session));
    session.current = s;
    const files = createFileOperations(sessionPorts);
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
        await assert.rejects(session.captureProject('1', '2', '4'), /source work is pending/);
        if (blocked === 'composition') sessionPorts.sourceComposition = false;
        else {
            assert(session[blocked]);
            session[blocked] = false;
        }
    }
    await assert.rejects(session.captureProject('1', '1', '4'), /checkpoint changed/);
    // Export adoption can immediately refresh formats. Capture waits for that
    // existing query, but cannot take a source slot that starts as it finishes.
    session.querying = true;
    const supersededQuery = session.captureProject('1', '2', '4');
    assert.equal(session.queryWaiters.length, 1);
    assert(!session.busy);
    session.querying = false;
    session.busy = true;
    session.queryWaiters.splice(0).forEach((resolve) => resolve());
    await assert.rejects(supersededQuery, /source work is pending/);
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
    assert.equal(await session.command('undo'), null);
    captureGate.reject(Error('Capture refused'));
    await assert.rejects(capture, /Capture refused/);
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
    await assert.rejects(lateCapture, /Document changed/);
    assert(!session.busy);
    assert.equal(session.current.document, '2');
    // Reading the recovery files is a read-only operation under the same session slot.
    // It cannot release someone else's work or install a publication from its reply.
    session.current = { ...s, filesGeneration: 1 };
    session.busy = true;
    await assert.rejects(session.queryRecoveryFiles('1', '1'), /idle source/);
    assert(session.busy);
    session.busy = false;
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
    const obsoleteInventory = deferred();
    sessionPorts.post = async () => obsoleteInventory.promise;
    const obsolete = session.queryRecoveryFiles('1', '1');
    session.current = { ...s, document: '2' };
    obsoleteInventory.resolve(inventoryResult);
    await assert.rejects(obsolete, /source changed/);
    assert.equal(session.current.document, '2');
    assert(!session.busy);
    const failedInventory = deferred();
    sessionPorts.post = async () => failedInventory.promise;
    const failedRead = session.queryRecoveryFiles('2', '1');
    failedInventory.reject(Error('inventory unavailable'));
    await assert.rejects(failedRead, /inventory unavailable/);
    assert(!session.busy);
    assert(!session.disconnected);
    console.log(
        'session recovery inventory ownership, existing-query ordering, failure and obsolete completion PASS',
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
    const root = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-project-test-'));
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
        await assert.rejects(
            writeOutputFile(path.join(root, 'too-large'), new Uint8Array(16777217)),
            /output bytes limit/,
        );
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
    measure: '324pt',
    extent: '540pt',
});
assert.deepEqual(await encodeProject(prior), priorBytes);
console.log('project identities: language refuses, layout, resources and build are stated PASS');
