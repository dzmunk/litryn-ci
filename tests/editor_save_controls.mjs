// File API fault controls, not evidence of an actual OS picker/write.
import assert from 'node:assert/strict';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, openSourcePane } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { caretAtOffset } from './story_fixture.mjs';
const app = await launchEditor({
    worker: process.argv[2] || 'build-native-edit/litryn_editor_worker',
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
try {
    await withEditorBrowser('google-chrome', async (b) => {
        await b.call('Page.addScriptToEvaluateOnNewDocument', {
            source: `window.saveControl={mode:'cancel',bytes:null};window.showSaveFilePicker=async()=>{if(saveControl.mode==='cancel')throw new DOMException('Cancelled','AbortError');return {name:'Chosen file.litryn',createWritable:async()=>({write:async bytes=>{saveControl.bytes=Array.from(bytes);if(saveControl.mode==='write')throw Error('Fixture write failure');},close:async()=>{if(saveControl.mode==='close')throw Error('Fixture close failure');if(saveControl.mode==='hold')await new Promise(resolve=>saveControl.release=resolve);}})};};`,
        });
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await openSourcePane(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        for (const mode of ['cancel', 'write', 'close']) {
            const before = app.snapshot();
            await b.evaluate(`saveControl.mode=${JSON.stringify(mode)}`);
            await click(hook('file.save-source'));
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#notice").textContent.includes("The document was not saved")',
                ),
            );
            assert(!app.snapshot().saved);
            assert.equal(app.snapshot().revision, before.revision);
            assert.equal(app.snapshot().steps, before.steps);
            assert.equal(app.snapshot().name, before.name);
            // Cancelling the picker is the person's choice, not a fault the console reports; a
            // failed write is the fault this fixture injects.
            if (mode === 'cancel') assert.deepEqual(b.errors, []);
        }
        const original = Buffer.from(app.snapshot().source, 'base64');
        await b.evaluate("saveControl.mode='hold'");
        await click(hook('file.save-source'));
        await b.wait(() => b.evaluate('!!saveControl.release'));
        assert(Buffer.from(await b.evaluate('saveControl.bytes')).equals(original));
        await click('.cm-content');
        // Type into the blank starter's empty text, on the line between its paginate's braces.
        const body = original.indexOf('{\n\n}');
        assert(body > 0);
        await caretAtOffset(b, body + 2);
        await b.type('X');
        await b.wait(
            () =>
                app.snapshot().projection.includes('{\nX\n}') &&
                app.snapshot().preview === 'current',
        );
        await b.evaluate('saveControl.release()');
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#notice").textContent.includes("without your latest changes")',
            ),
        );
        assert(!app.snapshot().saved);
        assert.equal(app.snapshot().savedRevision, '1');
        assert.equal(app.snapshot().name, 'Chosen file.litryn');
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('menu-bar.undo')}).disabled`),
        );
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().saved);
        assert(Buffer.from(app.snapshot().source, 'base64').equals(original));
        console.log(
            'PASS file-adapter controls: cancel/write/close failure, exact pending snapshot, earlier-revision close, Undo checkpoint. OS picker not simulated as positive evidence.',
        );
    });
} finally {
    await app.close();
}
