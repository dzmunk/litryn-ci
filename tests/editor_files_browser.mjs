import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    check,
    clearDownloads,
    openSourcePane,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { createHash } from 'node:crypto';
import { decodeProject, encodeProject } from '../apps/editor/host/project.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const dir = temporaryDirectory('litryn-editor-file-');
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
        path.join('dependencies/fonts/tinos', `Tinos-${face}.ttf`),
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
        await openSourcePane(b);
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
        await click(hook('file.name'));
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
        await click(hook('file.name'));
        await b.key('a', ['Control']);
        await b.type('Cancelled');
        await b.key('Escape');
        check(app.snapshot().name === 'My draft.litryn', 'Escape cancels a filename draft');
        // Export the starter before Open: no discard prompt or false Saved state.
        await click(hook('file.save-source'));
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
        const told = () =>
            b.evaluate(`document.querySelector(${jsHook('status.notice')}).textContent`);
        await b.wait(async () => (await told()).startsWith('Downloaded'));
        await b.files(hook('file.open-input'), [input]);
        await b.wait(() => app.snapshot().name === name);
        await b
            .wait(async () => !(await told()))
            .catch(async () => check(false, `The file before is still spoken of: ${await told()}`));
        check(
            Buffer.from(app.snapshot().source, 'base64').equals(original),
            'Open retains exact BOM/mixed endings',
        );
        check(
            !app.snapshot().trusted && !app.snapshot().saved && !app.snapshot().exported,
            'Open resets consent/checkpoints',
        );
        try {
            if (!app.snapshot().authorized) await click(hook('scripts.trust'));
            await b.wait(() => app.snapshot().authorized);
        } catch (e) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    errors: b.errors,
                    ui: await b.evaluate(
                        `({notice:document.querySelector(${jsHook('status.notice')}).textContent,trust:document.querySelector(${jsHook('scripts.trust')}).outerHTML,header:document.querySelector(${jsHook('preview.stale')}).outerHTML})`,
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
                    notice: await b.evaluate(
                        `document.querySelector(${jsHook('status.notice')}).textContent`,
                    ),
                }),
            );
            throw e;
        }
        await click(hook('file.save-source'));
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
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().exported && app.snapshot().preview === 'current');
        check(
            Buffer.from(app.snapshot().source, 'base64').equals(original),
            'Undo restores native export checkpoint bytes',
        );
        await b.files(hook('file.open-input'), [path.join(b.downloadDir, name)]);
        await b.wait(() => app.snapshot().document === '3');
        check(
            Buffer.from(app.snapshot().source, 'base64').equals(original) &&
                !app.snapshot().trusted,
            'reopen exact bytes without inherited trust',
        );
        // Open from a file is refused while a render is pending ("Finish pending input…"), as a
        // person sees, and asks to discard a document neither saved nor exported: wait for the
        // reopened document's preview and export it before the next Open.
        await b.wait(() => app.snapshot().preview === 'current');
        await click(hook('file.save-source'));
        await b.wait(() => app.snapshot().exported);
        // A document with no story, opened from a file after one with a story, installs: the
        // frame shows its page (its rectangle), not the previous document's text.
        const shapes = Buffer.from(
            '\\page(p, width: 3in, height: 2in){\\rectangle(x: 1in, y: 0.5in, width: 1in, height: 1in, fill: (r: 200, g: 40, b: 20))}\n',
        );
        const shapesFile = path.join(dir, 'shapes.litryn');
        await fs.writeFile(shapesFile, shapes);
        await b.files(hook('file.open-input'), [shapesFile]);
        try {
            await b.wait(() => app.snapshot().document === '4');
        } catch (e) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    notice: await b.evaluate(
                        `document.querySelector(${jsHook('status.notice')}).textContent`,
                    ),
                }),
            );
            throw e;
        }
        check(
            Buffer.from(app.snapshot().source, 'base64').equals(shapes),
            'a story-less file opens with its exact bytes',
        );
        const installed = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w?.document;return {length:String(w?.litrynPreview?.identity?.sourceLength??""),graphics:d?d.querySelectorAll('svg.page path[data-graphic]').length:0,glyphs:d?d.querySelectorAll('svg.page foreignObject[data-glyphs]').length:0,notice:document.querySelector(${jsHook('status.notice')}).textContent}})()`,
            );
        try {
            await b.wait(
                async () =>
                    app.snapshot().preview === 'current' &&
                    (await installed()).length === String(shapes.length),
            );
        } catch (e) {
            console.error(JSON.stringify({ snapshot: app.snapshot(), frame: await installed() }));
            throw e;
        }
        const frame = await installed();
        check(
            frame.graphics === 1 && frame.glyphs === 0,
            `the story-less page alone: ${JSON.stringify(frame)}`,
        );
        // Exported first: Open over a document neither saved nor exported asks to discard it.
        await click(hook('file.save-source'));
        await b.wait(() => app.snapshot().exported);
        await b.files(hook('file.open-input'), [path.join(b.downloadDir, name)]);
        await b.wait(() => app.snapshot().document === '5' && app.snapshot().preview === 'current');
        await click(hook('file.save-source'));
        await b.wait(() => app.snapshot().exported);
        await click(hook('file.name'));
        await b.key('a', ['Control']);
        await b.type('Reloaded.litryn');
        await b.key('Enter');
        await b.wait(() => app.snapshot().name === 'Reloaded.litryn');
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        check(
            app.snapshot().document === '5' && app.snapshot().name === 'Reloaded.litryn',
            'reload reconnects same native session and filename',
        );
        // A project holding a font file that is no usable font refuses its Open, naming the file
        // and why, as composition would at its \font; the current document is unchanged.
        await clearDownloads(b.downloadDir, '.litryn-project');
        await click(hook('file.save-project'));
        let saved = null;
        await b.wait(async () => {
            const name = (await fs.readdir(b.downloadDir)).find((n) =>
                n.endsWith('.litryn-project'),
            );
            try {
                saved =
                    name &&
                    (await decodeProject(await fs.readFile(path.join(b.downloadDir, name))));
            } catch {
                saved = null;
            }
            return !!saved;
        });
        const broken = Buffer.from('this is no font');
        const brokenSha = createHash('sha256').update(broken).digest('hex');
        const manifest = JSON.parse(saved.entries.get('project.json'));
        manifest.assets.push({
            path: `assets/${brokenSha}.ttf`,
            sha256: brokenSha,
            size: broken.length,
            source: 'fonts/broken.ttf',
        });
        manifest.assets.sort((x, y) => (x.path < y.path ? -1 : x.path > y.path ? 1 : 0));
        saved.entries.set(`assets/${brokenSha}.ttf`, broken);
        saved.entries.set('project.json', Buffer.from(JSON.stringify(manifest, null, 2) + '\n'));
        const brokenProject = path.join(dir, 'broken-font.litryn-project');
        await fs.writeFile(brokenProject, await encodeProject(saved));
        await b.wait(
            () =>
                app.snapshot().preview === 'current' &&
                (app.snapshot().saved || app.snapshot().exported),
        );
        const beforeFont = app.snapshot();
        await b.files(hook('file.open-input'), [brokenProject]);
        // A file that is no usable font opens, held with its problem: each face naming it would
        // be set in Tinos (LANGUAGE "Problems and their stand-ins"); this project names it in
        // none, so the page composes as before.
        await b.wait(
            () =>
                app.snapshot().document !== beforeFont.document &&
                app.snapshot().preview === 'current',
        );
        check(
            !/Open refused/.test(
                await b.evaluate(`document.querySelector(${jsHook('status.notice')}).textContent`),
            ),
            'a project with a file that is no usable font opens',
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
