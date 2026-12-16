// The browser app's served form (docs/EDITOR_APP.md, "Serving the browser app"), on a small
// release: hashed copies served immutable and named by the page and its stylesheet, the page and
// the manifest revalidated by digest, Brotli and gzip copies negotiated, a service worker that
// holds this release's map, and the refusals: a compressed copy that differs, a hashed copy that
// differs, a service worker of another release, a Wasm module with a custom section. And releases
// stay reachable: a deploy is additive, so release A's hashed files are still served once B is
// deployed, until a prune finds no release kept that names them.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import {
    hashedName,
    manifestInput,
    nameHashedReferences,
    releaseModule,
    writeServedForm,
} from '../apps/editor/served_form.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { deploy, prune } from '../tools/release_files.mjs';

const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');
const out = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-served-'));
// A module with a type section only, then the same with a `name` custom section.
const wasm = Buffer.from([0, 0x61, 0x73, 0x6d, 1, 0, 0, 0, 1, 1, 0]);
const named = Buffer.concat([wasm, Buffer.from([0, 5, 4, 0x6e, 0x61, 0x6d, 0x65])]);
try {
    const files = {
        'app.js': `export const text = ${JSON.stringify('Litryn '.repeat(400))};\n`,
        'browser-start.js': "await import('./app.js');\n",
        // A chunk of the app's code, named by esbuild's hash of its content.
        'chunk-AAAA2345.js': `export const part = ${JSON.stringify('part '.repeat(400))};\n`,
        'face.woff2': 'woff2 bytes that do not compress',
        'engine.wasm': wasm,
    };
    for (const [name, bytes] of Object.entries(files))
        await fs.writeFile(path.join(out, name), bytes);
    await fs.writeFile(
        path.join(out, 'style.css'),
        '@font-face{src:url(face.woff2)}\nbody{margin:0}\n'.repeat(20),
    );
    await fs.writeFile(
        path.join(out, 'index.html'),
        '<link rel="stylesheet" href="style.css"><script type="module" src="browser-start.js"></script>\n',
    );
    await nameHashedReferences(out);
    const manifest = { execution: 'browser-lua51-v1', files: {} };
    for (const name of [...Object.keys(files), 'style.css', 'index.html'])
        manifest.files[name] = sha(await fs.readFile(path.join(out, name)));
    await fs.writeFile(path.join(out, 'manifest.json'), JSON.stringify(manifest));
    const first = await writeServedForm(out, process.cwd(), manifest);
    assert.equal(first.reused, 0, 'a first build compresses everything');

    const hashed = (name) => hashedName(name, manifest.files[name]);
    // A second build takes the copies its directory's last build made, byte for byte; a copy under
    // the same name that is not of that content (a cache's) is compressed again.
    const copies = async () => {
        const all = {};
        for (const name of await fs.readdir(out))
            if (/\.(br|gz)$/.test(name)) all[name] = await fs.readFile(path.join(out, name));
        return all;
    };
    const made = await copies();
    // Simulate interruption after the first copy was set aside. A rebuild
    // skips the directory when hashing its inputs and recovers the copy.
    const kept = '.earlier-compressed';
    await fs.mkdir(path.join(out, kept));
    const firstCopy = hashed('app.js') + '.br';
    await fs.rename(path.join(out, firstCopy), path.join(out, kept, firstCopy));
    assert(!manifestInput(kept));
    assert(manifestInput('app.js'));
    assert((await writeServedForm(out, process.cwd(), manifest)).reused > 0, 'copies reused');
    assert.deepEqual(await copies(), made, 'reused copies are the same bytes');
    const cache = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-served-cache-'));
    try {
        const appCopy = hashed('app.js') + '.br';
        await fs.writeFile(
            path.join(cache, appCopy),
            zlib.brotliCompressSync(Buffer.from('other')),
        );
        await fs.rm(path.join(out, appCopy));
        await writeServedForm(out, process.cwd(), manifest, { earlier: [cache] });
        assert.deepEqual(await copies(), made, "another content's copy is not taken");
    } finally {
        await fs.rm(cache, { recursive: true, force: true });
    }
    await assert.rejects(fs.access(path.join(out, '.earlier-compressed')), 'no copies left over');
    const html = await fs.readFile(path.join(out, 'index.html'), 'utf8');
    assert(html.includes(`href="/${hashed('style.css')}"`), 'the page names the hashed stylesheet');
    assert(html.includes(`src="/${hashed('browser-start.js')}"`), 'and the hashed start script');
    assert(
        (await fs.readFile(path.join(out, 'style.css'), 'utf8')).includes(
            `url(/${hashed('face.woff2')})`,
        ),
        'the stylesheet names the hashed face',
    );
    const service = await fs.readFile(path.join(out, 'browser-service.js'), 'utf8');
    for (const name of Object.keys(manifest.files))
        assert(service.includes(hashed(name)), `the service worker maps ${name}`);
    // The manifest names the worker's code, which follows its two names.
    const code = service.split('\n').slice(2).join('\n');
    const written = JSON.parse(await fs.readFile(path.join(out, 'manifest.json'), 'utf8'));
    assert.equal(written.serviceWorkerSha256, sha(code), "the manifest names the worker's code");
    await assert.rejects(fs.access(path.join(out, 'face.woff2.br')), 'a woff2 is not recompressed');

    const app = await launchBrowserEditor(out);
    try {
        const get = (name, headers = {}) =>
            fetch(new URL(name, app.url), {
                headers: { 'accept-encoding': 'identity', ...headers },
            });
        let response = await get(hashed('app.js'));
        assert.equal(response.status, 200);
        assert.equal(response.headers.get('cache-control'), 'public, max-age=31536000, immutable');
        assert.equal(await response.text(), files['app.js']);
        // A chunk is served under its own content name, as immutable.
        assert.equal(hashed('chunk-AAAA2345.js'), 'chunk-AAAA2345.js');
        response = await get('chunk-AAAA2345.js');
        assert.equal(response.headers.get('cache-control'), 'public, max-age=31536000, immutable');
        assert.equal(await response.text(), files['chunk-AAAA2345.js']);
        response = await get('');
        assert.equal(response.headers.get('cache-control'), 'no-cache');
        const etag = response.headers.get('etag');
        assert.equal(etag, `"${manifest.files['index.html']}"`);
        assert.equal((await get('', { 'if-none-match': etag })).status, 304);
        // Encodings: Node's fetch decodes the body, so compare the bytes on the wire by length.
        for (const [encoding, decode] of [
            ['br', zlib.brotliDecompressSync],
            ['gzip', zlib.gunzipSync],
        ]) {
            const raw = await new Promise((resolve, reject) =>
                import('node:http').then(({ get: request }) =>
                    request(
                        new URL(hashed('app.js'), app.url),
                        { headers: { 'accept-encoding': `${encoding}, identity` } },
                        (res) => {
                            const chunks = [];
                            res.on('data', (chunk) => chunks.push(chunk));
                            res.on('end', () => resolve({ res, body: Buffer.concat(chunks) }));
                        },
                    ).on('error', reject),
                ),
            );
            assert.equal(raw.res.headers['content-encoding'], encoding);
            assert.equal(raw.res.headers.vary, 'Accept-Encoding');
            assert.equal(decode(raw.body).toString(), files['app.js']);
            assert(raw.body.length < files['app.js'].length / 4);
        }
        assert.equal((await get('missing.js')).status, 404);
    } finally {
        await app.close();
    }

    // Release B beside A: A's files stay served after B's deploy, and a prune keeps them for the
    // days asked after B replaced A, then deletes exactly A's own.
    const listed = async (dir) =>
        JSON.parse(
            await fs.readFile(
                path.join(
                    dir,
                    (await fs.readdir(dir)).find((n) => /^release-/.test(n)),
                ),
                'utf8',
            ),
        ).files;
    const filesA = await listed(out);
    assert(filesA.includes(hashed('app.js')), 'the release lists its hashed files');
    assert(
        filesA.includes('chunk-AAAA2345.js') && filesA.includes('chunk-AAAA2345.js.br'),
        'and its chunks',
    );
    const other = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-served-b-'));
    const site = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-site-'));
    try {
        for (const name of await fs.readdir(out))
            if (!/\.[0-9a-f]{16}|\.(br|gz)$|^release-|^browser-service/.test(name))
                await fs.copyFile(path.join(out, name), path.join(other, name));
        await fs.writeFile(path.join(other, 'app.js'), 'export const text = "B";\n');
        await fs.rm(path.join(other, 'chunk-AAAA2345.js'));
        await fs.writeFile(path.join(other, 'chunk-BBBB2345.js'), 'export const part = "B";\n');
        const manifestB = { ...manifest, files: { ...manifest.files } };
        manifestB.files['app.js'] = sha(await fs.readFile(path.join(other, 'app.js')));
        delete manifestB.files['chunk-AAAA2345.js'];
        manifestB.files['chunk-BBBB2345.js'] = sha('export const part = "B";\n');
        await fs.writeFile(path.join(other, 'manifest.json'), JSON.stringify(manifestB));
        await writeServedForm(other, process.cwd(), manifestB);
        const day = 86400000,
            at = Date.parse('2026-01-01T00:00:00Z');
        await deploy(out, site, new Date(at));
        await deploy(other, site, new Date(at + day));
        const hosted = await launchBrowserEditor(site);
        try {
            const served = async (name) => (await fetch(new URL(name, hosted.url))).status;
            assert.equal(await served(hashed('app.js')), 200, "A's app is still served after B");
            assert.equal(await served('chunk-AAAA2345.js'), 200, "and A's chunk");
            assert.equal(await served(hashedName('app.js', manifestB.files['app.js'])), 200);
            assert.equal(
                await (await fetch(new URL('app.js', hosted.url))).text(),
                'export const text = "B";\n',
            );
        } finally {
            await hosted.close();
        }
        assert.deepEqual(await prune(site, { now: new Date(at + 30 * day) }), []);
        const doomed = await prune(site, { now: new Date(at + 32 * day), dryRun: true });
        const filesB = new Set(await listed(other));
        assert(doomed.length && doomed.every((n) => !filesB.has(n)), 'only what B does not name');
        assert(doomed.includes(hashed('app.js')) && !doomed.includes(hashed('style.css')));
        assert(doomed.includes('chunk-AAAA2345.js') && !doomed.includes('chunk-BBBB2345.js'));
        assert.deepEqual(await prune(site, { now: new Date(at + 32 * day) }), doomed);
        await assert.rejects(fs.access(path.join(site, hashed('app.js'))));
        await fs.access(path.join(site, hashed('style.css')));
    } finally {
        await fs.rm(other, { recursive: true, force: true });
        await fs.rm(site, { recursive: true, force: true });
    }

    // Refusals.
    const br = path.join(out, hashed('app.js') + '.br');
    const good = await fs.readFile(br);
    await fs.writeFile(br, zlib.brotliCompressSync(Buffer.from('other')));
    await assert.rejects(launchBrowserEditor(out), /Compressed asset mismatch/);
    await fs.writeFile(br, good);
    await fs.writeFile(path.join(out, hashed('style.css')), 'other');
    await assert.rejects(launchBrowserEditor(out), /Asset mismatch/);
    await fs.copyFile(path.join(out, 'style.css'), path.join(out, hashed('style.css')));
    await fs.writeFile(path.join(out, 'browser-service.js'), 'self;');
    await assert.rejects(launchBrowserEditor(out), /another release/);
    releaseModule('engine.wasm', wasm);
    assert.throws(() => releaseModule('engine.wasm', named), /custom section name/);
} finally {
    await fs.rm(out, { recursive: true, force: true });
}
console.log('PASS the served form: hashed, revalidated, compressed and checked');
