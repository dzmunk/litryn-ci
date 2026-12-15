// Static localhost launcher for the browser-owned engine. No native process,
// uploaded documents or editing API exists here. Deploy these same assets via HTTPS.
import http from 'node:http';
import fs from 'node:fs/promises';
import path from 'node:path';
import { createHash, randomUUID } from 'node:crypto';
import zlib from 'node:zlib';
import { contentNamed, hashedName, releaseList } from '../apps/editor/served_form.mjs';
import { fileURLToPath } from 'node:url';
const types = [
    [/\.wasm$/, 'application/wasm'],
    [/\.m?js$/, 'text/javascript'],
    [/\.html$/, 'text/html'],
    [/\.css$/, 'text/css'],
    [/\.json$/, 'application/json'],
    [/\.woff2$/, 'font/woff2'],
    [/\.svg$/, 'image/svg+xml'],
    [/\.ttf$/, 'font/ttf'],
    [/\.otf$/, 'font/otf'],
    [/\.ttc$/, 'font/collection'],
    [/\.hyph$/, 'application/octet-stream'],
];
const typeOf = (name) =>
    types.find(([pattern]) => pattern.test(name))?.[1] ?? 'text/plain; charset=utf-8';
const digest = (bytes) => createHash('sha256').update(bytes).digest('hex');

// The files a static host serves from `directory`: its current release (manifest.json's), each
// checked against the manifest, and every hashed file a kept release's list names
// (docs/EDITOR_APP.md, "Serving the browser app"), each checked against its name's digest.
async function releaseAssets(directory) {
    const root = path.resolve(directory),
        manifestBytes = await fs.readFile(path.join(root, 'manifest.json')),
        manifest = JSON.parse(manifestBytes);
    if (manifest.execution !== 'browser-lua51-v1') throw Error('Expected browser engine assets');
    const assets = new Map();
    const add = async (name, bytes, immutable) => {
        const variants = {};
        for (const [encoding, suffix, decode] of [
            ['br', '.br', zlib.brotliDecompressSync],
            ['gzip', '.gz', zlib.gunzipSync],
        ]) {
            let encoded;
            try {
                encoded = await fs.readFile(path.join(root, name + suffix));
            } catch (error) {
                if (error.code === 'ENOENT') continue;
                throw error;
            }
            if (!decode(encoded).equals(bytes)) throw Error('Compressed asset mismatch: ' + name);
            variants[encoding] = encoded;
        }
        assets.set(name, { bytes, variants, immutable, etag: `"${digest(bytes)}"` });
    };
    const release = { ...manifest.files, 'manifest.json': digest(manifestBytes) };
    for (const [name, hash] of Object.entries(release)) {
        if (path.basename(name) !== name) throw Error('Invalid asset filename');
        const bytes =
            name === 'manifest.json' ? manifestBytes : await fs.readFile(path.join(root, name));
        if (digest(bytes) !== hash) throw Error('Asset mismatch: ' + name);
        await add(name, bytes, false);
        const copy = hashedName(name, hash);
        if (/\.(map|LEGAL\.txt)$/.test(name)) continue;
        if (!(await fs.readFile(path.join(root, copy))).equals(bytes))
            throw Error('Asset mismatch: ' + copy);
        await add(copy, bytes, true);
    }
    // The service worker is the release itself: it names this manifest's hashed copy.
    const service = await fs.readFile(path.join(root, 'browser-service.js'));
    if (!service.includes(hashedName('manifest.json', release['manifest.json'])))
        throw Error('Service worker of another release');
    await add('browser-service.js', service, false);
    // An earlier release's hashed files, while its list is kept beside them.
    for (const list of (await fs.readdir(root)).filter(releaseList)) {
        for (const name of JSON.parse(await fs.readFile(path.join(root, list))).files) {
            if (assets.has(name) || /\.(br|gz)$/.test(name)) continue;
            if (path.basename(name) !== name) throw Error('Invalid asset filename');
            const bytes = await fs.readFile(path.join(root, name));
            // A chunk is named by esbuild's hash of its content, which its list vouches for.
            const stem = /\.([0-9a-f]{16})(\.[^.]+)?$/.exec(name);
            if (!contentNamed(name) && (!stem || !digest(bytes).startsWith(stem[1])))
                throw Error('Asset mismatch: ' + name);
            await add(name, bytes, true);
        }
    }
    return assets;
}

