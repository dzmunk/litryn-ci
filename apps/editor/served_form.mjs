// The browser app as a static host serves it (docs/EDITOR_APP.md, "Serving the browser app"):
// every file also under a content-hashed name, cached as immutable; the page and the files the
// service worker anchors (index.html, manifest.json, browser-service.js) under their own names,
// revalidated; Brotli and gzip copies beside each file that compresses. The service worker holds
// one release's map of names to hashed names, so the files of two releases never mix.
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { Worker } from 'node:worker_threads';
import { createHash } from 'node:crypto';
import { contentNamed, hashedName } from './browser/hashed_name.mjs';

export { contentNamed, hashedName };

const copyDirectory = '.earlier-compressed';
// An interrupted build can leave compressed copies here. Only writeServedForm
// reads the directory and validates those copies against their original bytes.
export const manifestInput = (name) =>
    name !== 'manifest.json' && name !== copyDirectory && !servedOutput(name);

const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');
// The served form's own files: hashed and compressed copies, and the service worker. A build
// lists the files it made without them, and a new build in the same directory replaces them.
export const servedOutput = (name) =>
    /\.[0-9a-f]{16}(\.[^.]+)?(\.(br|gz))?$/.test(name) ||
    /\.(br|gz)$/.test(name) ||
    /^browser-service\.js/.test(name) ||
    releaseList(name);
// The list of a release's hashed files, which a host keeps beside them (releaseListName).
export const releaseList = (name) => /^release-[0-9a-f]{16}\.json$/.test(name);
// The list's name for the release whose manifest.json has this SHA-256.
export const releaseListName = (sha) => `release-${sha.slice(0, 16)}.json`;
// Files the page never loads: source maps and the bundles' legal comments.
const unloaded = (name) => name.endsWith('.map') || name.endsWith('.LEGAL.txt');
// Already compressed: a second compression only costs.
const compressed = (name) => /\.(woff2|png|jpg)$/.test(name);

// A release module carries code and data only: a custom section (names, debug information, a
// source map's address) refuses the build.
export function releaseModule(name, bytes) {
    let at = 8;
    const leb = () => {
        let value = 0,
            shift = 0,
            byte;
        do {
            byte = bytes[at++];
            value += (byte & 0x7f) * 2 ** shift;
            shift += 7;
        } while (byte & 0x80);
        return value;
    };
    while (at < bytes.length) {
        const id = bytes[at++],
            size = leb(),
            end = at + size;
        if (id === 0) {
            const length = leb();
            const section = bytes.subarray(at, at + length).toString();
            throw Error(`${name} carries the custom section ${section}: build it for release`);
        }
        at = end;
    }
}

// Before the manifest: the page and its stylesheet name the hashed files a first visit fetches
// before the service worker controls it (the stylesheet, the start script, the faces), at the
// origin's root, so a session's own path and the next one's share them in the browser's cache.
export async function nameHashedReferences(out) {
    const hashOf = async (name) => sha256(await fs.readFile(path.join(out, name)));
    const names = (await fs.readdir(out)).filter((name) => !unloaded(name));
    const css = path.join(out, 'style.css');
    let style = await fs.readFile(css, 'utf8');
    for (const name of names)
        if (style.includes(`url(${name})`))
            style = style.replaceAll(
                `url(${name})`,
                `url(/${hashedName(name, await hashOf(name))})`,
            );
    await fs.writeFile(css, style);
    const page = path.join(out, 'index.html');
    let html = await fs.readFile(page, 'utf8');
    for (const name of names)
        if (name !== 'index.html' && html.includes(`="${name}"`))
            html = html.replaceAll(`="${name}"`, `="/${hashedName(name, await hashOf(name))}"`);
    await fs.writeFile(page, html);
}

// The compressed copies of the served files, made on worker threads across the cores, as many at
// once as half the free memory allows (Brotli at quality 11 takes some multiple of its input),
// the largest first. Each job is served_compress.mjs's.
async function compressAll(jobs) {
    const budget = os.freemem() / 2;
    const cost = (job) => 128 * 2 ** 20 + 6 * job.size;
    const waiting = [...jobs].sort((a, b) => b.size - a.size);
    const workers = Array.from(
        { length: Math.max(1, Math.min(os.availableParallelism(), waiting.length)) },
        () => new Worker(new URL('./served_compress.mjs', import.meta.url)),
    );
    const results = new Map();
    let reserved = 0;
    try {
        await new Promise((resolve, reject) => {
            let running = 0;
            const next = () => {
                if (!waiting.length && !running) return resolve();
                for (const worker of workers) {
                    if (worker.busy || !waiting.length) continue;
                    const job = waiting[0];
                    // One job always runs, however large; more only within the budget.
                    if (running && reserved + cost(job) > budget) break;
                    waiting.shift();
                    worker.busy = true;
                    running++;
                    reserved += cost(job);
                    worker.once('message', ({ result, error }) => {
                        worker.busy = false;
                        running--;
                        reserved -= cost(job);
                        if (error) return reject(Error(`Compressing ${job.source}: ${error}`));
                        results.set(job, result);
                        next();
                    });
                    worker.postMessage(job.message);
                }
            };
            for (const worker of workers) worker.once('error', reject);
            next();
        });
    } finally {
        await Promise.all(workers.map((worker) => worker.terminate()));
    }
    return results;
}

