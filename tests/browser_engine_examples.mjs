// The browser engine sets every bundled example exactly as the native worker does: each example
// (with trust, so its Lua runs) is opened in two editor hosts, one over the native worker and one
// over the Wasm module the browser runs, instantiated as apps/editor/browser/engine.mjs does it
// (the base faces written into its file system; the maths face, each hyphenation pack and each
// script's word list given when first asked for, as the release's files, each asked for once).
// Both are given the same faces: the catalogue's, and the release fallback's from the font bundle
// where `tools/font_catalogue.py fetch` wrote it (LITRYN_FONT_BUNDLE, or its place in the user's
// cache), the native worker by name and the Wasm module as the browser app serves them; with no
// bundle there, neither has them. A current publication's proof PDF is byte-identical; a document
// whose pages wait reports the same problems. `--time` also prints, for each example, the browser
// engine's time to open it, grant trust and make its first publication.
//
//   node tests/browser_engine_examples.mjs <native worker> <litryn_editor_worker.mjs> [--time]
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { ProtocolWorker } from '../apps/editor/host/protocol_stream.mjs';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { VERSION } from '../apps/editor/host/protocol_constants.mjs';
import { portableAssets } from './portable_assets.mjs';

const args = process.argv.slice(2);
const time = args.includes('--time');
const [nativeWorker, wasmModule] = args
    .filter((arg) => arg !== '--time')
    .map((p) => path.resolve(p));
const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) => `Tinos-${f}.ttf`);
const fontDir = path.resolve('dependencies/fonts/tinos');
const mathFont = path.resolve('dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf');
const portable = await portableAssets();
const nativeBuild = JSON.parse(fs.readFileSync(nativeWorker + '.build.json', 'utf8')).configuration;
// The release fallback's faces (dependencies/fonts/fallback.json) as apps/editor/build.mjs lists
// them, a collection's file once, when the font bundle is there; each catalogue face's file.
const fallback = JSON.parse(fs.readFileSync('dependencies/fonts/fallback.json', 'utf8'));
const bundle = path.resolve(
    process.env.LITRYN_FONT_BUNDLE ||
        path.join(os.homedir(), '.cache/litryn/font-bundle-' + fallback.bundle),
);
const bundled = fs.existsSync(bundle) ? fallback.families : [];
const fallbackFaces = bundled.flatMap((family) =>
    [...new Map(family.faces.map((face) => [face.file, face])).values()].map((face) => ({
        path: `${family.directory}/${face.file}`,
        name: 'catalogue-' + face.file,
        sha256: face.sha256,
        family: family.family,
        version: family.version,
        license: {
            name: `catalogue-${family.directory}-${family.licenceFile.file}`,
            sha256: family.licenceFile.sha256,
        },
    })),
);
const served = new Map([
    ...portable.manifest.catalogue.map((face) => [
        face.path,
        path.join('dependencies/fonts', face.path),
    ]),
    ...fallbackFaces.map((face) => [face.path, path.join(bundle, face.path)]),
]);
const manifest = {
    ...portable.manifest,
    catalogue: [...portable.manifest.catalogue, ...fallbackFaces],
    policies: {
        ...portable.manifest.policies,
        fonts: [
            ...portable.manifest.policies.fonts,
            ...bundled.map(({ family, version }) => ({ family, kind: 'fallback', version })),
        ],
    },
    workerProtocol: VERSION,
    nativeBuild,
};

// The Wasm module in Node: called, not read from, as the browser's dedicated worker calls it.
async function wasmWorker() {
    let engine;
    const digest = (bytes) => {
        globalThis.litrynDigestInput = bytes;
        const done = engine._litryn_worker_digest(bytes.length);
        globalThis.litrynDigestInput = null;
        if (!done) throw Error('digest refused');
        return Buffer.from(globalThis.litrynDigest);
    };
    const worker = new ProtocolWorker(
        (frame) => {
            globalThis.litrynRequest = frame.subarray(4);
            const sent = engine._litryn_worker_request(frame.length - 4);
            globalThis.litrynRequest = null;
            if (!sent) worker.fail('Wasm engine refused the request');
        },
        () => {},
        undefined,
        digest,
    );
    globalThis.litrynWrite = (bytes) => worker.receive(Buffer.from(bytes));
    let asked = 0;
    // The maths face, and each catalogue face under `/catalogue/`, as the browser engine fetches
    // them: the release's files.
    globalThis.litrynFetchFile = (file) => {
        if (file.startsWith('/catalogue/')) {
            const at = served.get(file.slice('/catalogue/'.length));
            if (!at) return false;
            engine.FS.mkdirTree(path.posix.dirname(file));
            engine.FS.writeFile(file, fs.readFileSync(at));
            return true;
        }
        if (file !== '/fonts/STIXTwoMath-Regular.otf') return false;
        ++asked;
        engine.FS.writeFile(file, fs.readFileSync(mathFont));
        return true;
    };
    // Each hyphenation pack and each script's word list as the browser engine fetches them: the
    // release's file, when it has one.
    const languages = [],
        scripts = [];
    const packs = new Map(
        [...manifest.policies.hyphenation, ...manifest.policies.words].map((p) => [p.name, p]),
    );
    globalThis.litrynFetchPack = (file) => {
        const name = file.slice('/hyphenation/'.length);
        const pack = file.startsWith('/hyphenation/') && packs.get(name);
        if (!pack) return -1;
        if (pack.language) languages.push(pack.language);
        else scripts.push(pack.script);
        engine.FS.writeFile(
            file,
            fs.readFileSync(path.join('dependencies/hyphenation/packs', name)),
        );
        return 1;
    };
    const binary = fs.readFileSync(wasmModule.replace(/\.mjs$/, '.wasm'));
    const module = await WebAssembly.compile(binary);
    const createEngine = (await import(pathToFileURL(wasmModule).href)).default;
    engine = await createEngine({
        instantiateWasm: (imports, receive) => {
            WebAssembly.instantiate(module, imports).then(receive);
            return {};
        },
        preRun: [
            (instance) => {
                instance.FS.mkdir('/fonts');
                instance.FS.mkdir('/hyphenation');
                for (const face of faces)
                    instance.FS.writeFile(
                        '/fonts/' + face,
                        fs.readFileSync(path.join(fontDir, face)),
                    );
            },
        ],
        arguments: [
            'Tinos',
            ...faces.map((f) => '/fonts/' + f),
            '/fonts/STIXTwoMath-Regular.otf',
            '/hyphenation',
            '/catalogue',
            '/catalogue',
        ],
        printErr: (message) => console.error(message),
    });
    worker.asked = () => asked;
    worker.languages = () => languages;
    worker.scripts = () => scripts;
    return worker;
}

