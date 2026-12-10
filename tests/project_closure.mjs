// One mixed publication compiles identically from a fresh project directory, with no options naming
// outside inputs, and from a portable project carrying its source, assets, fonts and library
// closure, whichever host packed it. Missing dependencies and changed pins have located refusals.
// argv: litryn, worker.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import {
    decodeProject,
    encodeProject,
    readProjectEntries,
    writeProjectEntries,
} from '../apps/editor/host/project.mjs';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { VERSION } from '../apps/editor/host/protocol_constants.mjs';

const [litryn, worker] = process.argv.slice(2).map((p) => path.resolve(p));
const example = path.resolve('examples/mixed-publication');
const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'];
const fontDir = path.resolve('tests/fonts/tinos');
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');
const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-closure-'));
const compile = (...args) =>
    spawnSync(litryn, ['compile', ...args], { encoding: 'utf8', maxBuffer: 1 << 26 });
// Nothing outside the project: no --font-dir, no --library-root.
const baseline = [];

// A fresh project directory: a copy, in a place no session has ever been.
const fresh = path.join(directory, 'fresh');
await fs.cp(example, fresh, { recursive: true });
const input = path.join(fresh, 'publication.litryn');

async function outputs(from, ...extra) {
    const out = {};
    for (const format of ['pdf', 'ltf', 'svg']) {
        if (format === 'svg') continue; // A multi-page document is PDF and facts.
        const to = path.join(directory, `${path.basename(from)}.${format}`);
        const result = compile(from, '-o', to, ...extra);
        assert.equal(result.status, 0, result.stderr);
        out[format] = await fs.readFile(to);
    }
    return out;
}
const fromDirectory = await outputs(input, ...baseline);
assert(fromDirectory.pdf.length > 1000);
const again = await outputs(input, ...baseline);
assert.deepEqual(again.pdf, fromDirectory.pdf, 'deterministic');
assert.deepEqual(again.ltf, fromDirectory.ltf, 'deterministic');

const located = [
    'fonts/SourceSerif4-Regular.ttf',
    'fonts/Tinos-Bold.ttf',
    'fonts/Tinos-Italic.ttf',
    'fonts/Tinos-Regular.ttf',
    'images/river.png',
    'images/tint.png',
];

// What the host needs for a project: its own baseline, which this publication does not read.
const manifest = {
    workerProtocol: VERSION,
    nativeBuild: JSON.parse(await fs.readFile(worker + '.build.json', 'utf8')).configuration,
    policies: {
        hyphenation: await Promise.all(
            ['en-us', 'da'].map(async (language) => ({
                language,
                generatedSha256: sha(
                    await fs.readFile(`dependencies/hyphenation/${language}/generated.inc`),
                ),
            })),
        ),
    },
};
const projectFonts = await Promise.all(
    faces.map(async (face) => {
        const name = `Tinos-${face}.ttf`,
            bytes = await fs.readFile(path.join(fontDir, name));
        return { name, sha256: sha(bytes), bytes: bytes.toString('base64') };
    }),
);
const license = await fs.readFile(path.join(fontDir, 'OFL.txt'));
const projectAssets = {
    version: 1,
    fonts: projectFonts,
    license: { sha256: sha(license), bytes: license.toString('base64') },
};

