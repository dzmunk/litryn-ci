// The dedicated worker owns this tab's C session. The service worker only routes
// local requests; restarting it cannot create or replace a source/history owner.
import { Buffer } from 'buffer';
import { ProtocolWorker, serverTiming } from '../host/protocol_stream.mjs';
import { digest } from '../host/digest.mjs';
import { createEditorHost } from '../host/session.mjs';
import { frameShell, fullPublication } from '../host/sections.mjs';
import { createTransfers } from '../host/transfers.mjs';
import { createSourceDeltas } from '../host/source_delta.mjs';
import { EXCHANGE_TYPE, answerExchange, renderAsked } from '../host/exchange.mjs';
import createEngine from './litryn_editor_worker.mjs';
import { hashedName } from './hashed_name.mjs';

// The engine is called, not read from: each request frame (after its four-byte length) is
// handed to the C session, which writes the whole response before the call returns.
let engine;
const worker = new ProtocolWorker(
    (frame) => {
        globalThis.litrynRequest = frame.subarray(4);
        const sent = engine?._litryn_worker_request(frame.length - 4);
        globalThis.litrynRequest = null;
        if (!sent) worker.fail('Local native engine refused the request');
    },
    () => {
        throw Error('Local native engine disconnected');
    },
    undefined,
    // Hash changed units synchronously. The protocol stream sends the complete
    // directory and unit digests to WebCrypto once per publication.
    (bytes) => digestNow(bytes),
);
function digestNow(bytes) {
    globalThis.litrynDigestInput = bytes;
    const done = engine?._litryn_worker_digest(bytes.length);
    globalThis.litrynDigestInput = null;
    if (!done) throw Error('Local native engine refused a digest');
    return Buffer.from(globalThis.litrynDigest);
}
// A file of this release by its content-named copy, which every session shares.
let asset;
// A file of this release its host no longer has (404 or 410, not offline): the release is gone,
// which the page is told once; the feature degrades as when offline, and no other release's
// file is ever fetched in its place.
let gone = false;
const answered = (status) => {
    if ((status === 404 || status === 410) && !gone) {
        gone = true;
        self.postMessage({ gone: true });
    }
};
// A served file's bytes, refused unless they are the ones the manifest names.
async function verified(name, sha256) {
    const response = await fetch(asset(name));
    answered(response.status);
    const bytes = new Uint8Array(await response.arrayBuffer());
    if (!response.ok || (await digest(bytes)) !== sha256)
        throw Error('Browser asset mismatch: ' + name);
    return bytes;
}
// A view of the engine's heap, copied by `receive` before the write returns.
globalThis.litrynWrite = (bytes) =>
    worker.receive(Buffer.from(bytes.buffer, bytes.byteOffset, bytes.length));