const COMPRESSED_FORMS = ['.br', '.gz'];
// The compressed copies of a content-named file (a hashed copy or a chunk): the same name means the
// same content, so a later build may take them, once they decompress to that content.
const earlierCopy = (name) => {
    const form = COMPRESSED_FORMS.find((suffix) => name.endsWith(suffix));
    const stem = form && name.slice(0, -form.length);
    return !!stem && (/\.[0-9a-f]{16}(\.[^.]+)?$/.test(stem) || contentNamed(stem));
};

// The service worker's code (browser/service.mjs bundled), which reads its release's names,
// LITRYN_RELEASE and LITRYN_ASSETS, as the served form writes them before it.
async function serviceWorkerCode(root) {
    const { build } = await import('esbuild');
    const result = await build({
        entryPoints: [path.join(root, 'apps/editor/browser/service.mjs')],
        bundle: true,
        write: false,
        format: 'esm',
        target: ['chrome123', 'firefox120'],
        legalComments: 'none',
    });
    return Buffer.from(result.outputFiles[0].contents);
}

// After the manifest: the hashed copies, the service worker holding their map, and the
// compressed copies of every served file. `earlier` names directories holding an earlier build's
// compressed copies (another release, a cache), which this build takes where they are of the same
// content; the directory's own copies from its last build count too.
export async function writeServedForm(out, root, manifest, { earlier = [] } = {}) {
    const kept = path.join(out, copyDirectory);
    await fs.mkdir(kept, { recursive: true });
    for (const name of await fs.readdir(out))
        if (earlierCopy(name)) await fs.rename(path.join(out, name), path.join(kept, name));
        else if (servedOutput(name)) await fs.rm(path.join(out, name));
    // The manifest names the service worker's code by its SHA-256, so a release whose worker
    // alone changes has another manifest: a starting page compares manifests, not workers
    // (browser/start.mjs).
    const worker = await serviceWorkerCode(root);
    const manifestPath = path.join(out, 'manifest.json');
    const named = JSON.parse(await fs.readFile(manifestPath, 'utf8'));
    named.serviceWorkerSha256 = sha256(worker);
    await fs.writeFile(manifestPath, JSON.stringify(named, null, 2) + '\n');
    const manifestBytes = await fs.readFile(manifestPath);
    const files = { ...manifest.files, 'manifest.json': sha256(manifestBytes) };
    const assets = {};
    for (const [name, sha] of Object.entries(files)) {
        if (unloaded(name)) continue;
        assets[name] = hashedName(name, sha);
        if (name.endsWith('.wasm')) releaseModule(name, await fs.readFile(path.join(out, name)));
        if (assets[name] !== name)
            await fs.copyFile(path.join(out, name), path.join(out, assets[name]));
    }
    // The worker is its code after its release's two names: the release (the manifest's SHA-256)
    // and the map of file names to hashed names.
    await fs.writeFile(
        path.join(out, 'browser-service.js'),
        Buffer.concat([
            Buffer.from(
                `const LITRYN_RELEASE = ${JSON.stringify(files['manifest.json'])};\n` +
                    `const LITRYN_ASSETS = ${JSON.stringify(assets)};\n`,
            ),
            worker,
        ]),
    );
    // The release's list of its hashed files, compressed copies included: a host keeps each file
    // while a kept release names it (tools/release_files.mjs).
    const listed = [];
    // Each served name with the name it is copied to: compressed once, written for both (a chunk,
    // content-named, is the one name).
    const served = [
        ['browser-service.js'],
        ...Object.entries(assets).map(([name, copy]) => (copy === name ? [name] : [name, copy])),
    ];
    const content = new Set(Object.values(assets));
    const jobs = [];
    for (const names of served) {
        if (compressed(names[0])) continue;
        const source = path.join(out, names[0]);
        const named = names.find((name) => content.has(name));
        const places = (suffix) =>
            named ? [kept, ...earlier].map((dir) => path.join(dir, named + suffix)) : [];
        jobs.push({
            names,
            source,
            size: (await fs.stat(source)).size,
            message: {
                source,
                names: names.map((name) => path.join(out, name)),
                earlier: Object.fromEntries(COMPRESSED_FORMS.map((s) => [s, places(s)])),
            },
        });
    }
    const results = await compressAll(jobs);
    let reused = 0;
    for (const job of jobs) reused += results.get(job).reused;
    for (const job of jobs)
        for (const suffix of results.get(job).written)
            for (const name of job.names) if (content.has(name)) listed.push(name + suffix);
    for (const name of await fs.readdir(kept)) await fs.unlink(path.join(kept, name));
    await fs.rmdir(kept);
    for (const name of Object.values(assets)) listed.push(name);
    await fs.writeFile(
        path.join(out, releaseListName(files['manifest.json'])),
        JSON.stringify({ release: files['manifest.json'], files: listed.sort() }, null, 1) + '\n',
    );
    return { compressed: jobs.length, reused };
}