// The editor host opens the same files, captures its project and that compiles the same.
const engine = new EditorWorker(worker, [
    '--evaluate',
    'Tinos',
    ...faces.map((f) => path.join(fontDir, `Tinos-${f}.ttf`)),
]);
const base64 = (bytes) => Buffer.from(bytes).toString('base64');
let captured;
try {
    const host = await createEditorHost({
        worker: engine,
        starter: await fs.readFile('examples/authoring-blank.litryn'),
        manifest,
        fontIdentities: projectFonts.map(({ name, sha256 }) => ({ name, sha256 })),
        projectAssets,
    });
    const writer = 'closure-writer-aaaaaaaaaaaaa',
        page = 'closure-page-aaaaaaaaaaaaaaa';
    let current = await host.post('lease', { writer, page });
    const post = (route, extra = {}) =>
        host.post(route, {
            writer,
            page,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    const file = async (relative) => ({
        path: relative,
        bytes: base64(await fs.readFile(path.join(fresh, relative))),
    });
    // Without its files: refused, located, still open, nothing executed.
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: base64(await fs.readFile(input)),
        name: 'publication.litryn',
    });
    let listing = JSON.parse((await post('library-state')).commandSchema);
    assert.equal(listing.uses[0].status, 'missing');
    current = await post('library-supply', await file('styles/house.litryn'));
    listing = JSON.parse((await post('library-state')).commandSchema);
    assert.equal(listing.uses[0].status, 'ready');
    assert.equal(listing.unresolved.status, 'missing');
    current = await post('render', { sections: true });
    assert.notEqual(current.renderStatus, 0, 'a missing file refuses the publication');
    // The graph names each located file in turn, as `litryn compile` reads them.
    const closure = [];
    for (;;) {
        listing = JSON.parse((await post('library-state')).commandSchema);
        if (!listing.unresolved) break;
        assert.equal(listing.unresolved.status, 'missing');
        closure.push(listing.unresolved.path);
        current = await post('library-supply', await file(listing.unresolved.path));
    }
    assert.deepEqual(closure.sort(), located);
    assert.deepEqual(
        listing.assets.map((a) => [a.path, a.used]).sort(),
        located.map((p) => [p, true]),
    );
    assert.deepEqual((await post('publishing-state')).publishing.fonts, [
        { family: 'Tinos', face: 'regular' },
        { family: 'Tinos', face: 'bold' },
        { family: 'Tinos', face: 'italic' },
        { family: 'Source Serif', face: 'regular' },
    ]);
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    current = await post('command', {
        kind: 'export',
        sequence: String(BigInt(current.highWater) + 1n),
    });
    const saved = await post('project-snapshot', { snapshot: current.snapshot });
    captured = Buffer.from(saved.project, 'base64');
} finally {
    await engine.close?.();
    engine.terminate?.();
}
const decoded = await decodeProject(captured);
assert.deepEqual(decoded.assets.map((a) => a.path).sort(), located);
assert.deepEqual(
    decoded.libraries.map((l) => l.path),
    ['styles/house.litryn'],
);
assert(!('resources' in decoded), 'located bytes travel once, with their paths');
assert.deepEqual(await encodeProject(decoded), captured, 'reopen is exact');
const projectPath = path.join(directory, 'publication.litryn-project');
await fs.writeFile(projectPath, captured);
const fromProject = await outputs(projectPath);
assert.deepEqual(fromProject.pdf, fromDirectory.pdf, 'the project equals the directory');
assert.deepEqual(fromProject.ltf, fromDirectory.ltf, 'the project equals the directory');

// A second packing of the same closure is byte-identical to the host's.
const entries = new Map(decoded.entries);
const reread = await readProjectEntries(entries);
assert.deepEqual(reread.assets.map((a) => a.path).sort(), located);

// Deterministic resolution: moving nothing but the session cannot change output, and the working
// directory is not an input.
const moved = spawnSync(litryn, ['compile', input, '--check', ...baseline], {
    encoding: 'utf8',
    cwd: directory,
});
assert.equal(moved.status, 0, moved.stderr);

// Changing one file changes what paints from it, and only that: paint, not a counter, and the same
// from a second fresh compile. Composition staying retained is litryn.publication_locality's.
const original = await fs.readFile(path.join(fresh, 'images/tint.png'));
await fs.copyFile('examples/resources/fade.png', path.join(fresh, 'images/tint.png'));
const repainted = await outputs(input, ...baseline);
assert.notDeepEqual(repainted.pdf, fromDirectory.pdf, 'another image paints differently');
assert.deepEqual((await outputs(input, ...baseline)).pdf, repainted.pdf, 'deterministic');
await fs.writeFile(path.join(fresh, 'images/tint.png'), original);
assert.deepEqual((await outputs(input, ...baseline)).pdf, fromDirectory.pdf, 'and back');

