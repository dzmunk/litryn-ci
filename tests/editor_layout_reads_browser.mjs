// Nothing the editor does after it writes the pages reads their layout before the frame lays them
// out (EDITOR_APP "Adoption and presentation"): a prose document opens with the completion of its
// pages held, so the pages past those in view stay pending where the page asks only for those; a
// press puts the caret on the first page. Then, watched by tests/layout_reads.mjs in the editor's
// document and the page's, the pages made exact as the completion is let go (where some were
// pending), and a letter typed on the page with the installations it brings, each read no layout
// their own writes left out of date, up to two frames after the last installation. Then, in a
// document of page objects with Select objects (EDITOR_APP "A drag reads no layout"), a drag of
// one: its press reads only layout that is up to date, its moves read none at all, find nothing
// under the pointer and move no keyboard, and its release and the installation of the change it
// makes read none their own writes left out of date, but for the keyboard given at once to the
// handle drawn anew with its page. argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { NEAR, awaitEditorLoaded, withEditorBrowser } from './editor_browser_driver.mjs';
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
        // The reads kept while `act` ran and until `until` held: none forced but the one `allowed`
        // may name; with `none`, none at all.
        const unforced = async (what, act, until, { none = false, allowed = () => false } = {}) => {
            stage = what;
            await armLayoutReads(b, frame);
            await act();
            await until();
            const kept = (await layoutReads(b)).filter((r) => none || r.forced);
            const reads = kept.filter((r) => !allowed(r));
            assert.equal(
                reads.length,
                0,
                `${what} read layout${none ? '' : ' out of date'}:\n${reads.map(readText).join('\n')}`,
            );
            assert(kept.length - reads.length <= 1, `${what}: one allowed read at most`);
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
        const held = await b.evaluate(
            `!!${frame}.contentWindow.litrynPreview.pendingNear(${NEAR})`,
        );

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

        stage = 'the watch';
        // Its own reads of the editor's root, which it changes first, are forced.
        const forcedByWatch = async () =>
            (await layoutReads(b)).filter((r) => r.forced && r.stack.includes('watchedRead'))
                .length;
        const reads = 'const root=document.documentElement,watchedRead=()=>root.clientWidth';
        await b.evaluate(
            `(()=>{${reads},read=()=>{if(!root.dataset.watched)return requestAnimationFrame(read);watchedRead();root.dataset.watched='read'},ahead=()=>{if(!window.litrynLayoutReads?.armed)return requestAnimationFrame(ahead);requestAnimationFrame(read);setTimeout(()=>{root.dataset.watched='changed'})};requestAnimationFrame(ahead)})()`,
        );
        await armLayoutReads(b, frame);
        await b.wait(() => b.evaluate("document.documentElement.dataset.watched==='read'"));
        assert.equal(
            await forcedByWatch(),
            0,
            'a frame asked for before the watch reads its layout',
        );
        await armLayoutReads(b, frame);
        await b.evaluate(`(()=>{${reads};delete root.dataset.watched;return watchedRead()})()`);
        assert.equal(await forcedByWatch(), 1, 'a read after a change, in no frame, is forced');

        if (held)
            await unforced(
                'the pages made exact',
                () => b.evaluate('delete window.litrynCompletionHeld'),
                () => shown(`!p.pendingNear(${NEAR})`),
            );
        else await b.evaluate('delete window.litrynCompletionHeld');

        const { revision } = await state();
        await unforced(
            'a letter typed and its installation',
            () => b.type('x'),
            () => shown(`s.revision!==${JSON.stringify(revision)}&&!p.pendingNear(${NEAR})`),
        );
        assert.notEqual((await state()).revision, revision, 'the letter made an edit');

        stage = 'a document of page objects, with Select objects';
        const objects =
            '\\let(rust: (r: 180, g: 80, b: 40))\n' +
            [1, 2, 3, 4]
                .map(
                    (n) =>
                        `\\page(p${n}, width: 5in, height: 4in){\n  \\rectangle(x: 1in, y: 1in, width: 1.5in, height: 1in, fill: rust)\n}\n`,
                )
                .join('');
        const second = path.join(b.downloadDir, 'layout-reads-objects.litryn');
        await fs.writeFile(second, objects);
        await b.files(hook('file.open-input'), [second]);
        await b.wait(async () => (await projection()) === objects);
        if (!(await state()).authorized) await b.clickElement(hook('scripts.trust'));
        await b.wait(async () => (await state()).authorized);
        await b.clickElement(hook('tool.select'));
        await shown('true');
        // The first page's rectangle, chosen by a click at its middle.
        const middle = await b.evaluate(
            `(()=>{const f=${frame},o=f.getBoundingClientRect(),m=f.contentDocument.querySelector('svg.page').getScreenCTM();return {x:o.x+m.e+m.a*1.75,y:o.y+m.f+m.d*1.5,inch:m.a};})()`,
        );
        await b.click(middle.x, middle.y);
        const chosen = `${frame}.contentDocument.querySelectorAll('[data-publishing-object][aria-pressed="true"]').length===1`;
        await shown(chosen);
        const drawn = () =>
            b.evaluate('new Promise((r)=>requestAnimationFrame(()=>requestAnimationFrame(r)))');
        const { revision: before } = await state();
        await unforced('a press on the chosen rectangle', () => b.hold(middle), drawn);
        // 1.5in to the right in 30 steps, the pointer held.
        await unforced(
            "the drag's moves",
            async () => {
                for (let i = 1; i <= 30; ++i)
                    await b.holdMove({ x: middle.x + (1.5 * middle.inch * i) / 30, y: middle.y });
            },
            drawn,
            { none: true },
        );
        // The page the move changes is drawn anew, its section and all, and with it the handle
        // that has the keyboard, which takes it at once, the page not laid out yet, so that no key
        // meanwhile goes elsewhere: that focus alone is allowed.
        await unforced(
            'the release and the installation of the move',
            () => b.release({ x: middle.x + 1.5 * middle.inch, y: middle.y }),
            () => shown(`s.revision!==${JSON.stringify(before)}&&${chosen}`),
            { allowed: (r) => r.document === 'frame' && r.name === 'focus' },
        );
        assert.equal(
            await b.evaluate(
                `${frame}.contentDocument.activeElement?.closest('[data-publishing-object]')?.getAttribute('aria-pressed')`,
            ),
            'true',
            'the moved rectangle keeps the keyboard',
        );
        assert.notEqual(await projection(), objects, 'the drag moved the rectangle');
        console.log(JSON.stringify({ browser: b.version, route, completion: held, forced: 0 }));
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
