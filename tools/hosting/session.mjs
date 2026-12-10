// Runs entirely inside the per-visitor filesystem/network/PID sandbox.
import fs from 'node:fs/promises';
import http from 'node:http';
import os from 'node:os';
import assert from 'node:assert/strict';
import { launchEditor } from '/release/source/tools/editor.mjs';
// Refuse accidental execution without the intended filesystem/network boundary.
assert.deepEqual(
    Object.keys(os.networkInterfaces()).filter((n) => n !== 'lo'),
    [],
);
await assert.rejects(fs.access('/home/david'), { code: 'ENOENT' });
const app = await launchEditor({
    worker: '/release/build/editor-native/litryn_editor_worker',
    editorAssets: '/release/build/editor-app',
    inspectionAssets: '/release/build/inspection',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
        (s) => `/release/source/tests/fonts/tinos/Tinos-${s}.ttf`,
    ),
});
const url = new URL(app.url);
const bridge = http.createServer((req, res) => {
    if (req.headers.host !== url.host || !req.url.startsWith(url.pathname)) {
        res.writeHead(403);
        res.end();
        return;
    }
    const upstream = http.request(
        {
            hostname: '127.0.0.1',
            port: url.port,
            path: req.url,
            method: req.method,
            headers: req.headers,
        },
        (reply) => {
            res.writeHead(reply.statusCode, reply.headers);
            reply.pipe(res);
        },
    );
    upstream.on('error', () => {
        if (!res.headersSent) res.writeHead(502);
        res.end('Editor worker unavailable');
    });
    req.on('aborted', () => upstream.destroy());
    res.on('close', () => {
        if (!res.writableEnded) upstream.destroy();
    });
    req.pipe(upstream);
});
bridge.headersTimeout = 5000;
bridge.requestTimeout = 10000;
await new Promise((resolve, reject) => {
    bridge.once('error', reject);
    bridge.listen('/session/backend.sock', resolve);
});
await fs.chmod('/session/backend.sock', 0o600);
await fs.writeFile(
    '/session/info.tmp',
    JSON.stringify({ url: app.url, build: app.snapshot().build }),
);
await fs.rename('/session/info.tmp', '/session/info.json');
for (const signal of ['SIGTERM', 'SIGINT'])
    process.once(signal, () => {
        bridge.close();
        void app.close().finally(() => process.exit());
    });