let host;
// Fetches the declared languages' hyphenation packs before a composition (set at start), and the
// packs being fetched.
let packsAhead = () => {};
const ahead = new Set();
// Delivered publications, so an update can be a delta against the one the page installed
// (`base`, its X-Litryn-Base), as the native host's server does.
const updates = createTransfers();
// Replies replace the source the page names when this engine still holds it (source_delta.mjs).
const sourceDeltas = createSourceDeltas();
self.onmessage = async ({ data, ports }) => {
    if (data.kind === 'request' && host) {
        await respond(data.request, ports[0]);
        return;
    }
    // The page is online again: the packs that could not be fetched are asked for again, and the
    // page renders again when one was (warning 4042 gone, its text hyphenated).
    if (data.kind === 'online') {
        if (host && engine._litryn_worker_online()) self.postMessage({ republish: true });
        return;
    }
    if (data.kind !== 'start' || host) throw Error('Invalid local engine initialization');
    try {
        const manifest = data.manifest;
        if (manifest.workerSha256 !== LITRYN_ENGINE_SHA256)
            throw Error('Browser engine build mismatch');
        asset = (name) => {
            if (!manifest.files[name]) throw Error('Browser asset unlisted: ' + name);
            return new URL('/' + hashedName(name, manifest.files[name]), import.meta.url);
        };
        // Compilation overlaps the download (and Chrome keeps the compiled code of a cached
        // response); the module is used only once the same bytes are verified.
        const compiled = fetch(asset('litryn_editor_worker.wasm')).then(async (response) => {
            if (!response.ok) throw Error('Browser Wasm asset unavailable');
            const [module, sha256] = await Promise.all([
                WebAssembly.compileStreaming(response.clone()),
                response.arrayBuffer().then(digest),
            ]);
            if (sha256 !== LITRYN_ENGINE_SHA256) throw Error('Browser Wasm asset mismatch');
            return module;
        });
        // The base family's faces are written into the module's file system before main reads
        // them; the maths face is fetched when a document first needs it (litrynFetchFile).
        const faces = Promise.all(
            manifest.fonts.map(async ({ name, sha256 }) => [name, await verified(name, sha256)]),
        );
        const serializationProfile = data.serializationProfile === true;
        globalThis.litrynSerializationProfile = serializationProfile;
        const [module, fonts] = await Promise.all([compiled, faces]);
        let refuse;
        const refused = new Promise((_, reject) => {
            refuse = reject;
        });
        // A served file the engine asks for during a request, which it answers before returning:
        // fetched with the one synchronous request a worker allows (through the service worker,
        // whose cache holds it offline once fetched), checked, and written where the engine reads.
        const fetchNow = (file, { name, sha256 }) => {
            try {
                const request = new XMLHttpRequest();
                request.open('GET', asset(name), false);
                request.responseType = 'arraybuffer';
                request.send();
                answered(request.status);
                const bytes = new Uint8Array(request.response ?? 0);
                if (request.status !== 200 || digestNow(bytes).toString('hex') !== sha256)
                    return false;
                engine.FS.writeFile(file, bytes);
                return true;
            } catch {
                return false;
            }
        };
        // The release's maths face, and each face of its font catalogue under `/catalogue/`, the
        // page told of each one fetched so the service worker holds it.
        const catalogue = new Map(
            manifest.catalogue.map((face) => ['/catalogue/' + face.path, face]),
        );
        globalThis.litrynFetchFile = (file) => {
            if (file === '/fonts/' + manifest.mathFont.name)
                return engine.FS.analyzePath(file).exists || fetchNow(file, manifest.mathFont);
            const face = catalogue.get(file);
            if (!face) return false;
            engine.FS.mkdirTree(file.slice(0, file.lastIndexOf('/')));
            // Held once fetched; a face an opened project carried was never fetched.
            if (engine.FS.analyzePath(file).exists) return true;
            if (!fetchNow(file, face)) return false;
            self.postMessage({ held: face.name });
            return true;
        };
        // A language's hyphenation pack or a script's word list (app/native_policy.c): 1 there
        // (fetched ahead, below, or now), 0 not to be had now, -1 none in this release.
        const packs = new Map(
            [...manifest.policies.hyphenation, ...manifest.policies.words].map((pack) => [
                pack.name,
                pack,
            ]),
        );
        globalThis.litrynFetchPack = (file) => {
            const pack = file.startsWith('/hyphenation/') && packs.get(file.slice(13));
            if (!pack) return -1;
            if (!engine.FS.analyzePath(file).exists && !fetchNow(file, pack)) return 0;
            self.postMessage({ held: pack.name });
            return 1;
        };
        // Before the page composes, the packs of every language the document declares that the
        // engine has not yet read are fetched together and written where it reads them, so the
        // composition finds them there (TEXT_COMPOSITION "Packs on first use"); a pack that
        // cannot be fetched now is left to the composition's own request.
        packsAhead = () => {
            if (!worker.beside(() => engine._litryn_worker_languages())) return;
            return Promise.all(
                globalThis.litrynLanguages.split(' ').map(async (tag) => {
                    const pack = packs.get(tag + '.hyph'),
                        file = '/hyphenation/' + tag + '.hyph';
                    if (!pack || ahead.has(file) || engine.FS.analyzePath(file).exists) return;
                    ahead.add(file);
                    try {
                        engine.FS.writeFile(file, await verified(pack.name, pack.sha256));
                    } catch {
                        // Offline or damaged: composition asks again and reports it unavailable.
                    } finally {
                        ahead.delete(file);
                    }
                }),
            );
        };
        engine = await Promise.race([
            refused,
            createEngine({
                instantiateWasm: (imports, receive) => {
                    WebAssembly.instantiate(module, imports).then(receive, refuse);
                    return {};
                },
                preRun: [
                    (instance) => {
                        instance.FS.mkdir('/fonts');
                        instance.FS.mkdir('/hyphenation');
                        for (const [name, bytes] of fonts)
                            instance.FS.writeFile('/fonts/' + name, bytes);
                    },
                ],
                arguments: [
                    'Tinos',
                    ...fonts.map(([name]) => '/fonts/' + name),
                    // The release's maths face, added to a document holding maths, its packs, and
                    // its faces with the fallback's among them.
                    '/fonts/' + manifest.mathFont.name,
                    '/hyphenation',
                    '/catalogue',
                    '/catalogue',
                ],
                printErr: (message) => {
                    if (
                        serializationProfile &&
                        message.startsWith('LITRYN_SERIALIZATION ') &&
                        message.length < 1024
                    )
                        self.postMessage({ serializationProfile: message });
                    else console.error(message);
                },
                onAbort: (message) => worker.fail(String(message)),
            }),
        ]);
        const faceBytes = new Map(fonts);
        host = await createEditorHost({
            worker,
            starter: Buffer.from(data.starter),
            manifest,
            fontIdentities: manifest.fonts,
            // A portable project's files (checked by the host): the faces already here, the
            // license fetched on first use.
            projectAssets: async (name) =>
                faceBytes.get(name) ??
                new Uint8Array(await (await fetch(asset(name))).arrayBuffer()),
            // A face of this release an opened project carries (checked by the host): written
            // where the engine reads it, so it needs no fetch, and asked for again if it could
            // not be fetched before.
            supplyRelease: (face, bytes) => {
                const file =
                    face === manifest.mathFont ? '/fonts/' + face.name : '/catalogue/' + face.path;
                engine.FS.mkdirTree(file.slice(0, file.lastIndexOf('/')));
                engine.FS.writeFile(file, bytes);
                engine._litryn_worker_online();
            },
        });
        self.postMessage({ ready: true });
    } catch (error) {
        self.postMessage({ error: String(error.message) });
    }
};

