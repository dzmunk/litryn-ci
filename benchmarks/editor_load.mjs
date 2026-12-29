// The browser-owned editor's load on a throttled profile (docs/EDITOR_PERFORMANCE.md, "Load"):
// a first visit in a fresh browser profile and a repeat visit in the same profile, through a
// 10 Mbit/s link with a 40 ms round trip, the browser held to a quarter of one CPU (a 4x slower
// machine). For each visit: the bytes each request moved over the wire, the first contentful
// paint and the time until the first publication is shown with the source editor present, both
// from the navigation's start (the page's redirect to its own token included).
//
//   node benchmarks/editor_load.mjs <browser-app> [google-chrome|firefox] [--runs N] [--fast]
//
// `--fast` drops the throttles (to check the harness). Prints one JSON line per run, then the
// per-file sizes of the app's assets compressed with Brotli (quality 11) and gzip (level 9).
import fs from 'node:fs/promises';
import path from 'node:path';
import zlib from 'node:zlib';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from '../tests/editor_browser_driver.mjs';
import { jsHook } from '../tests/editor_hooks.mjs';
import { throttledLink } from '../tests/throttled_link.mjs';

const args = process.argv.slice(2);
const option = (name) => {
    const at = args.indexOf(name);
    return at < 0 ? undefined : args.splice(at, 2)[1];
};
const fast = args.includes('--fast');
const runs = Number(option('--runs') ?? 1);
const [assets, browser = 'google-chrome'] = args.filter((arg) => arg !== '--fast');
const profile = fast
    ? { bitsPerSecond: 1e12, latencyMs: 0, cpuQuota: undefined }
    : { bitsPerSecond: 10e6, latencyMs: 40, cpuQuota: '25%' };

// Polled in the page: the first publication shown (the preview's frame active and the pane not
// busy) with the source editor present, and the paint, as wall-clock times.
const PROBE = `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview,pane=document.querySelector(${jsHook('preview.pane')});const paint=performance.getEntriesByName('first-contentful-paint')[0];return{ready:!!(p?.isActive()&&pane?.getAttribute('aria-busy')==='false'&&document.querySelector('.cm-content')),now:performance.timeOrigin+performance.now(),paint:paint?performance.timeOrigin+paint.startTime:null};})()`;

const FILLED = `new Promise((resolve) => {
    navigator.serviceWorker.addEventListener('message', (event) => {
        if (event.data?.kind === 'litryn-filled') resolve(true);
    });
    navigator.serviceWorker.controller.postMessage({ kind: 'litryn-fill' });
})`;

async function visit(b, link) {
    link.take();
    const start = Date.now(),
        from = link.elapsed();
    await b.navigate(link.url);
    let seen;
    for (let i = 0; i < 6000; i++) {
        try {
            seen = await b.evaluate(PROBE);
            if (seen.ready) break;
        } catch {
            // The page's redirect to its own token can take the evaluation's page away.
        }
        await new Promise((resolve) => setTimeout(resolve, 20));
    }
    if (!seen?.ready) throw Error('The editor did not become editable');
    // A paint entry is the document's; the clock is the system's in both processes.
    const transfers = link.take().filter((t) => t.startMs >= 0);
    return {
        paintMs: seen.paint === null ? null : Math.round(seen.paint - start),
        editableMs: Math.round(seen.now - start),
        bytes: transfers.reduce((sum, t) => sum + t.bytes, 0),
        requests: transfers.length,
        // Each request's start and end on the link, from the navigation.
        timeline: transfers.map((t) => [
            t.path.replace(/^\/[a-f0-9-]{36}\//, '/').slice(1) || 'index.html',
            Math.round(t.startMs - from),
            Math.round(t.endMs - from),
        ]),
        files: Object.fromEntries(
            Object.entries(
                transfers.reduce((by, t) => {
                    const name = t.path.replace(/^\/[a-f0-9-]{36}\//, '/').slice(1) || 'index.html';
                    by[name] = (by[name] ?? 0) + t.bytes;
                    return by;
                }, {}),
            ).sort(([a], [b]) => a.localeCompare(b)),
        ),
    };
}

for (let run = 0; run < runs; run++) {
    const app = await launchBrowserEditor(assets);
    const link = await throttledLink(app.url, profile);
    try {
        await withEditorBrowser(
            browser,
            async (b) => {
                const first = await visit(b, link);
                // A repeat visit comes later: the first has let the service worker hold the
                // whole release (what it fetches for that is not the repeat visit's).
                await b.evaluate(FILLED);
                const repeat = await visit(b, link);
                console.log(JSON.stringify({ browser, profile, first, repeat }));
            },
            { cpuQuota: profile.cpuQuota },
        );
    } finally {
        await link.close();
        await app.close();
    }
}

const manifest = JSON.parse(await fs.readFile(path.join(assets, 'manifest.json'), 'utf8'));
const sizes = {};
for (const name of Object.keys(manifest.files).sort()) {
    const bytes = await fs.readFile(path.join(assets, name));
    sizes[name] = {
        bytes: bytes.length,
        brotli: zlib.brotliCompressSync(bytes, {
            params: {
                [zlib.constants.BROTLI_PARAM_QUALITY]: 11,
                [zlib.constants.BROTLI_PARAM_SIZE_HINT]: bytes.length,
            },
        }).length,
        gzip: zlib.gzipSync(bytes, { level: 9 }).length,
    };
}
console.log(JSON.stringify({ sizes }));
