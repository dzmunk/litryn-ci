// Static localhost launcher for the browser-owned engine. No native process,
// uploaded documents or editing API exists here. Deploy these same assets via HTTPS.
import http from 'node:http';
import fs from 'node:fs/promises';
import path from 'node:path';
import { createHash, randomUUID } from 'node:crypto';
import { fileURLToPath } from 'node:url';
export async function launchBrowserEditor(directory) {
    const root = path.resolve(directory),
        manifest = JSON.parse(await fs.readFile(path.join(root, 'manifest.json'), 'utf8'));
    if (manifest.execution !== 'browser-lua51-v1') throw Error('Expected browser engine assets');
    const assets = new Map();
    for (const [name, hash] of Object.entries(manifest.files)) {
        if (path.basename(name) !== name) throw Error('Invalid asset filename');
        const bytes = await fs.readFile(path.join(root, name));
        if (createHash('sha256').update(bytes).digest('hex') !== hash)
            throw Error('Asset mismatch: ' + name);
        assets.set(name, bytes);
    }
    assets.set('manifest.json', Buffer.from(JSON.stringify(manifest)));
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
        const match = /^\/(?:[a-f0-9-]{36}\/)?([^/?]*)$/.exec(req.url);
        if (!match) return reject();
        const name = match[1] || 'index.html',
            bytes = assets.get(name);
        if (!bytes) return reject();
        res.setHeader('Cache-Control', 'no-store');
        res.setHeader('X-Content-Type-Options', 'nosniff');
        res.setHeader('Referrer-Policy', 'no-referrer');
        res.setHeader(
            'Content-Security-Policy',
            "default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; style-src 'self' 'unsafe-inline'; connect-src 'self'; worker-src 'self'; frame-src 'self'; img-src 'self' blob:; base-uri 'none'; form-action 'none'; frame-ancestors 'self'",
        );
        res.setHeader(
            'Content-Type',
            name.endsWith('.wasm')
                ? 'application/wasm'
                : name.endsWith('.js') || name.endsWith('.mjs')
                  ? 'text/javascript'
                  : name.endsWith('.html')
                    ? 'text/html'
                    : name.endsWith('.css')
                      ? 'text/css'
                      : name.endsWith('.json')
                        ? 'application/json'
                        : 'text/plain; charset=utf-8',
        );
        res.end(bytes);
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
