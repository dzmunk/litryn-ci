// A page keeps its release when a deploy replaces it (docs/EDITOR_APP.md, "Serving the browser
// app"). First, a part of the app's code whose first fetch fails loads when fetched again, with
// nothing said. Then a page of release A is open; release B is deployed, and the host has pruned
// A's packs. Choosing a new language asks for A's pack, which the host no longer has (404): the
// text is set unhyphenated with its usual warning (4042), the page shows the catalogue's one
// message with Save and Reload, nothing reloads by itself, and the source keeps every edit.
//
//   node tests/editor_release_gone_browser.mjs <worker> <browser> wasm
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { hashedName, releaseList, releaseListName } from '../apps/editor/served_form.mjs';
import {
    check,
    clickExample,
    compositionReady,
    openComposition,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, jsHook } from './editor_hooks.mjs';
import { linkOrCopy } from './temporary_directory.mjs';

const [, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
check(route === 'wasm', 'Releases are served to the browser-engine route');
const releaseA = path.resolve(process.env.LITRYN_BROWSER_ASSETS);
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');
// The catalogue's message, as the app shows it.
const updated = (await fs.readFile('protocol/problems.txt', 'utf8'))
    .split('\n')
    .find((line) => line.startsWith('4068 '))
    .slice(5)
    .replace(/^./, (c) => c.toUpperCase());

// Release B, as a build of the next commit would make it: the same files under a manifest of its
// own, a service worker naming it and its own list of files.
async function nextRelease(into) {
    const manifestA = await fs.readFile(path.join(releaseA, 'manifest.json'));
    const shaA = sha(manifestA);
    const manifest = Buffer.from(
        JSON.stringify({ ...JSON.parse(manifestA), commit: 'the next release' }),
    );
    const shaB = sha(manifest);
    for (const name of await fs.readdir(releaseA))
        if (!/^(manifest\.json|browser-service\.js)/.test(name) && !releaseList(name))
            await linkOrCopy(path.join(releaseA, name), path.join(into, name));
    await fs.writeFile(path.join(into, 'manifest.json'), manifest);
    await fs.writeFile(path.join(into, hashedName('manifest.json', shaB)), manifest);
    const service = (await fs.readFile(path.join(releaseA, 'browser-service.js'), 'utf8'))
        .replaceAll(hashedName('manifest.json', shaA), hashedName('manifest.json', shaB))
        .replaceAll(shaA, shaB);
    await fs.writeFile(path.join(into, 'browser-service.js'), service);
    const list = JSON.parse(await fs.readFile(path.join(releaseA, releaseListName(shaA))));
    list.release = shaB;
    list.files = list.files.map((name) =>
        name === hashedName('manifest.json', shaA) ? hashedName('manifest.json', shaB) : name,
    );
    await fs.writeFile(path.join(into, releaseListName(shaB)), JSON.stringify(list));
    // A's list stays beside B's, as a deploy keeps it.
    await linkOrCopy(
        path.join(releaseA, releaseListName(shaA)),
        path.join(into, releaseListName(shaA)),
    );
}

const scratch = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-release-b-'));
// Chunks are revalidated, not immutable: the service worker's fetch of one it no longer holds
// reaches the host rather than the browser's own cache.
const app = await launchBrowserEditor(releaseA, { revalidated: /^chunk-/ });
try {
    await nextRelease(scratch);
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `performance.getEntriesByName('litryn-editable').length > 0`,
                );
            } catch {
                return false; // the page redirects once to its own path while loading
            }
        });
        const state = () => b.evaluate(`fetch('state').then((r) => r.json())`);
        const source = () => b.evaluate(`fetch('source').then((r) => r.text())`);
        const settled = async (test) => {
            let last;
            await b.wait(async () => {
                last = await state();
                return last.preview === 'current' && test(last);
            });
            return last;
        };
        await b.evaluate(`(() => { window.confirm = () => true; window.litrynLoaded = true; })()`);
        // A part of the app's code whose first fetch fails loads on its retry: the service worker
        // holds the release, less its code's chunks, and the host drops the next chunk asked for,
        // Document Info's. The rulers' comes by itself soon after the first pages, so they are
        // waited for.
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('canvas.ruler-top')})`));
        await b.evaluate(`new Promise((resolve) => {
            navigator.serviceWorker.addEventListener('message', (event) => {
                if (event.data?.kind === 'litryn-filled') resolve(true);
            });
            navigator.serviceWorker.controller.postMessage({ kind: 'litryn-fill' });
        })`);
        await b.evaluate(`(async () => {
            for (const name of await caches.keys()) {
                const cache = await caches.open(name);
                for (const request of await cache.keys())
                    if (new URL(request.url).pathname.startsWith('/chunk-'))
                        await cache.delete(request);
            }
            return true;
        })()`);
        const before = app.requested.length;
        app.dropOnce(/^chunk-/);
        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.document-info'));
        await b.wait(() =>
            b.evaluate(`!!document.querySelector(${jsHook('document-info.dialog')})?.open`),
        );
        const chunks = app.requested.slice(before).filter((name) => /^chunk-/.test(name));
        check(
            chunks.length >= 2 && chunks.indexOf(chunks[0], 1) > 0,
            `Document Info's code loads on its retry: ${chunks.join(' ')}`,
        );
        await b.clickElement(hook('document-info.close'));
        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.examples'));
        await clickExample(b, 'English automatic breaks');
        const english = await settled((s) => s.usage?.automaticBreaks === 3);
        const message = () =>
            b.evaluate(`document.querySelector(${jsHook('release.gone')})?.textContent ?? null`);
        check(
            (await message()) === null,
            'No message while the release is there, a retried fetch included',
        );

        // B is deployed, and the host no longer has A's packs.
        await app.deploy(scratch);
        app.gone(/\.hyph$/);
        await openComposition(b);
        const language = fieldControl('typography.language');
        await compositionReady(b, language);
        await b.clickElement(language);
        await b.key('a', ['Control']);
        await b.type('da');
        await b.key('Enter');
        const danish = await settled(
            (s) => s.revision !== english.revision && s.problems.some((p) => p.code === 4042),
        );
        check(danish.usage.automaticBreaks === 0, 'Danish is set unhyphenated, warned (4042)');
        await b.wait(async () => (await message()) !== null);
        const text = await message();
        check(
            text.startsWith(`${updated}.`) && text.includes('Save') && text.includes('Reload'),
            `The page says the editor was updated, offering Save and Reload: ${text}`,
        );
        check(/language: "da"/.test(await source()), 'The source keeps the edit');
        check(await b.evaluate('window.litrynLoaded === true'), 'Nothing reloaded the page');
    });
} finally {
    await app.close();
    await fs.rm(scratch, { recursive: true, force: true });
}
console.log('release gone journey: passed');