// A buffer of its own, transferred with the message that posts it: text is encoded by the browser
// into a fresh one (the Buffer module's encoder walked a reply's half megabyte of JSON a character
// at a time), bytes are copied once.
function owned(body) {
    if (typeof body === 'string') return new TextEncoder().encode(body);
    const bytes = new Uint8Array(body.length);
    bytes.set(body);
    return bytes;
}
// The pieces ready together, joined (once) into the one buffer a message transfers.
function joined(pieces) {
    const bytes = new Uint8Array(pieces.reduce((n, piece) => n + piece.length, 0));
    let at = 0;
    for (const piece of pieces) {
        bytes.set(piece, at);
        at += piece.length;
    }
    return bytes;
}
const HEADERS = { 'Cache-Control': 'no-store', 'X-Content-Type-Options': 'nosniff' };

// A typed command's exchange (host/exchange.mjs): its first message opens the response with the
// reply's part, each later one carries the parts ready together, and the last ends it.
async function respondExchange(given, asked, request, reply) {
    let opened = false;
    try {
        await answerExchange({
            session: host,
            updates,
            sourceDeltas,
            worker,
            body: given,
            source: request.source,
            asked,
            carry: true,
            write: (pieces) => {
                const bytes = joined(pieces);
                reply.postMessage(
                    opened
                        ? { chunk: bytes.buffer }
                        : {
                              status: 200,
                              headers: { ...HEADERS, 'Content-Type': EXCHANGE_TYPE },
                              body: bytes.buffer,
                              streaming: true,
                          },
                    [bytes.buffer],
                );
                opened = true;
            },
            before: () => packsAhead(),
        });
        reply.postMessage(opened ? { done: true } : { status: 400, body: 'Empty exchange' });
    } catch (error) {
        reply.postMessage(
            opened
                ? { failed: String(error.message).slice(0, 512) }
                : { status: error.status || 400, body: String(error.message).slice(0, 512) },
        );
    } finally {
        reply.close();
    }
}