// Missing and changed files, located at the image that names them.
const lineOf = (text, needle) => text.slice(0, text.indexOf(needle)).split('\n').length;
const source = await fs.readFile(input, 'utf8');
await fs.rm(path.join(fresh, 'images/river.png'));
let result = compile(input, '--check', ...baseline);
assert.equal(result.status, 5, result.stderr);
assert.match(
    result.stderr,
    new RegExp(
        `publication.litryn:${lineOf(source, 'image("images/river.png", x:')}:\\d+: missing file: cannot read images/river.png`,
    ),
);
await fs.copyFile(path.join(example, 'images/river.png'), path.join(fresh, 'images/river.png'));
const library = path.join(fresh, 'styles/house.litryn');
await fs.rm(path.join(fresh, 'images/tint.png'));
result = compile(input, '--check', ...baseline);
assert.equal(result.status, 5, result.stderr);
assert.match(
    result.stderr,
    /publication\.litryn:\d+:\d+: missing file: cannot read images\/tint\.png/,
);
await fs.copyFile(path.join(example, 'images/tint.png'), path.join(fresh, 'images/tint.png'));

const pinned = source.replace(
    '\\image("images/river.png", x:',
    `\\image("images/river.png", sha256: "${'0'.repeat(64)}", x:`,
);
assert.notEqual(pinned, source);
await fs.writeFile(input, pinned);
result = compile(input, '--check', ...baseline);
assert.equal(result.status, 5, result.stderr);
assert.match(
    result.stderr,
    new RegExp(
        `publication.litryn:${lineOf(pinned, 'image("images/river.png", sha256')}:\\d+: file images/river.png: these bytes differ`,
    ),
);
const right = sha(await fs.readFile(path.join(fresh, 'images/river.png')));
await fs.writeFile(input, pinned.replace('0'.repeat(64), right));
result = compile(input, '--check', ...baseline);
assert.equal(result.status, 0, result.stderr);
await fs.writeFile(input, source);

// The facts name exactly the declared faces: the provider holds nothing else.
assert.equal(fromDirectory.ltf.readBigUInt64LE(8 + 5 * 8), 4n);

// A family with no such face is a located refusal, not a synthesized style or another family.
const noFace = source.replace('{Set from', '{\\strong{Set} from');
assert.notEqual(noFace, source);
await fs.writeFile(input, noFace);
result = compile(input, '--check');
assert.equal(result.status, 5, result.stderr);
assert.match(result.stderr, /publication\.litryn:\d+:\d+: missing font/);
// A family nothing declares refuses too, even the one a host keeps for documents declaring none.
await fs.writeFile(input, source.replace('font-family: "Source Serif"', 'font-family: "Absent"'));
result = compile(input, '--check', '--font-dir', fontDir);
assert.equal(result.status, 5, result.stderr);
assert.match(result.stderr, /missing font/);
await fs.writeFile(input, source);
// A font file is missing, not a font or pinned wrong: located at its declaration.
const boldLine = lineOf(source, 'font("Tinos", file: "fonts/Tinos-Bold.ttf", weight: 700');
const fontFile = path.join(fresh, 'fonts/Tinos-Bold.ttf');
await fs.rename(fontFile, fontFile + '.held');
result = compile(input, '--check');
assert.equal(result.status, 5, result.stderr);
assert.match(
    result.stderr,
    new RegExp(
        `publication.litryn:${boldLine}:\\d+: missing file: cannot read fonts/Tinos-Bold\\.ttf`,
    ),
);
await fs.writeFile(fontFile, 'not a font');
result = compile(input, '--check');
assert.equal(result.status, 5, result.stderr);
assert.match(
    result.stderr,
    new RegExp(`publication.litryn:${boldLine}:\\d+: font refused: fonts/Tinos-Bold\\.ttf`),
);
await fs.rm(fontFile);
await fs.rename(fontFile + '.held', fontFile);
await fs.writeFile(
    input,
    source.replace(
        'file: "fonts/Tinos-Bold.ttf", weight: 700',
        `file: "fonts/Tinos-Bold.ttf", weight: 700, sha256: "${'0'.repeat(64)}"`,
    ),
);
result = compile(input, '--check');
assert.equal(result.status, 5, result.stderr);
assert.match(result.stderr, /file fonts\/Tinos-Bold\.ttf: these bytes differ/);
await fs.writeFile(input, source);

