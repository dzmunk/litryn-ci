// One editor session's memory (EDITOR_PERFORMANCE "Session memory"): numbered prose of COUNT
// paragraphs (on A4 with Tinos, 1,545 is 100 pages and 6,090 is 400) opened and shown, then a
// burst of keys at its middle paragraph (a paragraph broken, then five letters), each shown, then
// its e-book and its PDF made, then the document loaded by another tab. After each step it prints the worker's
// memory: on the native route the worker process's resident set and its high-water mark, on the
// Wasm route the module's heap, which only grows, so its size is its high-water mark.
//
//   node tests/editor_session_memory.mjs native <litryn_editor_worker> [COUNT]
//   node tests/editor_session_memory.mjs wasm <litryn_editor_worker.mjs> [COUNT]
import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { ProtocolWorker } from '../apps/editor/host/protocol_stream.mjs';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { VERSION } from '../apps/editor/host/protocol_constants.mjs';
import { connectPublishing, nextCommand } from '../apps/publishing/client.mjs';
import { documentSource, paragraph } from './editor_prose_fixtures.mjs';
import { portableAssets } from './portable_assets.mjs';

const [route, worker, countArg = '1545'] = process.argv.slice(2);
if (!['native', 'wasm'].includes(route) || !worker) {
    console.error('usage: editor_session_memory.mjs native|wasm WORKER [COUNT]');
    process.exit(2);
}
const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) => `Tinos-${f}.ttf`);
const fontDir = path.resolve('dependencies/fonts/tinos');
const portable = await portableAssets();
const nativeBuild = JSON.parse(fs.readFileSync(worker + '.build.json', 'utf8')).configuration;
const manifest = { ...portable.manifest, workerProtocol: VERSION, nativeBuild };

// The Wasm module in Node, called as the browser's dedicated worker calls it
// (tests/browser_engine_examples.mjs); its memory is the one it exports or imports.
async function wasmWorker() {
    let engine, memory;
    const digest = (bytes) => {
        globalThis.litrynDigestInput = bytes;
        const done = engine._litryn_worker_digest(bytes.length);
        globalThis.litrynDigestInput = null;
        if (!done) throw Error('digest refused');
        return Buffer.from(globalThis.litrynDigest);
    };
    const w = new ProtocolWorker(
        (frame) => {
            globalThis.litrynRequest = frame.subarray(4);
            const sent = engine._litryn_worker_request(frame.length - 4);
            globalThis.litrynRequest = null;
            if (!sent) w.fail('Wasm engine refused the request');
        },
        () => {},
        undefined,
        digest,
    );
    globalThis.litrynWrite = (bytes) => w.receive(Buffer.from(bytes));
    globalThis.litrynFetchFile = () => false;
    globalThis.litrynFetchPack = (file) => {
        const name = file.slice('/hyphenation/'.length);
        if (!manifest.policies.hyphenation.some((p) => p.name === name)) return -1;
        engine.FS.writeFile(
            file,
            fs.readFileSync(path.join('dependencies/hyphenation/packs', name)),
        );
        return 1;
    };
    const module = await WebAssembly.compile(fs.readFileSync(worker.replace(/\.mjs$/, '.wasm')));
    const createEngine = (await import(pathToFileURL(path.resolve(worker)).href)).default;
    engine = await createEngine({
        instantiateWasm: (imports, receive) => {
            WebAssembly.instantiate(module, imports).then((instance) => {
                memory =
                    imports.env?.memory ??
                    Object.values(instance.exports).find((e) => e instanceof WebAssembly.Memory);
                receive(instance);
            });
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
    w.memory = () => ({ heapMB: megabytes(memory.buffer.byteLength) });
    return w;
}

const megabytes = (bytes) => Math.round(bytes / 1e5) / 10;
let w;
if (route === 'wasm') w = await wasmWorker();
else {
    w = new EditorWorker(path.resolve(worker), [
        'Tinos',
        ...faces.map((f) => path.join(fontDir, f)),
    ]);
    w.memory = () => {
        const status = fs.readFileSync(`/proc/${w.child.pid}/status`, 'utf8');
        const kilobytes = (key) => Number(status.match(new RegExp(key + ':\\s+(\\d+)'))[1]);
        return {
            rssMB: megabytes(kilobytes('VmRSS') * 1e3),
            peakMB: megabytes(kilobytes('VmHWM') * 1e3),
        };
    };
}
const host = await createEditorHost({
    worker: w,
    starter: Buffer.from('\\paginate(text){Litryn.}\n'),
    manifest,
    fontIdentities: portable.fontIdentities,
    projectAssets: portable.projectAssets,
});
const count = Number(countArg);
const source = documentSource(
    Array.from({ length: count }, (_, i) => `Paragraph ${i}. ${paragraph}`).join('\n\n'),
);
let lease = {};
const publishing = await connectPublishing({
    state: async () => host.snapshot(),
    post: (route, body) => {
        if (body?.writer) lease = { writer: body.writer, page: body.page };
        return host.post(route, body);
    },
    close: () => w.close(),
});
await publishing.openSource(nextCommand(await publishing.snapshot()), Buffer.from(source));
const render = async (extra = {}) => {
    const snapshot = host.snapshot();
    const r = await host.post('render', {
        ...lease,
        document: snapshot.document,
        revision: snapshot.revision,
        sections: true,
        looks: { viewport: [0, 52] },
        ...extra,
    });
    if (r.status) throw Error(`render refused: ${JSON.stringify(r)}`);
};
const report = (step) => console.log(JSON.stringify({ route, count, step, ...w.memory() }));
await render();
report('open');
const middle = source.indexOf(`Paragraph ${Math.floor(count / 2)}. `) + 200;
let at = Buffer.byteLength(source.slice(0, middle));
for (let key = 0; key < 6; ++key) {
    const text = key ? 'Z' : '\n\n';
    await publishing.mutate(nextCommand(await publishing.snapshot()), {
        kind: 'source',
        changes: [{ from: at, to: at, text }],
    });
    at += text.length;
    await render();
    report(`key ${key}`);
}
const shown = host.snapshot();
for (const format of [{ format: 'epub', time: 0, title: 'Numbered prose' }, { format: 'pdf' }]) {
    const proof = await host.post('proof-export', {
        ...lease,
        document: shown.document,
        revision: shown.revision,
        publication: shown.artifact.publication,
        ...format,
    });
    if (proof.status) throw Error(`${format.format} refused: ${JSON.stringify(proof)}`);
    report(format.format);
}
const other = { writer: 'writer-other-aaaaaaaaaaaaaaaa', page: 'page-other-aaaaaaaaaaaaaaaaaa' };
const started = performance.now();
await host.post('lease', {
    ...other,
    takeover: true,
    sections: true,
    looks: { viewport: [0, 1], list: [0, 0], ends: [0, 0] },
});
report(`loaded in ${Math.round(performance.now() - started)} ms`);
await w.close?.();
process.exit(0);
