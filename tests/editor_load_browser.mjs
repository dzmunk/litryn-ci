// The editor's load budget (docs/EDITOR_APP.md, Loading): a first and a repeat visit
// of the built app, in Chrome or Firefox, on the native or the browser-engine route. It measures
// the bytes of the app's own assets fetched before the first publication is shown (the page,
// its scripts, its stylesheet and its faces), the first paint, and the time until that first
// publication makes the page editable (the app's `litryn-editable` mark), and fails when a
// number exceeds its budget in apps/editor/load-budget.json.
//
//   node tests/editor_load_browser.mjs <worker> <browser> [native|wasm] [--throttled] [--write]
//
// `--throttled` (the browser-engine route) loads over a slow link (docs/EDITOR_PERFORMANCE.md,
// "Load on a slow link"): every request through tests/throttled_link.mjs, 10 Mbit/s with 40 ms
// before each response, the browser held to a quarter of one CPU. Its lane also holds the bytes
// the link carried before each visit was editable: the engine's module and faces too on a first
// visit, and what a repeat visit still fetches past its service worker.
//
// `--write` lowers the budgets this run measured below (each to the measured number with
// headroom: 2 % and a whole KiB, at least one, for bytes; twice the time, and at least a second more, for
// times, which vary with the machine's load) and adds missing ones; it never raises a budget.
// The bytes lane is the route's, shared by both browsers; Firefox may fetch fewer of the faces
// before the first publication is shown, so only a Chrome run writes it (a Firefox run checks it).
// A raise is an edit of the budget file by hand, so it is always a visible, reviewed diff.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { throttledLink } from './throttled_link.mjs';

const args = process.argv.slice(2).filter((arg) => !arg.startsWith('--'));
const write = process.argv.includes('--write');
const throttled = process.argv.includes('--throttled');
const [worker, browser = 'google-chrome', route = 'native'] = args;
const budgetFile = path.join(
    path.dirname(fileURLToPath(import.meta.url)),
    '../apps/editor/load-budget.json',
);
const lane = `${route}-${/firefox/.test(browser) ? 'firefox' : 'chrome'}${throttled ? '-throttled' : ''}`;
assert(!throttled || route === 'wasm', 'The slow link is measured on the browser-engine route');

const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
              inspectionAssets:
                  process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });

// The app's own assets by kind; the engine's, the publication's and the session's requests are
// not the app's load.
// A release names its files by content too (`app.<sixteen hex digits>.js`).
const KINDS = `[['script',/^(app|chunk-[A-Z0-9]+)(\\.[0-9a-f]{16})?\\.js$/],['style',/^style(\\.[0-9a-f]{16})?\\.css$/],['fonts',/\\.woff2$/]]`;
const MEASURE = `(()=>{
    const editable = performance.getEntriesByName('litryn-editable')[0].startTime;
    const paint = performance.getEntriesByName('first-contentful-paint')[0];
    const files = [];
    for (const entry of [...performance.getEntriesByType('navigation'), ...performance.getEntriesByType('resource')]) {
        const url = new URL(entry.name);
        const name = url.pathname.split('/').pop();
        if (url.origin !== location.origin || entry.startTime > editable) continue;
        // The page is the navigation; a frame's page is the publication's.
        const kind = entry.entryType === 'navigation' ? ['html'] : ${KINDS}.find(([, pattern]) => pattern.test(name));
        if (kind) files.push([kind[0], entry.entryType === 'navigation' ? 'index.html' : name, entry.encodedBodySize]);
    }
    const revealed = performance.getEntriesByName('litryn-revealed')[0].startTime;
    const timeline = [...performance.getEntriesByType('navigation'), ...performance.getEntriesByType('resource'), ...performance.getEntriesByType('paint')].map(e=>[e.name.split('/').pop().slice(0,40), Math.round(e.startTime), Math.round(e.responseEnd ?? 0), e.transferSize, e.initiatorType]).concat(performance.getEntriesByType('mark').map(m=>['MARK '+m.name, Math.round(m.startTime)]));
    return { timeline, files, paintMs: Math.round(paint ? paint.startTime : NaN), editableMs: Math.round(editable), revealedMs: Math.round(revealed), start: window.litrynStart };
})()`;
// The first frames (src/core/shell_reveal.ts), watched from before the page parses: each frame
// until the shell shows, whether the start mark showed, which element of the shell was visible
// before then (none may be), and the page's ground in the first frame with a body.
const WATCH_START = `() => {
    const seen = (window.litrynStart = { frames: 0, mark: false, shell: null, ground: null, dark: null });
    const look = () => {
        const root = document.documentElement;
        if (root && !root.hasAttribute('data-starting')) return;
        if (document.body) {
            seen.frames++;
            seen.ground ??= getComputedStyle(root).backgroundColor;
            seen.dark ??= matchMedia('(prefers-color-scheme: dark)').matches;
            for (const element of document.body.children) {
                const style = getComputedStyle(element), box = element.getBoundingClientRect();
                if (style.display === 'none' || box.width * box.height === 0) continue;
                if (element.id === 'start') seen.mark ||= element.textContent.includes('Starting Litryn');
                else if (style.opacity !== '0' && style.visibility !== 'hidden')
                    seen.shell ??= element.id || element.tagName;
            }
        }
        requestAnimationFrame(look);
    };
    requestAnimationFrame(look);
}`;
// The page's inline first frame paints the tokens' ground and mark colours (apps/editor/src/index.html).
const tokens = fs.readFileSync('apps/editor/src/ui/styles/tokens.css', 'utf8');
const token = (block, name) =>
    new RegExp(`${name}: (#[0-9a-f]{6});`).exec(tokens.slice(tokens.indexOf(block)))[1];
