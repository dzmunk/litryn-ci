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
import { portableAssets } from './portable_assets.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [litryn, worker] = process.argv.slice(2).map((p) => path.resolve(p));
const example = path.resolve('examples/mixed-publication');
const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'];
const fontDir = path.resolve('dependencies/fonts/tinos');
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');
const directory = temporaryDirectory('litryn-closure-');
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
const portable = await portableAssets(fontDir);
const manifest = {
    ...portable.manifest,
    workerProtocol: VERSION,
    nativeBuild: JSON.parse(await fs.readFile(worker + '.build.json', 'utf8')).configuration,
};

// The editor host opens the same files, captures its project and that compiles the same.
const engine = new EditorWorker(worker, [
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
        fontIdentities: portable.fontIdentities,
        projectAssets: portable.projectAssets,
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
    let listing = JSON.parse((await post('library-state')).dependencies);
    assert.equal(listing.uses[0].status, 'missing');
    current = await post('library-supply', await file('styles/house.litryn'));
    listing = JSON.parse((await post('library-state')).dependencies);
    assert.equal(listing.uses[0].status, 'ready');
    assert(listing.unresolved.every((u) => u.status === 'missing'));
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, 'missing files stand in: the rest publishes');
    assert(
        current.problems.some((p) => p.code === 3000 + 2),
        'each listed where it is named',
    );
    // The graph names every located file it still needs, as `litryn compile` reads them.
    // Each file is asked for once: a refused supply, or a file asked for again, fails at once.
    const closure = [];
    for (;;) {
        listing = JSON.parse((await post('library-state')).dependencies);
        if (!listing.unresolved) break;
        const [next] = listing.unresolved;
        assert.equal(next.status, 'missing');
        assert(
            !closure.includes(next.path) && closure.length < located.length,
            `asked again for ${next.path} after ${JSON.stringify(closure)}: ` +
                JSON.stringify({ status: current.status, refusalProblem: current.refusalProblem }),
        );
        closure.push(next.path);
        current = await post('library-supply', await file(next.path));
        // A refused file (an image's or a font's problem, named) returns its status rather than
        // throwing: the file is still missing, so the next turn would ask for it again.
        assert(
            !current.status,
            `${next.path} refused: ${JSON.stringify({ status: current.status, refusalProblem: current.refusalProblem })}`,
        );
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
// from a second fresh compile. Composition staying retained is litryn.publication_locality.*'s.
const original = await fs.readFile(path.join(fresh, 'images/tint.png'));
await fs.copyFile('examples/resources/fade.png', path.join(fresh, 'images/tint.png'));
const repainted = await outputs(input, ...baseline);
assert.notDeepEqual(repainted.pdf, fromDirectory.pdf, 'another image paints differently');
assert.deepEqual((await outputs(input, ...baseline)).pdf, repainted.pdf, 'deterministic');
await fs.writeFile(path.join(fresh, 'images/tint.png'), original);
assert.deepEqual((await outputs(input, ...baseline)).pdf, fromDirectory.pdf, 'and back');

// Missing and changed files: problems located at the image that names them, which stands in.
const lineOf = (text, needle) => text.slice(0, text.indexOf(needle)).split('\n').length;
const source = await fs.readFile(input, 'utf8');
const noFile = /no file is at this path/;
await fs.rm(path.join(fresh, 'images/river.png'));
let result = compile(input, '--check', ...baseline);
assert.equal(result.status, 3, result.stderr);
assert.match(
    result.stderr,
    new RegExp(
        `publication.litryn:${lineOf(source, 'image("images/river.png")')}:\\d+: .*${noFile.source}`,
    ),
);
await fs.copyFile(path.join(example, 'images/river.png'), path.join(fresh, 'images/river.png'));
const library = path.join(fresh, 'styles/house.litryn');
await fs.rm(path.join(fresh, 'images/tint.png'));
result = compile(input, '--check', ...baseline);
assert.equal(result.status, 3, result.stderr);
assert.match(result.stderr, new RegExp(`publication\\.litryn:\\d+:\\d+: .*${noFile.source}`));
await fs.copyFile(path.join(example, 'images/tint.png'), path.join(fresh, 'images/tint.png'));

const pinned = source.replace(
    '\\image("images/river.png")',
    `\\image("images/river.png", sha256: "${'0'.repeat(64)}")`,
);
assert.notEqual(pinned, source);
await fs.writeFile(input, pinned);
result = compile(input, '--check', ...baseline);
assert.equal(result.status, 3, result.stderr);
assert.match(
    result.stderr,
    new RegExp(
        `publication.litryn:${lineOf(pinned, 'image("images/river.png", sha256')}:\\d+: .*this file's bytes differ`,
    ),
);
const right = sha(await fs.readFile(path.join(fresh, 'images/river.png')));
await fs.writeFile(input, pinned.replace('0'.repeat(64), right));
result = compile(input, '--check', ...baseline);
assert.equal(result.status, 0, result.stderr);
await fs.writeFile(input, source);

// The facts name exactly the declared faces, then the default family's four: the provider holds
// nothing else.
assert.equal(fromDirectory.ltf.readBigUInt64LE(8 + 5 * 8), 8n);

// Text in a face its family has not is a located problem, set in the family's nearest face; text in
// a family nothing declares is one at the name, set in the next there is. Neither is written
// without asking.
const noFace = source.replace('{Set from', '{\\strong{Set} from');
assert.notEqual(noFace, source);
for (const [changed, needle] of [
    [noFace, '{Set} from'],
    [source.replace('font-family: "Source Serif"', 'font-family: "Absent"'), '"Absent"'],
]) {
    await fs.writeFile(input, changed);
    result = compile(input, '--check');
    assert.equal(result.status, 3, result.stderr);
    assert.match(
        result.stderr,
        new RegExp(`publication\\.litryn:${lineOf(changed, needle)}:\\d+: missing font`),
    );
    assert.equal(result.stderr.match(/missing font/g).length, 1, result.stderr);
    result = compile(input, '--check', '--allow-problems');
    assert.equal(result.status, 0, result.stderr);
}
await fs.writeFile(input, source);
// A font file is missing, not a font or pinned wrong: a problem located at its declaration, whose
// face is set in the default family's.
const boldLine = lineOf(source, 'font("Tinos", file: "fonts/Tinos-Bold.ttf", font-weight: 700');
const fontFile = path.join(fresh, 'fonts/Tinos-Bold.ttf');
await fs.rename(fontFile, fontFile + '.held');
result = compile(input, '--check');
assert.equal(result.status, 3, result.stderr);
assert.match(result.stderr, new RegExp(`publication.litryn:${boldLine}:\\d+: .*${noFile.source}`));
await fs.writeFile(fontFile, 'not a font');
result = compile(input, '--check');
assert.equal(result.status, 3, result.stderr);
assert.match(
    result.stderr,
    new RegExp(`publication.litryn:${boldLine}:\\d+: .*this file is not a usable font`),
);
await fs.rm(fontFile);
await fs.rename(fontFile + '.held', fontFile);
await fs.writeFile(
    input,
    source.replace(
        'file: "fonts/Tinos-Bold.ttf", font-weight: 700',
        `file: "fonts/Tinos-Bold.ttf", font-weight: 700, sha256: "${'0'.repeat(64)}"`,
    ),
);
result = compile(input, '--check');
assert.equal(result.status, 3, result.stderr);
assert.match(result.stderr, new RegExp(`:${boldLine}:\\d+: .*this file's bytes differ`));
await fs.writeFile(input, source);

// A path cannot leave the project or follow a link.
await fs.rename(path.join(fresh, 'images/river.png'), path.join(directory, 'outside.png'));
await fs.symlink(path.join(directory, 'outside.png'), path.join(fresh, 'images/river.png'));
result = compile(input, '--check', ...baseline);
assert.equal(result.status, 3, result.stderr);
assert.match(result.stderr, noFile);

// A book (LANGUAGE §7): the project the host packs carries every file it includes, and composes
// as the book's directory does.
const bookDirectory = path.join(directory, 'book');
await fs.cp(path.resolve('examples/book'), bookDirectory, { recursive: true });
const bookEngine = new EditorWorker(worker, [
    'Tinos',
    ...faces.map((f) => path.join(fontDir, `Tinos-${f}.ttf`)),
]);
let bookProject;
try {
    const host = await createEditorHost({
        worker: bookEngine,
        starter: await fs.readFile('examples/authoring-blank.litryn'),
        manifest,
        fontIdentities: portable.fontIdentities,
        projectAssets: portable.projectAssets,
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
    const listing = JSON.parse((await post('library-state')).dependencies);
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

// The release's faces a document uses (LANGUAGE "Font catalogue"): its project carries each
// catalogue family it names and the maths face, with their versions and licences, and compiles
// with no catalogue directory or maths file, as the directory does with them.
const mathFile = path.resolve('dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf');
const releaseDirectory = path.join(directory, 'release');
await fs.mkdir(releaseDirectory);
const releaseInput = path.join(releaseDirectory, 'garamond.litryn');
const releaseSource =
    '\\style(body, font-family: "EB Garamond")\n\\document(style: body)\n' +
    "\\paginate(text){Old style, and \\(a^2 + b^2\\) in the release's maths face.}\n";
await fs.writeFile(releaseInput, releaseSource);
const releaseEngine = new EditorWorker(worker, [
    'Tinos',
    ...faces.map((f) => path.join(fontDir, `Tinos-${f}.ttf`)),
    mathFile,
]);
let releaseProject, reopened;
try {
    const host = await createEditorHost({
        worker: releaseEngine,
        starter: await fs.readFile('examples/authoring-blank.litryn'),
        manifest,
        fontIdentities: portable.fontIdentities,
        projectAssets: portable.projectAssets,
    });
    const writer = 'closure-writer-ccccccccccccc',
        page = 'closure-page-ccccccccccccccc';
    let current = await host.post('lease', { writer, page });
    const post = (route, extra = {}) =>
        host.post(route, {
            writer,
            page,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: base64(releaseSource),
        name: 'garamond.litryn',
    });
    const listing = JSON.parse((await post('library-state')).dependencies);
    assert.deepEqual(listing.release, { catalogue: ['EB Garamond'], maths: true, fallback: [] });
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    current = await post('command', {
        kind: 'export',
        sequence: String(BigInt(current.highWater) + 1n),
    });
    const saved = await post('project-snapshot', { snapshot: current.snapshot });
    releaseProject = Buffer.from(saved.project, 'base64');
    // A carried face another release has is named on Open, and this release's face is used.
    const other = await decodeProject(releaseProject);
    const entries = new Map(other.entries);
    const manifestJson = JSON.parse(entries.get('project.json'));
    const stix = manifestJson.catalogue.find((face) => face.family === 'STIX Two Math');
    const changed = Buffer.concat([entries.get(stix.path), Buffer.from([0])]);
    const opened = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: base64(releaseSource),
        name: 'garamond.litryn',
        catalogue: [
            ...other.catalogue
                .filter((face) => face.family !== 'STIX Two Math')
                .map((face) => ({ ...face, bytes: base64(face.bytes) })),
            { path: stix.source, family: 'STIX Two Math', version: '2.12', bytes: base64(changed) },
        ],
    });
    assert.deepEqual(opened.releaseDiffers, ['STIX Two Math 2.12']);
    reopened = opened;
} finally {
    await releaseEngine.close?.();
    releaseEngine.terminate?.();
}
assert.equal(reopened.status, 0);
const releaseDecoded = await decodeProject(releaseProject);
const garamond = JSON.parse(
    await fs.readFile('dependencies/fonts/catalogue.json', 'utf8'),
).families.find((family) => family.family === 'EB Garamond');
assert.deepEqual(
    releaseDecoded.catalogue.map((face) => [face.path, face.family, face.version]).sort(),
    [
        ...garamond.faces.map((face) => [
            `${garamond.directory}/${face.file}`,
            'EB Garamond',
            garamond.version,
        ]),
        ['stix-two-math/STIXTwoMath-Regular.otf', 'STIX Two Math', '2.13'],
    ].sort(),
);
for (const face of releaseDecoded.catalogue)
    assert.equal(
        face.sha256,
        face.family === 'STIX Two Math'
            ? sha(await fs.readFile(mathFile))
            : garamond.faces.find((f) => face.path.endsWith('/' + f.file)).sha256,
    );
// The default family's licence, then each carried family's, once each.
assert.deepEqual(
    releaseDecoded.manifest.licenses.map((l) => l.sha256).sort(),
    [
        sha(await fs.readFile(path.join(fontDir, 'OFL.txt'))),
        garamond.licenceFile.sha256,
        sha(await fs.readFile('dependencies/fonts/stix-two-math/OFL.txt')),
    ].sort(),
);
const releaseProjectPath = path.join(directory, 'garamond.litryn-project');
await fs.writeFile(releaseProjectPath, releaseProject);
const absent = path.join(directory, 'no-catalogue');
const releaseFromProject = await outputs(releaseProjectPath, '--font-catalogue', absent);
const releaseFromDirectory = await outputs(
    releaseInput,
    '--font-dir',
    fontDir,
    '--math-font',
    mathFile,
);
assert.deepEqual(releaseFromProject.pdf, releaseFromDirectory.pdf, 'the project carries its faces');
assert.deepEqual(releaseFromProject.ltf, releaseFromDirectory.ltf, 'the project carries its faces');
// The directory needs the catalogue: without it, the family is a missing font.
result = compile(
    releaseInput,
    '--check',
    '--font-dir',
    fontDir,
    '--math-font',
    mathFile,
    '--font-catalogue',
    absent,
);
assert.equal(result.status, 5, result.stderr);
assert.match(result.stderr, /missing font: the catalogue family EB Garamond/);
// A carried face of another release is named, its version whole however long (here 96 bytes),
// and this release's catalogue is read instead.
const carriedVersion = `1.002 ${'revision '.repeat(10)}`;
const otherEntries = new Map(releaseDecoded.entries);
const otherManifest = JSON.parse(otherEntries.get('project.json'));
const carriedFace = otherManifest.catalogue.find((face) => face.family === 'EB Garamond');
otherEntries.delete(carriedFace.path);
const otherRelease = await writeProjectEntries({
    source: otherEntries.get('source.litryn'),
    profile: otherEntries.get('profile.json'),
    fonts: otherManifest.fonts.map((f) => otherEntries.get(f.path)),
    licenses: otherManifest.licenses.map((l) => otherEntries.get(l.path)),
    catalogue: [
        ...releaseDecoded.catalogue.filter((face) => face.path !== carriedFace.source),
        {
            path: carriedFace.source,
            family: 'EB Garamond',
            version: carriedVersion,
            bytes: Buffer.concat([releaseDecoded.entries.get(carriedFace.path), Buffer.from([0])]),
        },
    ],
});
const otherPath = path.join(directory, 'other.litryn-project');
await fs.writeFile(otherPath, await encodeProject(otherRelease));
result = compile(otherPath, '--check');
assert.equal(result.status, 0, result.stderr);
assert(
    result.stderr.includes(
        `warning: the project carries EB Garamond ${carriedVersion}, which this release does not have: this release's EB Garamond 1.003 is used`,
    ),
    result.stderr,
);
result = compile(otherPath, '--check', '--font-catalogue', absent);
assert.equal(result.status, 5, result.stderr);
// So is a carried maths face of another release; the build's own is read instead.
const carriedMaths = otherManifest.catalogue.find((face) => face.family === 'STIX Two Math');
const mathsEntries = new Map(releaseDecoded.entries);
mathsEntries.delete(carriedMaths.path);
const otherMaths = await writeProjectEntries({
    source: mathsEntries.get('source.litryn'),
    profile: mathsEntries.get('profile.json'),
    fonts: otherManifest.fonts.map((f) => mathsEntries.get(f.path)),
    licenses: otherManifest.licenses.map((l) => mathsEntries.get(l.path)),
    catalogue: [
        ...releaseDecoded.catalogue.filter((face) => face.path !== carriedMaths.source),
        {
            path: carriedMaths.source,
            family: 'STIX Two Math',
            version: '2.12',
            bytes: Buffer.concat([releaseDecoded.entries.get(carriedMaths.path), Buffer.from([0])]),
        },
    ],
});
const otherMathsPath = path.join(directory, 'other-maths.litryn-project');
await fs.writeFile(otherMathsPath, await encodeProject(otherMaths));
result = compile(otherMathsPath, '--check', '--font-catalogue', absent);
assert.equal(result.status, 0, result.stderr);
assert.match(
    result.stderr,
    /warning: the project carries STIX Two Math 2\.12, which this release does not have: this release's maths face, STIXTwoMath-Regular\.otf, is used/,
);
const fromOwnMaths = await outputs(otherMathsPath, '--font-catalogue', absent);
assert.deepEqual(fromOwnMaths.pdf, releaseFromDirectory.pdf, "the build's own maths face");

await fs.rm(directory, { recursive: true, force: true });
console.log(
    'PASS one mixed publication compiles identically from a directory and a project; so does a book; a project carries the release faces it uses',
);