// Serves the app's files as a static host should (docs/EDITOR_APP.md, "Serving the browser app"):
// hashed names immutable, the rest revalidated by their digest; the Brotli or gzip copy when the
// browser takes it. Every file is checked before it is served (releaseAssets). `unreachable` (a
// test's) answers 503 for each file name it matches, as a link that is down would leave it
// unfetched; `requested` lists every name asked for. `revalidated` (a test's) serves the names it
// matches revalidated even when hashed, so each fetch of one reaches the host.
export async function launchBrowserEditor(directory, { revalidated = null } = {}) {
    let unreachable = null,
        gone = null,
        dropped = null;
    const requested = [];
    let assets = await releaseAssets(directory);
    const sockets = new Set();
    let address;
    const server = http.createServer((req, res) => {
        const reject = () => {
            res.writeHead(404);
            res.end();
        };
        if (
            req.method !== 'GET' ||
            req.headers.host !== `127.0.0.1:${address.port}` ||
            req.headers.range ||
            req.headers['sec-fetch-site'] === 'cross-site'
        )
            return reject();
        // `?again`: a module fetched anew at a fresh address (src/state/code_parts.ts).
        const match = /^\/(?:[a-f0-9-]{36}\/)?([^/?]*)(?:\?again)?$/.exec(req.url);
        if (!match) return reject();
        const name = match[1] || 'index.html',
            asset = assets.get(name);
        if (!asset) return reject();
        requested.push(name);
        if (dropped?.test(name)) {
            dropped = null;
            res.writeHead(503);
            return res.end();
        }
        if (unreachable?.test(name)) {
            res.writeHead(503);
            return res.end();
        }
        if (gone?.test(name)) return reject();
        res.setHeader(
            'Cache-Control',
            asset.immutable && !revalidated?.test(name)
                ? 'public, max-age=31536000, immutable'
                : 'no-cache',
        );
        res.setHeader('ETag', asset.etag);
        res.setHeader('X-Content-Type-Options', 'nosniff');
        res.setHeader('Referrer-Policy', 'no-referrer');
        res.setHeader(
            'Content-Security-Policy',
            "default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; style-src 'self' 'unsafe-inline'; font-src 'self'; connect-src 'self'; worker-src 'self'; frame-src 'self'; img-src 'self' blob:; base-uri 'none'; form-action 'none'; frame-ancestors 'self'",
        );
        res.setHeader('Content-Type', typeOf(name));
        if (Object.keys(asset.variants).length) res.setHeader('Vary', 'Accept-Encoding');
        if (req.headers['if-none-match'] === asset.etag) {
            res.writeHead(304);
            return res.end();
        }
        const accepted = new Set(
            String(req.headers['accept-encoding'] ?? '')
                .split(',')
                .map((part) => part.split(';')[0].trim()),
        );
        const encoding = ['br', 'gzip'].find((e) => accepted.has(e) && asset.variants[e]);
        if (encoding) res.setHeader('Content-Encoding', encoding);
        res.end(encoding ? asset.variants[encoding] : asset.bytes);
    });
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
        url: `http://127.0.0.1:${address.port}/${randomUUID()}/`,
        requested,
        unreachable: (pattern) => {
            unreachable = pattern;
        },
        // A test's: answers 503 for the next file name it matches, once, as a link that drops one
        // request would leave it unfetched.
        dropOnce: (pattern) => {
            dropped = pattern;
        },
        // A test's: answers 404 for each file name it matches, as a host that pruned it would.
        gone: (pattern) => {
            gone = pattern;
        },
        // Serves the release deployed into `next` from now on (tools/release_files.mjs deploy).
        deploy: async (next) => {
            assets = await releaseAssets(next);
        },
        close: async () => {
            for (const socket of sockets) socket.destroy();
            await new Promise((resolve) => server.close(resolve));
        },
    };
}
if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    const app = await launchBrowserEditor(process.argv[2]);
    console.log(app.url);
    for (const signal of ['SIGINT', 'SIGTERM']) process.once(signal, () => void app.close());
}
