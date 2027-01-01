// One reload after a deploy starts the new release (docs/EDITOR_APP.md, "Serving the browser
// app"): a page of release A is open and its service worker holds the release; release B is
// deployed; the person reloads once, and B's editor shows its pages. Two hosts: one that keeps
// only the newest release (A's files gone), where the deploy also cut A's fill short so A could
// not start again, and the additive one of tools/release_files.mjs, where a second page of A open
// first keeps A through its own reload until it closes. In Chrome a reload that bypasses the
// service worker (Shift+Reload) also shows the pages. Then, with the host down, the page starts
// again from the release its worker holds.
//
//   node tests/editor_release_update_browser.mjs <worker> <browser> wasm
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import fsSync from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { deploy } from '../tools/release_files.mjs';
import { hashedName, servedOutput, writeServedForm } from '../apps/editor/served_form.mjs';
import { check, withEditorBrowser } from './editor_browser_driver.mjs';
import { jsHook } from './editor_hooks.mjs';
import { linkOrCopy } from './temporary_directory.mjs';

const [, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
check(route === 'wasm', 'Releases are served to the browser-engine route');
const releaseA = path.resolve(process.env.LITRYN_BROWSER_ASSETS);
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');

// Release B, as a build of the next commit makes it: its own app, engine and start script (and so
// its own page, which names that script), every other file as A has it, its own manifest, hashed
// copies and service worker. Its app marks the page as B's.
async function nextRelease(into) {
    await fs.mkdir(into, { recursive: true });
    const manifest = JSON.parse(await fs.readFile(path.join(releaseA, 'manifest.json'), 'utf8'));
    const changed = {
        'app.js': '\nglobalThis.litrynRelease = "B";\n',
        'browser-engine.js': '\n// release B\n',
        'browser-start.js': '\n// release B\n',
    };
    const files = {};
    for (const name of Object.keys(manifest.files)) {
        if (name in changed) {
            const bytes = Buffer.concat([
                await fs.readFile(path.join(releaseA, name)),
                Buffer.from(changed[name]),
            ]);
            await fs.writeFile(path.join(into, name), bytes);
            files[name] = sha(bytes);
        } else {
            await linkOrCopy(path.join(releaseA, name), path.join(into, name));
            files[name] = manifest.files[name];
        }
    }
    const start = (sum) => hashedName('browser-start.js', sum);
    const page = (await fs.readFile(path.join(releaseA, 'index.html'), 'utf8')).replaceAll(
        start(manifest.files['browser-start.js']),
        start(files['browser-start.js']),
    );
    check(page.includes(start(files['browser-start.js'])), "B's page names its start script");
    await fs.rm(path.join(into, 'index.html'));
    await fs.writeFile(path.join(into, 'index.html'), page);
    files['index.html'] = sha(Buffer.from(page));
    for (const name of await fs.readdir(into))
        check(!servedOutput(name), 'Release B starts from unserved files');
    await fs.writeFile(
        path.join(into, 'manifest.json'),
        JSON.stringify({ ...manifest, commit: 'release B', files }, null, 2) + '\n',
    );
    await writeServedForm(into, process.cwd(), { files });
}

const scratch = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-release-update-'));
process.on('exit', () => fsSync.rmSync(scratch, { recursive: true, force: true }));
const releaseB = path.join(scratch, 'b');
await nextRelease(releaseB);

// What the page is doing, for a failure's report.
const PROBE = `(async () => {
    const registration = await navigator.serviceWorker.getRegistration('/');
    const state = (worker) => worker && worker.state;
    return {
        url: location.pathname,
        release: globalThis.litrynRelease ?? 'A',
        notice: document.querySelector(${jsHook('status.notice')})?.textContent ?? null,
        pages: document.querySelector(${jsHook('preview.state')})?.textContent ?? null,
        controller: !!navigator.serviceWorker.controller,
        active: state(registration?.active),
        waiting: state(registration?.waiting),
        installing: state(registration?.installing),
        editable: performance.getEntriesByName('litryn-editable').length > 0,
    };
})()`;
// Not a wait for the current page: a release's first page after a reload.
// B's editor, its pages shown.
const B_SHOWN = `(() => {
    const frame = document.querySelector(${jsHook('preview.frame')});
    const preview = frame?.contentWindow?.litrynPreview;
    return globalThis.litrynRelease === 'B' && !!preview?.isActive() &&
        document.querySelector(${jsHook('preview.pane')})?.getAttribute('aria-busy') === 'false';
})()`;
// Not a wait for the current page: a release's first page after a reload.
const PAGES_SHOWN = `(() => {
    const preview = document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;
    return !!preview?.isActive();
})()`;

// A host: its first release served, and a function deploying the next.
const hosts = {
    'keeps only the newest release': async () => {
        const app = await launchBrowserEditor(releaseA);
        return { app, next: () => app.deploy(releaseB), tabs: false, cutShort: true };
    },
    'keeps earlier releases (release_files.mjs)': async () => {
        const site = path.join(scratch, 'site');
        await deploy(releaseA, site);
        const app = await launchBrowserEditor(site);
        return {
            app,
            next: async () => {
                await deploy(releaseB, site);
                await app.deploy(site);
            },
            tabs: true,
            cutShort: false,
        };
    },
};

for (const [host, make] of Object.entries(hosts)) {
    const { app, next, tabs, cutShort } = await make();
    try {
        await withEditorBrowser(browser, async (b) => {
            await b.viewport(1440, 1000);
            const probe = async () => {
                try {
                    return await b.evaluate(PROBE);
                } catch (error) {
                    return { evaluation: String(error.message).slice(0, 200) };
                }
            };
            // Waits up to `seconds` (a reload and a release's install take longer than the
            // driver's own wait) for `expression`, read again while the page navigates.
            const until = async (expression, seconds, what) => {
                for (const end = Date.now() + seconds * 1000; Date.now() < end; ) {
                    try {
                        if (await b.evaluate(expression)) return;
                    } catch {
                        // the page is navigating
                    }
                    await new Promise((resolve) => setTimeout(resolve, 100));
                }
                console.error(JSON.stringify({ host, what, page: await probe() }));
                console.error(
                    'requested since the reload: ' + app.requested.slice(reloadAt).join(' '),
                );
                throw Error(`Timed out: ${what}`);
            };
            // A reload that bypasses the service worker (Shift+Reload): the page starts
            // uncontrolled, and is controlled before its pages show. Chrome's DevTools protocol
            // bypasses it for the page's requests; Firefox's WebDriver has no such reload.
            const bypassingReload = async () => {
                await b.call('Network.enable');
                await b.call('Network.setBypassServiceWorker', { bypass: true });
                await b.evaluate(
                    '(window.litrynLoaded = true, setTimeout(() => location.reload(), 0), true)',
                );
                // The page that stays (after its redirect to a path of its own) fetched past the
                // worker, as Shift+Reload fetches it; nothing after it is.
                await until(
                    "!window.litrynLoaded && document.documentElement.dataset.starting !== 'held'",
                    30,
                    'the page reloads past the service worker',
                );
                await b.call('Network.setBypassServiceWorker', { bypass: false });
            };
            let reloadAt = 0;
            await b.navigate(app.url);
            await until(PAGES_SHOWN, 60, "A's pages");
            // The service worker holds the release, as after any visit long enough; on the host
            // keeping only the newest release, a deploy cut its fill short: the last file it
            // fetches, the manifest's copy, is gone.
            if (cutShort) app.gone(/^manifest\.[0-9a-f]{16}\.json$/);
            check(
                await b.evaluate(`new Promise((resolve) => {
                    navigator.serviceWorker.addEventListener('message', (event) => {
                        if (event.data?.kind === 'litryn-filled') resolve(true);
                    });
                    navigator.serviceWorker.controller.postMessage({ kind: 'litryn-fill' });
                })`),
                'Release A is held',
            );
            app.gone(null);
            await next();
            if (tabs) {
                // Not a wait for the current page: a release's first page after a reload.
                // Another page of A open: reloaded, it keeps A, which this page holds too.
                const otherPages = (test) => `(() => {
                    const w = window.litrynOther;
                    const preview = w.document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;
                    return !!preview?.isActive() && ${test};
                })()`;
                // Opened as a person's click opens it: Chrome blocks a window opened without one.
                // The page then has had a person's action, so its reload asks to leave its unsaved
                // document, which the person accepts.
                if (!b.firefox)
                    b.on('Page.javascriptDialogOpening', (dialog) => {
                        if (dialog.type === 'beforeunload')
                            b.call('Page.handleJavaScriptDialog', { accept: true }).catch(() => {});
                    });
                const open = '!!(window.litrynOther = window.open(location.href))';
                check(
                    b.firefox
                        ? await b.evaluate(open)
                        : (
                              await b.call('Runtime.evaluate', {
                                  expression: open,
                                  userGesture: true,
                                  returnByValue: true,
                              })
                          ).result.value,
                    'A second page opens',
                );
                await until(otherPages('true'), 60, "the second page shows A's pages");
                await b.evaluate(
                    `(window.litrynOther.litrynLoaded = true, setTimeout(() => window.litrynOther.location.reload(), 0), true)`,
                );
                await until(
                    otherPages('!w.litrynLoaded && w.litrynRelease === undefined'),
                    60,
                    'with two pages open, the reloaded one keeps A',
                );
                await b.evaluate('(window.litrynOther.close(), true)');
                await until('window.litrynOther.closed', 10, 'the second page closes');
            }
            reloadAt = app.requested.length;
            await b.evaluate('(setTimeout(() => location.reload(), 0), true)');
            await until(B_SHOWN, 90, `one reload shows B's pages (host ${host})`);
            check(
                await b.evaluate(
                    `new Promise((resolve) => requestAnimationFrame(() => resolve(!document.querySelector(${jsHook('release.gone')}) && !document.documentElement.hasAttribute('data-starting'))))`,
                ),
                'Nothing to say after the update',
            );
            if (b.firefox) console.log("Firefox's WebDriver has no reload bypassing the worker");
            else {
                reloadAt = app.requested.length;
                await bypassingReload();
                await until(B_SHOWN, 60, 'a reload bypassing the service worker shows the pages');
            }
            // B held whole, the host down: the page starts from B's held release.
            check(
                await b.evaluate(`new Promise((resolve) => {
                    navigator.serviceWorker.addEventListener('message', (event) => {
                        if (event.data?.kind === 'litryn-filled') resolve(true);
                    });
                    navigator.serviceWorker.controller.postMessage({ kind: 'litryn-fill' });
                })`),
                'Release B is held',
            );
            await app.close();
            reloadAt = app.requested.length;
            await b.evaluate('(setTimeout(() => location.reload(), 0), true)');
            await until(B_SHOWN, 60, 'offline start from the held release');
        });
    } finally {
        await app.close().catch(() => {});
    }
    console.log(
        `${host}: one reload shows the new release, as does one bypassing the worker; it starts offline`,
    );
}
console.log('release update journey: passed');