const page = fs.readFileSync('apps/editor/src/index.html', 'utf8');
const inline = page.slice(page.indexOf('<style>'), page.indexOf('</style>'));
const dark = inline.indexOf('prefers-color-scheme: dark');
for (const [block, from] of [
    [':root {', 0],
    [":root[data-theme='dark']", dark],
])
    for (const [name, property] of [
        ['--c-bar', 'background'],
        ['--c-fg-3', 'color'],
    ])
        assert(
            inline.slice(from).includes(`${property}: ${token(block, name)};`),
            `The first frame's ${property} is ${name} of ${block}`,
        );
const rgb = (hex) => `rgb(${[1, 3, 5].map((k) => parseInt(hex.slice(k, k + 2), 16)).join(', ')})`;
// The bytes of the files a visit loaded before it was editable. The native host serves each file
// as it is, so the browser's encoded size is its size. The browser-engine app is served
// compressed, but a response its service worker gives reports the body it decoded: there each
// file counts as its served form, the Brotli copy beside it where there is one.
const servedSize = (name) => {
    for (const file of [name + '.br', name])
        try {
            return fs.statSync(path.join(process.env.LITRYN_BROWSER_ASSETS, file)).size;
        } catch (error) {
            if (error.code !== 'ENOENT') throw error;
        }
    throw Error(`${name} is not a file of the browser app`);
};
function fileBytes(files) {
    const bytes = { html: 0, script: 0, style: 0, fonts: 0 };
    for (const [kind, name, encoded] of files)
        bytes[kind] += route === 'wasm' ? servedSize(name) : encoded;
    bytes.total = bytes.html + bytes.script + bytes.style + bytes.fonts;
    return bytes;
}

const link = throttled ? await throttledLink(app.url) : null;
const FILLED = `new Promise((resolve) => {
    navigator.serviceWorker.addEventListener('message', (event) => {
        if (event.data?.kind === 'litryn-filled') resolve(true);
    });
    navigator.serviceWorker.controller.postMessage({ kind: 'litryn-fill' });
})`;
// No form submits the page (its policy is `form-action 'none'`): a form the app has no handler
// for, as a part's form is before the part loads, has its submission refused too.
const NO_SUBMIT = `(() => {
    const form = document.createElement('form');
    document.body.append(form);
    const sent = form.dispatchEvent(new SubmitEvent('submit', { bubbles: true, cancelable: true }));
    form.remove();
    return !sent;
})()`;
async function visit(b) {
    link?.take();
    await b.navigate(link?.url ?? app.url);
    await b.wait(async () => {
        try {
            return await b.evaluate(`performance.getEntriesByName('litryn-revealed').length > 0`);
        } catch {
            return false; // the browser route redirects once to its own page while loading
        }
    });
    const { files, start, timeline, ...measure } = await b.evaluate(MEASURE);
    console.log('TIMELINE', JSON.stringify(timeline.sort((x,y)=>x[1]-y[1])), JSON.stringify(start));
    // One calm first frame: the start mark on the theme's ground, and no part of the shell before
    // it shows whole.
    assert(start.frames > 0 && start.mark, `The start mark shows first (${JSON.stringify(start)})`);
    assert.equal(start.shell, null, 'No part of the shell shows before it is complete');
    assert.equal(
        start.ground,
        rgb(token(start.dark ? ":root[data-theme='dark']" : ':root {', '--c-bar')),
        "The first frame's ground is the theme's",
    );
    measure.bytes = fileBytes(files);
    // How many files of each kind: split code that fragments costs requests as well as bytes.
    measure.requests = {};
    for (const [kind] of files) measure.requests[kind] = (measure.requests[kind] ?? 0) + 1;
    if (link) measure.wireBytes = link.take().reduce((sum, transfer) => sum + transfer.bytes, 0);
    return measure;
}

