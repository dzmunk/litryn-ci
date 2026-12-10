import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, chooseSplit } from './editor_browser_driver.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const dir = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-editor-file-'));
const original = Buffer.from('\ufeff\\paginate(text){Hello world.\r\n\r\nSecond paragraph.\r}\r');
const name = 'roundtrip.litryn',
    input = path.join(dir, name);
await fs.writeFile(input, original);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('tests/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        // Chrome's download-only feature profile is an adapter negative for picker
        // availability. Firefox runs its actual no-picker path without modification.
        if (!b.firefox)
            await b.call('Page.addScriptToEvaluateOnNewDocument', {
                source: 'Object.defineProperty(window,"showSaveFilePicker",{value:undefined});',
            });
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await chooseSplit(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.disabled&&!e.hidden&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };

        const namedBefore = app.snapshot();
        await click('#document-name');
        await b.key('a', ['Control']);
        await b.type('My draft');
        await b.key('Enter');
        await b.wait(() => app.snapshot().name === 'My draft.litryn');
        check(
            app.snapshot().revision === namedBefore.revision &&
                app.snapshot().steps === namedBefore.steps &&
                app.snapshot().highWater === namedBefore.highWater,
            'Naming does not edit source or history',
        );
        await click('#document-name');
        await b.key('a', ['Control']);
        await b.type('Cancelled');
        await b.key('Escape');
        check(app.snapshot().name === 'My draft.litryn', 'Escape cancels a filename draft');
        // Export the starter before Open: no discard prompt or false Saved state.
        await click('[data-command=save]');
        await b.wait(() => app.snapshot().exported);
        check(!app.snapshot().saved, 'download is not durable save');
        await b.wait(async () => {
            try {
                return (await fs.readFile(path.join(b.downloadDir, 'My draft.litryn'))).equals(
                    Buffer.from(namedBefore.source, 'base64'),
                );
            } catch {
                return false;
            }
        });
        await b.files('#open-file', [input]);
        await b.wait(() => app.snapshot().name === name);
        check(
            Buffer.from(app.snapshot().source, 'base64').equals(original),
            'Open retains exact BOM/mixed endings',
        );
        check(
            !app.snapshot().trusted && !app.snapshot().saved && !app.snapshot().exported,
            'Open resets consent/checkpoints',
        );
        try {
            if (!app.snapshot().authorized) await click('[data-command=trust]');
        } catch (e) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    errors: b.errors,
                    ui: await b.evaluate(
                        '({notice:document.querySelector("#notice").textContent,trust:document.querySelector("[data-command=trust]").outerHTML,header:document.querySelector("#stale-banner").outerHTML})',
                    ),
                }),
            );
            throw e;
        }
        try {
            await b.wait(() => app.snapshot().preview === 'current');
        } catch (e) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    notice: await b.evaluate('document.querySelector("#notice").textContent'),
                }),
            );
            throw e;
        }
        await click('[data-command=save]');
        await b.wait(() => app.snapshot().exported);
        await b.wait(async () => {
            try {
                return (await fs.readFile(path.join(b.downloadDir, name))).equals(original);
            } catch {
                return false;
            }
        });
        const downloaded = await fs.readFile(path.join(b.downloadDir, name));
        check(downloaded.equals(original), 'actual downloaded bytes exact');
        await click('.cm-content');
        await b.key('Home', ['Control']);
        await b.key('End');
        await b.type('X');
        await b.wait(
            () =>
                app.snapshot().projection.includes('Hello world.X') &&
                app.snapshot().preview === 'current',
        );
        check(!app.snapshot().exported, 'new edit is unexported');
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().exported && app.snapshot().preview === 'current');
        check(
            Buffer.from(app.snapshot().source, 'base64').equals(original),
            'Undo restores native export checkpoint bytes',
        );
        await b.files('#open-file', [path.join(b.downloadDir, name)]);
        await b.wait(() => app.snapshot().document === '3');
        check(
            Buffer.from(app.snapshot().source, 'base64').equals(original) &&
                !app.snapshot().trusted,
            'reopen exact bytes without inherited trust',
        );
        await click('[data-command=save]');
        await b.wait(() => app.snapshot().exported);
        await click('#document-name');
        await b.key('a', ['Control']);
        await b.type('Reloaded.litryn');
        await b.key('Enter');
        await b.wait(() => app.snapshot().name === 'Reloaded.litryn');
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        check(
            app.snapshot().document === '3' && app.snapshot().name === 'Reloaded.litryn',
            'reload reconnects same native session and filename',
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                exactDownload: true,
                reopen: true,
                bom: true,
                mixedEndings: true,
                checkpointUndo: true,
                revision: app.snapshot().revision,
            }),
        );
    });
} finally {
    await app.close();
    await fs.rm(dir, { recursive: true, force: true });
}