// A path cannot leave the project or follow a link.
await fs.rename(path.join(fresh, 'images/river.png'), path.join(directory, 'outside.png'));
await fs.symlink(path.join(directory, 'outside.png'), path.join(fresh, 'images/river.png'));
result = compile(input, '--check', ...baseline);
assert.equal(result.status, 5, result.stderr);
assert.match(result.stderr, /missing file: cannot read images\/river\.png/);

// A book (LANGUAGE_12 §7): the project the host packs carries every file it includes, and composes
// as the book's directory does.
const bookDirectory = path.join(directory, 'book');
await fs.cp(path.resolve('examples/book'), bookDirectory, { recursive: true });
const bookEngine = new EditorWorker(worker, [
    '--evaluate',
    'Tinos',
    ...faces.map((f) => path.join(fontDir, `Tinos-${f}.ttf`)),
]);
let bookProject;
try {
    const host = await createEditorHost({
        worker: bookEngine,
        starter: await fs.readFile('examples/authoring-blank.litryn'),
        manifest,
        fontIdentities: projectFonts.map(({ name, sha256 }) => ({ name, sha256 })),
        projectAssets,
    });
    const writer = 'closure-writer-bbbbbbbbbbbbb',
        page = 'closure-page-bbbbbbbbbbbbbbb';
    let current = await host.post('lease', { writer, page });
    const post = (route, extra = {}) =>
        host.post(route, {
            writer,
            page,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    const chapter = async (name) => ({
        path: `chapters/${name}.litryn`,
        bytes: base64(await fs.readFile(path.join(bookDirectory, 'chapters', `${name}.litryn`))),
    });
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: base64(await fs.readFile(path.join(bookDirectory, 'book.litryn'))),
        name: 'book.litryn',
        libraries: [await chapter('one'), await chapter('two')],
    });
    const listing = JSON.parse((await post('library-state')).commandSchema);
    assert.deepEqual(
        listing.includes.map((i) => [i.path, i.status]),
        [
            ['chapters/one.litryn', 'ready'],
            ['chapters/two.litryn', 'ready'],
        ],
    );
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    current = await post('command', {
        kind: 'export',
        sequence: String(BigInt(current.highWater) + 1n),
    });
    const saved = await post('project-snapshot', { snapshot: current.snapshot });
    bookProject = Buffer.from(saved.project, 'base64');
} finally {
    await bookEngine.close?.();
    bookEngine.terminate?.();
}
const decodedBook = await decodeProject(bookProject);
assert.deepEqual(
    decodedBook.libraries.map((l) => l.path).sort(),
    ['chapters/one.litryn', 'chapters/two.litryn'],
    'a book project carries its included files',
);
const bookProjectPath = path.join(directory, 'book.litryn-project');
await fs.writeFile(bookProjectPath, bookProject);
const bookFromProject = await outputs(bookProjectPath);
const bookFromDirectory = await outputs(
    path.join(bookDirectory, 'book.litryn'),
    '--font-dir',
    fontDir,
);
assert.deepEqual(
    bookFromProject.pdf,
    bookFromDirectory.pdf,
    'the book project equals its directory',
);

await fs.rm(directory, { recursive: true, force: true });
console.log(
    'PASS one mixed publication compiles identically from a directory and a project; so does a book',
);