/** The headers of a page for the editor's frame, its inline scripts the only ones its policy runs
 * beside the app's own. */
async function framePolicy(html, headers) {
    const hashes = await Promise.all(
        [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map(
            async (m) =>
                `'sha256-${Buffer.from(await crypto.subtle.digest('SHA-256', Buffer.from(m[1]))).toString('base64')}'`,
        ),
    );
    headers['Content-Security-Policy'] =
        `default-src 'none'; script-src 'self' 'wasm-unsafe-eval' ${hashes.join(' ')}; connect-src 'self'; img-src data:; style-src 'unsafe-inline'; frame-ancestors 'self'; base-uri 'none'; form-action 'none'`;
    headers['Content-Type'] = 'text/html; charset=utf-8';
}

async function respond(request, reply) {
    try {
        const headers = { ...HEADERS };
        let body;
        if (request.method === 'POST') {
            const given = JSON.parse(request.body),
                asked = request.route === 'command' ? renderAsked(given) : null;
            if (asked) return await respondExchange(given, asked, request, reply);
            const started = performance.now();
            // `lease` and `render` compose.
            if (request.route === 'lease' || request.route === 'render') await packsAhead();
            const answered = await host.post(request.route, given);
            const replacing = performance.now(),
                replied = sourceDeltas.reply(answered, request.source),
                encoding = performance.now();
            body = JSON.stringify(replied);
            headers['Server-Timing'] = serverTiming(worker, started, [
                ['source', encoding - replacing],
                ['json', performance.now() - encoding],
            ]);
            headers['Content-Type'] = 'application/json';
        } else if (request.route === 'state') {
            body = JSON.stringify(host.snapshot());
            headers['Content-Type'] = 'application/json';
        } else if (request.route === 'source') {
            body = host.source;
            headers['Content-Type'] = 'application/octet-stream';
            headers['X-Litryn-Revision'] = host.current.revision;
        } else if (/^artifact\/[0-9]{1,20}\/[0-9]{1,20}\/shell\.html$/.test(request.route)) {
            // The frame every publication is installed in: no document's bytes, so it is served
            // at any publication's address.
            body = Buffer.from(frameShell(host.template));
            await framePolicy(body.toString('utf8'), headers);
        } else if (/^artifact\/[0-9]{1,20}\/[0-9]{1,20}\/inspection\.json$/.test(request.route)) {
            // What a publication's sections left out of its snapshot, while it is shown.
            body = await host.inspection(request.route);
            if (!body) return reply.postMessage({ status: 204, body: null });
            headers['Content-Type'] = 'application/json';
        } else {
            const artifact = host.artifact;
            if (!artifact) throw Error('No current artifact');
            let root;
            const base = `artifact/${artifact.document}/${artifact.generation}/`;
            if (request.route === base + 'update.bin' && artifact.sections) {
                const update = updates.serve(artifact, request.base);
                Object.assign(headers, update.headers);
                // A complete transfer: the view joined (once) into the one buffer it posts.
                body =
                    update.parts.length === 1
                        ? update.parts[0]
                        : Buffer.concat(update.parts, update.length);
                root = artifact.sectionRoot;
            } else if (request.route === base + 'index.html') {
                body = (artifact.html || fullPublication(artifact.sections, host.template)).replace(
                    '<html lang="en">',
                    '<html lang="en" data-litryn-editor="true">',
                );
                await framePolicy(body, headers);
            } else throw Error('Obsolete artifact');
            if (typeof body === 'string') body = Buffer.from(body);
            headers['X-Litryn-Artifact-Length'] ??= String(body.length);
            headers['X-Litryn-Artifact-Sha256'] = root ?? (await digest(body));
            for (const key of ['Document', 'Revision', 'Publication', 'Generation'])
                headers['X-Litryn-' + key] = artifact[key.toLowerCase()];
        }
        const bytes = owned(body);
        reply.postMessage({ status: 200, headers, body: bytes.buffer }, [bytes.buffer]);
    } catch (error) {
        reply.postMessage({
            status: error.status || 400,
            body: String(error.message).slice(0, 512),
        });
    } finally {
        reply.close();
    }
}
