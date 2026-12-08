// Visible document typography controls, actual native effect and exact Undo.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    awaitPublication,
    clickExample,
    compositionAt,
    compositionReady,
    openComposition,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, jsHook } from './editor_hooks.mjs';
const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const shots = process.env.LITRYN_AUTHORING_SCREENSHOTS;
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1280, 800);
        await b.navigate(app.url);
        await awaitPublication(b, app);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${JSON.stringify(selector)})&&!document.querySelector(${JSON.stringify(selector)}).disabled`,
                ),
            );
            await b.clickElement(selector);
        };
        await b.evaluate('window.confirm=()=>true');
        await click(hook('file.examples'));
        await clickExample(b, 'Typography preferences');
        const original = await fs.readFile('examples/editor-scoring.litryn', 'utf8');
        await b.wait(
            () => app.snapshot().projection === original && app.snapshot().preview === 'current',
        );
        await awaitPublication(b, app);
        const before = structuredClone(app.snapshot().usage);
        assert.equal(before.automaticBreaks, 2);
        await openComposition(b);
        await compositionAt(b, `${app.snapshot().document}:${app.snapshot().revision}`);
        const penalty = fieldControl('typography.auto-hyphen-penalty');
        await compositionReady(b, penalty);
        await click(penalty);
        await b.key('a', ['Control']);
        await b.type('100000');
        await b.key('Enter');
        const changed = original.replace('auto-hyphen-penalty: 0', 'auto-hyphen-penalty: 100000');
        await b.wait(
            () => app.snapshot().projection === changed && app.snapshot().preview === 'current',
        );
        await awaitPublication(b, app);
        assert.equal(app.snapshot().usage.automaticBreaks, 0);
        assert.equal(app.snapshot().usage.overfull, 0);
        assert.equal(app.snapshot().steps, 1);
        for (const [width, height] of [
            [1280, 800],
            [1440, 1000],
            [900, 700],
        ]) {
            await b.viewport(width, height);
            await click(penalty);
            assert(await b.evaluate('document.scrollingElement.scrollWidth<=innerWidth'));
            if (shots)
                await b.screenshot(path.join(shots, `${browser}-${width}x${height}-scoring.png`));
        }
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().projection === original && app.snapshot().preview === 'current',
        );
        await awaitPublication(b, app);
        assert.equal(app.snapshot().usage.automaticBreaks, 2);
        assert.deepEqual(b.errors, []);
        console.log(
            JSON.stringify({
                browser: b.version,
                before: original,
                after: changed,
                automaticBefore: 2,
                automaticAfter: 0,
                exactUndo: true,
                oneTransaction: true,
                viewports: [
                    [1280, 800],
                    [1440, 1000],
                    [900, 700],
                ],
            }),
        );
    });
} finally {
    await app.close();
}
