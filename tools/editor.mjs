import { createEditorHost } from '../apps/editor/host/session.mjs';
import { fullPublication, sectionsDelta } from '../apps/editor/host/sections.mjs';
import fs from 'node:fs/promises';
import http from 'node:http';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { randomBytes, createHash } from 'node:crypto';
import { EditorWorker } from '../apps/editor/host/worker.mjs';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const digest = (bytes) => createHash('sha256').update(bytes).digest('hex');
const json = (res, value) => {
    res.setHeader('Content-Type', 'application/json');
    res.end(JSON.stringify(value));
};

export async function launchEditor(options) {
    const updateMode = process.env.LITRYN_PUBLICATION_UPDATE || 'sections';
    if (!['full', 'sections'].includes(updateMode))
        throw Error('Unknown native publication update mode');
    const appDir = path.resolve(options.editorAssets),
        inspectionDir = path.resolve(options.inspectionAssets);
    const manifest = JSON.parse(await fs.readFile(path.join(appDir, 'manifest.json'), 'utf8'));
    if (
        (manifest.nativePaintReuse !== undefined &&
            manifest.nativePaintReuse !== 'current-metadata-v1') ||
        (manifest.nativePlanReuse !== undefined &&
            manifest.nativePlanReuse !== 'selected-plan-v1') ||
        (manifest.presentation !== undefined && manifest.presentation !== 'owned-shell-v1') ||
        manifest.version !== 8 ||
        manifest.update !== 'native-sections-v2' ||
        manifest.packetEncoding !== 'base64-v1'
    )
        throw Error('Incompatible editor app protocol; rebuild matching native and app assets');
    if (manifest.flow !== 'story-flows-v1')
        throw Error('Incompatible editor app: rebuild for story flows');
    const assets = new Map();
    for (const [name, type] of [
        ['index.html', 'text/html'],
        ['app.js', 'text/javascript'],
        ['style.css', 'text/css'],
        ['LICENSES.txt', 'text/plain; charset=utf-8'],
        ['dependencies.json', 'application/json'],
    ]) {
        const bytes = await fs.readFile(path.join(appDir, name));
        if (digest(bytes) !== manifest.files[name]) throw Error('Editor asset manifest mismatch');
        assets.set(name, { bytes, type });
    }
    const inspection = JSON.parse(
        await fs.readFile(path.join(inspectionDir, 'litryn_inspection.json'), 'utf8'),
    );
    if (inspection.version !== 1 || inspection.packet !== 16 || inspection.bridge !== 13)
        throw Error('Incompatible inspection reader');
    if (
        manifest.workerSha256 !== digest(await fs.readFile(path.resolve(options.worker))) ||
        manifest.inspection?.javascript !== inspection.javascript ||
        manifest.inspection?.wasm !== inspection.wasm
    )
        throw Error(
            'Native worker/inspection assets differ from the editor build manifest. Rebuild the editor assets against these native files.',
        );
    for (const [name, type, key] of [
        ['inspection.mjs', 'text/javascript', 'javascript'],
        ['inspection.wasm', 'application/wasm', 'wasm'],
    ]) {
        const bytes = await fs.readFile(path.join(inspectionDir, 'litryn_' + name));
        if (digest(bytes) !== inspection[key]) throw Error('Inspection asset manifest mismatch');
        assets.set(name, { bytes, type });
    }
    const fontIdentities = await Promise.all(
        options.fonts.map(async (font) => ({
            name: path.basename(font),
            sha256: digest(await fs.readFile(font)),
        })),
    );
    const projectBytes = await fs.readFile(path.join(appDir, 'project-assets.json'));
    if (digest(projectBytes) !== manifest.files['project-assets.json'])
        throw Error('Project asset manifest mismatch');
    const projectAssets = JSON.parse(projectBytes);
    // The release's maths face (LANGUAGE_12 §7): the worker adds it to a document holding maths.
    const mathFont =
        options.mathFont ?? path.join(ROOT, 'tests/fonts/stix-two-math/STIXTwoMath-Regular.otf');
    const worker = new EditorWorker(path.resolve(options.worker), [
        '--evaluate',
        options.family ?? 'Tinos',
        ...options.fonts.map((p) => path.resolve(p)),
        path.resolve(mathFont),
    ]);
    const token = randomBytes(24).toString('hex');
    const session = await createEditorHost({
        worker,
        starter: await fs.readFile(path.join(ROOT, 'examples/starters/blank.litryn')),
        manifest,
        fontIdentities,
        family: options.family ?? 'Tinos',
        projectAssets,
        updateMode,
    });
    const { snapshot } = session;
    const sockets = new Set();
    let address;
    // One current transfer plus at most one obsolete transfer still draining
    // (the page detaches no more than that); each buffer is bounded separately.
    const transferLimit = 2;
    let transfers = 0;
    // The last two delivered artifacts can serve as bases: the browser names the
    // publication it has installed, and unchanged page paint is sent by reference.
    const served = [];
    const server = http.createServer(async (req, res) => {
        const origin = `http://127.0.0.1:${address.port}`,
            base = `/${token}/`;
        res.setHeader('Cache-Control', 'no-store');
        res.setHeader('Referrer-Policy', 'no-referrer');
        res.setHeader('X-Content-Type-Options', 'nosniff');
        res.setHeader(
            'Content-Security-Policy',
            "default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; style-src 'self' 'unsafe-inline'; connect-src 'self'; worker-src 'self'; frame-src 'self'; img-src 'self' blob:; base-uri 'none'; form-action 'none'; frame-ancestors 'self'",
        );
        const reject = (status, message) => {
            res.writeHead(status);
            res.end(message);
        };
        if (
            req.headers.host !== `127.0.0.1:${address.port}` ||
            (req.headers.origin && req.headers.origin !== origin) ||
            req.headers.range ||
            !req.url ||
            req.url.length > 256 ||
            !req.url.startsWith(base) ||
            req.headers['sec-fetch-site'] === 'cross-site'
        )
            return reject(403, 'Request refused');
        const route = req.url.slice(base.length);
        try {
            if (req.method === 'GET') {
                const { artifact, current, template } = session;
                if (
                    req.headers['transfer-encoding'] ||
                    Number(req.headers['content-length'] || 0) !== 0
                )
                    return reject(403, 'Body refused');
                const asset = assets.get(route === '' ? 'index.html' : route);
                if (asset) {
                    res.setHeader('Content-Type', asset.type);
                    res.end(asset.bytes);
                    return;
                }
                if (route === 'state') {
                    json(res, snapshot());
                    return;
                }
                if (route === 'source') {
                    res.setHeader('Content-Type', 'application/octet-stream');
                    res.setHeader('X-Litryn-Revision', current.revision);
                    res.end(Buffer.from(current.source, 'base64'));
                    return;
                }
                if (
                    artifact &&
                    route === `artifact/${artifact.document}/${artifact.generation}/update.bin` &&
                    artifact.sections
                ) {
                    if (transfers >= transferLimit)
                        return reject(409, 'Native update transfers occupied');
                    transfers++;
                    res.once('close', () => {
                        transfers--;
                    });
                    // The host listens on loopback only, where compression costs both
                    // ends CPU and saves no transfer time: send the exact sections, or a
                    // delta against a named base this host delivered for the document.
                    const selected = artifact,
                        bytes = selected.sections,
                        named = req.headers['x-litryn-base'],
                        base =
                            typeof named === 'string' && /^[1-9][0-9]{0,19}$/.test(named)
                                ? served.find(
                                      (s) =>
                                          s.document === selected.document &&
                                          s.publication === named,
                                  )
                                : undefined;
                    let payload = bytes,
                        copied = 0;
                    const units = selected.sectionUnits;
                    if (base) {
                        const delta = sectionsDelta(base.sections, base.publication, bytes, {
                            packet: process.env.LITRYN_PUBLICATION_SEGMENTS !== 'off',
                            baseUnits: base.units,
                            currentUnits: units,
                        });
                        if (delta.bytes.length < bytes.length) {
                            payload = delta.bytes;
                            copied = delta.copied;
                        }
                    }
                    if (
                        !served.some(
                            (s) =>
                                s.document === selected.document &&
                                s.publication === selected.publication,
                        )
                    ) {
                        served.push({
                            document: selected.document,
                            publication: selected.publication,
                            sections: bytes,
                            units,
                        });
                        if (served.length > 4) served.shift();
                    }
                    res.setHeader('X-Litryn-Document', selected.document);
                    res.setHeader('X-Litryn-Revision', selected.revision);
                    res.setHeader('X-Litryn-Publication', selected.publication);
                    res.setHeader('X-Litryn-Generation', selected.generation);
                    res.setHeader('X-Litryn-Artifact-Length', String(bytes.length));
                    res.setHeader('X-Litryn-Artifact-Sha256', selected.sectionRoot);
                    res.setHeader('X-Litryn-Transfer-Length', String(payload.length));
                    res.setHeader('X-Litryn-Reused-Bytes', String(copied));
                    res.setHeader(
                        'Content-Type',
                        payload === bytes
                            ? 'application/vnd.litryn.sections-v1'
                            : 'application/vnd.litryn.sections-delta-v1',
                    );
                    // A complete transfer writes the view's parts as they are, never joined.
                    if (payload === bytes) {
                        for (const part of bytes.parts) res.write(part.bytes);
                        res.end();
                    } else res.end(payload);
                    return;
                }
                if (
                    artifact &&
                    route === `artifact/${artifact.document}/${artifact.generation}/index.html`
                ) {
                    if (transfers >= transferLimit)
                        return reject(409, 'Native publication transfers occupied');
                    transfers++;
                    res.once('close', () => {
                        transfers--;
                    });
                    const html = (
                        artifact.html || fullPublication(artifact.sections, template)
                    ).replace('<html lang="en">', '<html lang="en" data-litryn-editor="true">');
                    const hashes = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)]
                        .map(
                            (m) => `'sha256-${createHash('sha256').update(m[1]).digest('base64')}'`,
                        )
                        .join(' ');
                    res.setHeader(
                        'Content-Security-Policy',
                        `default-src 'none'; script-src 'self' 'wasm-unsafe-eval' ${hashes}; connect-src 'self'; img-src data:; style-src 'unsafe-inline'; frame-ancestors 'self'; base-uri 'none'; form-action 'none'`,
                    );
                    res.setHeader('X-Litryn-Document', artifact.document);
                    res.setHeader('X-Litryn-Revision', artifact.revision);
                    res.setHeader('X-Litryn-Publication', artifact.publication);
                    res.setHeader('X-Litryn-Generation', artifact.generation);
                    res.setHeader('X-Litryn-Artifact-Length', String(Buffer.byteLength(html)));
                    res.setHeader('X-Litryn-Artifact-Sha256', digest(html));
                    res.setHeader('Content-Type', 'text/html; charset=utf-8');
                    res.end(html);
                    return;
                }
                return reject(404, 'Unknown editor resource');
            }
            if (
                req.method !== 'POST' ||
                req.headers.origin !== origin ||
                req.headers['content-type'] !== 'application/json' ||
                req.headers['transfer-encoding'] ||
                !/^\d{1,15}$/.test(req.headers['content-length'] || '')
            )
                return reject(403, 'Invalid command envelope');
            const length = Number(req.headers['content-length']);
            const chunks = [];
            let size = 0;
            for await (const chunk of req) {
                size += chunk.length;
                if (size > length) throw Error('Body length mismatch');
                chunks.push(chunk);
            }
            if (size !== length) throw Error('Truncated command');
            const body = JSON.parse(
                new TextDecoder('utf-8', { fatal: true }).decode(Buffer.concat(chunks, size)),
            );
            json(res, await session.post(route, body));
        } catch (error) {
            if (!res.headersSent) res.writeHead(error.status || 400);
            res.end(String(error.message).slice(0, 512));
        }
    });
    server.maxConnections = 16;
    server.headersTimeout = 5000;
    server.requestTimeout = 10000;
    server.on('connection', (socket) => {
        sockets.add(socket);
        socket.on('close', () => sockets.delete(socket));
    });
    await new Promise((resolve, reject) => {
        server.once('error', reject);
        server.listen(0, '127.0.0.1', resolve);
    });
    address = server.address();
    return {
        buildIdentity: {
            native: manifest.nativeBuild ?? null,
            packagingNode: manifest.packagingNode ?? null,
            runtimeNode: process.version,
            workerSha256: manifest.workerSha256,
            inspection: manifest.inspection,
        },
        url: `http://127.0.0.1:${address.port}/${token}/`,
        snapshot,
        close: async () => {
            worker.close();
            for (const socket of sockets) socket.destroy();
            await new Promise((resolve) => server.close(resolve));
        },
    };
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    try {
        const args = process.argv.slice(2),
            options = new Map();
        if (args.shift() !== '--evaluate' || args.length % 2)
            throw Error('Explicit --evaluate and named options required');
        const names = [
            '--worker',
            '--editor-assets',
            '--inspection-assets',
            '--font-regular',
            '--font-bold',
            '--font-italic',
            '--font-bold-italic',
        ];
        for (let i = 0; i < args.length; i += 2) {
            if (!names.includes(args[i]) || options.has(args[i]))
                throw Error('Unknown or duplicate option');
            options.set(args[i], args[i + 1]);
        }
        for (const name of names) if (!options.has(name)) throw Error('Missing ' + name);
        const app = await launchEditor({
            worker: options.get('--worker'),
            editorAssets: options.get('--editor-assets'),
            inspectionAssets: options.get('--inspection-assets'),
            fonts: names.slice(3).map((k) => options.get(k)),
        });
        console.log(app.url);
        console.error(
            `Litryn Editor ${app.snapshot().build}${app.snapshot().buildDirty ? ' (dirty build)' : ''}. In-memory session; Ctrl-C closes it. Opened files are never automatically overwritten.`,
        );
        console.error('Build identity:', JSON.stringify(app.buildIdentity));
        process.once('SIGINT', () => void app.close());
        process.once('SIGTERM', () => void app.close());
    } catch (error) {
        console.error('Editor startup failed:', error.message);
        process.exitCode = 1;
    }
}