let measured;
try {
    await withEditorBrowser(
        browser,
        async (b) => {
            if (b.firefox)
                await b.call('script.addPreloadScript', { functionDeclaration: WATCH_START });
            else
                await b.call('Page.addScriptToEvaluateOnNewDocument', {
                    source: `(${WATCH_START})()`,
                });
            const first = await visit(b);
            assert.equal(await b.evaluate(NO_SUBMIT), true, 'no form submits the page');
            // A repeat visit comes later: on the browser-engine route the first has let the
            // service worker hold the whole release (what it fetches for that is not the
            // repeat visit's).
            if (route === 'wasm') await b.evaluate(FILLED);
            const repeat = await visit(b);
            measured = { first, repeat };
        },
        { cpuQuota: throttled ? '25%' : undefined },
    );
    // Experiment: the same two visits with no start watcher.
    for (let round = 0; round < 2; round++)
        await withEditorBrowser(browser, async (b) => {
            const plain = async () => {
                await b.navigate(app.url);
                await b.wait(async () => {
                    try {
                        return await b.evaluate(`performance.getEntriesByName('litryn-revealed').length > 0`);
                    } catch {
                        return false;
                    }
                });
                const { timeline, files, start, ...m } = await b.evaluate(MEASURE);
                console.log('TIMELINE-PLAIN', JSON.stringify(timeline.sort((x,y)=>x[1]-y[1])));
                return m;
            };
            const first = await plain();
            const repeat = await plain();
            console.log('NOWATCH', JSON.stringify({ first, repeat }));
        });
} finally {
    await link?.close();
    await app.close();
}

const budget = JSON.parse(fs.readFileSync(budgetFile, 'utf8'));
const numbers = {
    bytes: measured.first.bytes,
    [lane]: {
        firstPaintMs: measured.first.paintMs,
        firstEditableMs: measured.first.editableMs,
        repeatPaintMs: measured.repeat.paintMs,
        repeatEditableMs: measured.repeat.editableMs,
        ...(throttled && {
            firstWireBytes: measured.first.wireBytes,
            repeatWireBytes: measured.repeat.wireBytes,
        }),
    },
};
// A repeat visit served wholly by the service worker moves no bytes on the link.
for (const [name, value] of Object.entries(numbers[lane]))
    assert(
        Number.isFinite(value) && (value > 0 || name === 'repeatWireBytes'),
        `${lane} ${name} measured (${value})`,
    );
assert(numbers.bytes.script > 0 && numbers.bytes.style > 0, 'the app assets measured');
// Bytes depend on the build (and in Firefox on which faces it fetched in time); times on the lane.
const bytesKey = `bytes-${route}`;
// The first load's script requests, exactly: code split so that it fragments costs a request a
// piece (the faces a browser fetches in time vary, so they have none).
const requestsKey = `requests-${route}`;
const checks = [
    ...Object.entries(numbers.bytes).map(([name, value]) => [bytesKey, name, value]),
    [requestsKey, 'script', measured.first.requests.script],
    ...Object.entries(numbers[lane]).map(([name, value]) => [lane, name, value]),
];
const headroom = (group, name, value) =>
    group === requestsKey
        ? value
        : group.startsWith('bytes') || name.endsWith('Bytes')
          ? Math.max(1, Math.ceil((value * 1.02) / 1024)) * 1024
          : Math.ceil(Math.max(value * 2, value + 1000) / 100) * 100;
const failures = [];
for (const [group, name, value] of checks) {
    const limit = budget[group]?.[name];
    if (write && !(group === bytesKey && /firefox/.test(browser))) {
        const next = headroom(group, name, value);
        if (limit === undefined || next < limit) (budget[group] ??= {})[name] = next;
    } else if (limit === undefined)
        failures.push(`${group} ${name}: no budget (measured ${value})`);
    else if (value > limit) failures.push(`${group} ${name}: ${value} exceeds its budget ${limit}`);
}
if (write) fs.writeFileSync(budgetFile, JSON.stringify(budget, null, 4) + '\n');
console.log(JSON.stringify({ lane, ...measured }));
assert.deepEqual(failures, [], 'The load stays within its budget');
console.log(`PASS editor load budget (${lane}${write ? ', budget written' : ''})`);