async function session(worker) {
    const host = await createEditorHost({
        worker,
        starter: Buffer.from('\\paginate(text){Litryn.}\n'),
        manifest,
        fontIdentities: portable.fontIdentities,
        projectAssets: portable.projectAssets,
    });
    const owner = { writer: 'examples-writer-aaaaaaaaaaaa', page: 'examples-page-aaaaaaaaaaaaa' };
    let current = await host.post('lease', owner);
    const post = (route, extra = {}) =>
        host.post(route, {
            ...owner,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    const next = () => String(BigInt(current.highWater) + 1n);
    return {
        async publish(file) {
            const start = performance.now();
            current = await post('open', {
                sequence: next(),
                bytes: fs.readFileSync(file).toString('base64'),
                name: path.basename(file),
            });
            if (current.status) return { refused: current.status };
            if (!current.authorized)
                current = await post('command', { kind: 'trust', sequence: next() });
            current = await post('render', { story: null, sections: true });
            const ms = performance.now() - start;
            if (current.preview !== 'current')
                return { problems: JSON.stringify([current.renderStatus, current.problems]), ms };
            const proof = await post('proof-export', {
                publication: current.artifact.publication,
                format: 'pdf',
            });
            return {
                pdf: proof.status
                    ? `refused ${proof.status}`
                    : createHash('sha256').update(Buffer.from(proof.proof, 'base64')).digest('hex'),
                ms,
            };
        },
    };
}

const examples = [];
const walk = (directory) => {
    for (const entry of fs
        .readdirSync(directory, { withFileTypes: true })
        .sort((a, b) => a.name.localeCompare(b.name)))
        if (entry.isDirectory()) walk(path.join(directory, entry.name));
        else if (entry.name.endsWith('.litryn')) examples.push(path.join(directory, entry.name));
};
walk('examples');
const nativeHost = await session(
    new EditorWorker(nativeWorker, [
        'Tinos',
        ...faces.map((f) => path.join(fontDir, f)),
        mathFont,
        path.resolve('dependencies/hyphenation/packs'),
        path.resolve('dependencies/fonts'),
        bundle,
    ]),
);
const wasm = await wasmWorker();
const wasmHost = await session(wasm);
const counts = { pdf: 0, problems: 0, refused: 0 };
const differ = [];
for (const example of examples) {
    const expected = await nativeHost.publish(example);
    const actual = await wasmHost.publish(example);
    const { ms } = actual;
    delete expected.ms;
    delete actual.ms;
    if (JSON.stringify(expected) !== JSON.stringify(actual)) differ.push(example);
    else counts[Object.keys(expected)[0]]++;
    if (time) console.log(JSON.stringify({ example, ms: Math.round(ms * 10) / 10 }));
}
console.log(
    JSON.stringify({
        examples: examples.length,
        ...counts,
        mathsFaceAsked: wasm.asked(),
        packsFetched: wasm.languages(),
        wordListsFetched: wasm.scripts(),
    }),
);
assert.deepEqual(wasm.languages(), [...new Set(wasm.languages())], 'Each pack is fetched once');
assert.deepEqual(wasm.scripts(), [...new Set(wasm.scripts())], 'Each word list is fetched once');
assert(wasm.languages().includes('en-us'), 'The examples hyphenate English');
assert.deepEqual(
    differ,
    [],
    'The browser engine publishes every example as the native worker does',
);
console.log(
    `PASS the browser engine publishes all ${examples.length} examples as the native worker does`,
);
process.exit(0);
