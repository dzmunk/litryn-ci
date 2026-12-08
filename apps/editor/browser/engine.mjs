// The dedicated worker owns this tab's C session. The service worker only routes
// local requests; restarting it cannot create or replace a source/history owner.
import { Buffer } from 'buffer';
import { ProtocolWorker } from '../host/protocol_stream.mjs';
import { createEditorHost, digest } from '../host/session.mjs';
import { fullPublication, sectionsDelta } from '../host/sections.mjs';
import createEngine from './litryn_editor_worker.mjs';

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
    // Synchronous SHA-256 in the engine: an unchanged unit keeps the digest it arrived with,
    // so only changed units are hashed, as on the native host.
    (bytes) => {
        globalThis.litrynDigestInput = bytes;
        const done = engine?._litryn_worker_digest(bytes.length);
        globalThis.litrynDigestInput = null;
        if (!done) throw Error('Local native engine refused a digest');
        return Buffer.from(globalThis.litrynDigest);
    },
);
globalThis.litrynWrite = (bytes) => worker.receive(Buffer.from(bytes));
let host;
// The last two publications delivered, so an update can be a delta against the one the page
// installed (`base`, its X-Litryn-Base), as the native host's server does.
const served = [];
self.onmessage = async ({ data, ports }) => {
    if (data.kind === 'request' && host) {
        await respond(data.request, ports[0]);
        return;
    }
    if (data.kind !== 'start' || host) throw Error('Invalid local engine initialization');
    try {
        if (data.manifest.workerSha256 !== LITRYN_ENGINE_SHA256)
            throw Error('Browser engine build mismatch');
        const wasmBinary = await (
            await fetch(new URL('./litryn_editor_worker.wasm', import.meta.url))
        ).arrayBuffer();
        if ((await digest(wasmBinary)) !== LITRYN_ENGINE_SHA256)
            throw Error('Browser Wasm asset mismatch');
        const serializationProfile = data.serializationProfile === true;
        globalThis.litrynSerializationProfile = serializationProfile;
        // Instantiate exactly the verified bytes; the generated loader would fetch its own.
        let refuse;
        const refused = new Promise((_, reject) => {
            refuse = reject;
        });
        engine = await Promise.race([
            refused,
            createEngine({
                instantiateWasm: (imports, receive) => {
                    WebAssembly.instantiate(wasmBinary, imports).then(
                        ({ instance }) => receive(instance),
                        refuse,
                    );
                    return {};
                },
                arguments: [
                    '--evaluate',
                    'Tinos',
                    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
                        (face) => `/fonts/Tinos-${face}.ttf`,
                    ),
                    // The release's maths face, added to a document holding maths.
                    '/fonts/STIXTwoMath-Regular.otf',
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
        const projectBytes = await (
            await fetch(new URL('./project-assets.json', import.meta.url))
        ).arrayBuffer();
        if (
            projectBytes.byteLength > 4 * 1048576 ||
            (await digest(projectBytes)) !== data.manifest.files['project-assets.json']
        )
            throw Error('Project asset manifest mismatch');
        host = await createEditorHost({
            worker,
            starter: Buffer.from(data.starter),
            manifest: data.manifest,
            fontIdentities: data.fonts,
            projectAssets: JSON.parse(new TextDecoder().decode(projectBytes)),
        });
        self.postMessage({ ready: true });
    } catch (error) {
        self.postMessage({ error: String(error.message) });
    }
};

async function respond(request, reply) {
    try {
        const headers = { 'Cache-Control': 'no-store', 'X-Content-Type-Options': 'nosniff' };
        let body;
        if (request.method === 'POST') {
            body = JSON.stringify(await host.post(request.route, JSON.parse(request.body)));
            headers['Content-Type'] = 'application/json';
        } else if (request.route === 'state') {
            body = JSON.stringify(host.snapshot());
            headers['Content-Type'] = 'application/json';
        } else if (request.route === 'source') {
            body = Buffer.from(host.current.source, 'base64');
            headers['Content-Type'] = 'application/octet-stream';
            headers['X-Litryn-Revision'] = host.current.revision;
        } else {
            const artifact = host.artifact;
            if (!artifact) throw Error('No current artifact');
            let root;
            const base = `artifact/${artifact.document}/${artifact.generation}/`;
            if (request.route === base + 'update.bin' && artifact.sections) {
                const bytes = artifact.sections,
                    named = request.base,
                    known =
                        typeof named === 'string' && /^[1-9][0-9]{0,19}$/.test(named)
                            ? served.find(
                                  (s) =>
                                      s.document === artifact.document && s.publication === named,
                              )
                            : undefined;
                let copied = 0;
                body = null;
                if (known) {
                    const delta = sectionsDelta(known.sections, known.publication, bytes, {
                        baseUnits: known.units,
                        currentUnits: artifact.sectionUnits,
                    });
                    if (delta.bytes.length < bytes.length) {
                        body = delta.bytes;
                        copied = delta.copied;
                    }
                }
                // A complete transfer: the view joined (once) into the one buffer it posts.
                const complete = !body;
                if (complete) body = bytes.buffer();
                if (
                    !served.some(
                        (s) =>
                            s.document === artifact.document &&
                            s.publication === artifact.publication,
                    )
                ) {
                    served.push({
                        document: artifact.document,
                        publication: artifact.publication,
                        sections: bytes,
                        units: artifact.sectionUnits,
                    });
                    if (served.length > 4) served.shift();
                }
                headers['Content-Type'] = complete
                    ? 'application/vnd.litryn.sections-v1'
                    : 'application/vnd.litryn.sections-delta-v1';
                headers['X-Litryn-Transfer-Length'] = String(body.length);
                headers['X-Litryn-Reused-Bytes'] = String(copied);
                headers['X-Litryn-Artifact-Length'] = String(bytes.length);
                root = artifact.sectionRoot;
            } else if (request.route === base + 'index.html') {
                body = (artifact.html || fullPublication(artifact.sections, host.template)).replace(
                    '<html lang="en">',
                    '<html lang="en" data-litryn-editor="true">',
                );
                const hashes = await Promise.all(
                    [...body.matchAll(/<script>([\s\S]*?)<\/script>/g)].map(
                        async (m) =>
                            `'sha256-${Buffer.from(await crypto.subtle.digest('SHA-256', Buffer.from(m[1]))).toString('base64')}'`,
                    ),
                );
                headers['Content-Security-Policy'] =
                    `default-src 'none'; script-src 'self' 'wasm-unsafe-eval' ${hashes.join(' ')}; connect-src 'self'; img-src data:; style-src 'unsafe-inline'; frame-ancestors 'self'; base-uri 'none'; form-action 'none'`;
                headers['Content-Type'] = 'text/html; charset=utf-8';
            } else throw Error('Obsolete artifact');
            body = Buffer.from(body);
            headers['X-Litryn-Artifact-Length'] ??= String(body.length);
            headers['X-Litryn-Artifact-Sha256'] = root ?? (await digest(body));
            for (const key of ['document', 'revision', 'publication', 'generation'])
                headers['X-Litryn-' + key] = artifact[key];
        }
        // One exact copy into a transferable buffer; Uint8Array.from walked it element by element.
        const source = typeof body === 'string' ? Buffer.from(body) : body;
        const bytes = new Uint8Array(source.length);
        bytes.set(source);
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
