// Nothing the editor does after it writes the pages reads their layout before the frame lays them
// out (EDITOR_APP "Adoption and presentation"): a prose document opens with the completion of its
// pages held, so the pages past those in view stay pending where the page asks only for those; a
// press puts the caret on the first page. Then, watched by tests/layout_reads.mjs in the editor's
// document and the page's, the pages made exact as the completion is let go (where some were
// pending), and a letter typed on the page with the installations it brings, each read no layout
// their own writes left out of date, up to two frames after the last installation. argv: worker,
// browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { awaitEditorLoaded, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { armLayoutReads, layoutReads, readText } from './layout_reads.mjs';
import { documentSource, variedParagraph } from './editor_prose_fixtures.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
              ),
          });
// About ten pages of prose.
const source = documentSource(
    Array.from({ length: 48 }, (_, i) => variedParagraph(i)).join('\n\n'),
);
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () => b.evaluate("(async()=> (await fetch('state')).json())()");
        const projection = async () => (await state()).projection;
        // The session's publication shown and nothing installing, `more` true of the state `s` and
        // the page `p`, and two frames drawn since, the same publication still shown.
        const shown = (more) =>
            b.wait(
                () =>
                    b.evaluate(
                        `(async()=>{try{const s=await(await fetch('state')).json(),p=${frame}?.contentWindow?.litrynPreview,now=()=>s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';if(!now()||!(${more}))return false;await new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r)));return now();}catch{return false}})()`,
                    ),
                1200,
            );
        // The reads kept while `act` ran and until `until` held: none forced.
        const unforced = async (what, act, until) => {
            stage = what;
            await armLayoutReads(b, frame);
            await act();
            await until();
            const reads = (await layoutReads(b)).filter((r) => r.forced);
            assert.equal(
                reads.length,
                0,
                `${what} read layout out of date:\n${reads.map(readText).join('\n')}`,
            );
        };

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await b.evaluate('window.confirm=()=>true');

        stage = 'open with the completion held';
        const file = path.join(b.downloadDir, 'layout-reads.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.litrynCompletionHeld=true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await projection()) === source);
        if (!(await state()).authorized) await b.clickElement(hook('scripts.trust'));
        await b.wait(async () => (await state()).authorized);
        await shown('true');
        // The pages past those in view are left pending where the page asks only for those
        // (Firefox on the browser engine has them all made at once).
        const held = await b.evaluate(`!!${frame}.contentWindow.litrynPreview.pendingPages()`);

        stage = 'a press on the first page';
        const at = await b.evaluate(
            `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),r=f.getBoundingClientRect(),q=s.getBoundingClientRect();return {x:r.left+q.left+q.width*0.3,y:r.top+q.top+q.height*0.15};})()`,
        );
        await b.click(at.x, at.y);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentWindow.litrynPreview.selectionState();return !!s.nativeSelection&&s.focusPage===0&&f.contentDocument.hasFocus();})()`,
            ),
        );

        if (held)
            await unforced(
                'the pages made exact',
                () => b.evaluate('delete window.litrynCompletionHeld'),
                () => shown('!p.pendingPages()'),
            );
        else await b.evaluate('delete window.litrynCompletionHeld');

        const { revision } = await state();
        await unforced(
            'a letter typed and its installation',
            () => b.type('x'),
            () => shown(`s.revision!==${JSON.stringify(revision)}&&!p.pendingPages()`),
        );
        assert.notEqual((await state()).revision, revision, 'the letter made an edit');
        console.log(JSON.stringify({ browser: b.version, route, completion: held, forced: 0 }));
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
