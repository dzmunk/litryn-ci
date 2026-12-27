// A loaded document's caret is in it, as Word's is (EDITOR_APP "The caret"): a document opened
// with no click takes a typed key at the start of its first text; reopened in the same tab it
// goes back to where its caret last rested (Ctrl+End, far down its pages, in view), as it does
// after a reload, whose new frame's first publication is painted and answers for its paint as
// any installed one does, and what is typed before that place is found waits for the caret there,
// but for a press on the page, which places its own; a press elsewhere while a document loads
// keeps the keyboard there, the page showing its caret without it; a document with no editable
// text has no caret; and a starter from New takes a typed key with no click, on both routes, in a
// `\paginate` document. With nothing to undo or redo, Ctrl+Z and Ctrl+Y do nothing and say nothing.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { holdReads, pageDrawn, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';
import { storySource } from './story_fixture.mjs';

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
const page = (paragraphs) =>
    String.raw`\document(width: 6in, height: 4in, margin: 0.5in, font-size: 14pt, hyphenate: false)
\paginate(story){${paragraphs.join('\n\n')}}
`;
const lines = (n, last) => [
    'Alpha opens the story.',
    ...Array.from({ length: n }, (_, i) => `Paragraph ${i + 1} holds a line.`),
    last,
];
const first = page(lines(40, 'Omega ends it.'));
const second = page(['Second document opens here.']);
const large = page(lines(3000, 'The large one ends.'));
const empty = '\\document(font-size: 11pt)\n';
// The browser route's starter: Write's blank document.
const blank = await fs.readFile('examples/starters/blank.litryn', 'utf8');
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const bytes = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=${frame}?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        // Where the keyboard is, whether the page shows a caret, and whether it stands in view;
        // `drawn`: read in the page's own next frame, by when a caret placed before is revealed.
        const caret = (drawn = false) =>
            b.evaluate(
                `(async()=>{${drawn ? `await ${pageDrawn};` : ''}const f=${frame},w=f?.contentWindow,d=f?.contentDocument,p=w?.litrynPreview,c=d?.querySelector('[data-native-edit=caret]')?.getBoundingClientRect(),h=d?.documentElement.clientHeight;return{onPage:document.activeElement===f&&d.hasFocus()&&d.activeElement?.getAttribute('aria-label')==='Committed native text input',active:document.activeElement?.dataset?.test??document.activeElement?.tagName,shown:!!p?.selectionState().nativeSelection,inView:!!c&&c.height>0&&c.top>=-0.5&&c.bottom<=h+0.5,focus:[document.hasFocus(),d?.hasFocus(),d?.activeElement?.tagName,d?.activeElement?.getAttribute('aria-label')],log:window.focusLog}})()`,
            );
        const open = async (name, text) => {
            const file = path.join(b.downloadDir, name);
            await fs.writeFile(file, text);
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await bytes()) === text);
            await ready();
        };
        const pageTop = () =>
            b.evaluate(
                `${frame}.contentDocument.querySelector('svg.page').getBoundingClientRect().top`,
            );
        // A key typed with no click lands where `expected` says, then Undo takes it back.
        const typed = async (what, key, before, expected) => {
            let c = null;
            try {
                await b.wait(async () => (c = await caret()).onPage && c.shown);
            } catch {
                assert.fail(`${stage}: ${what}: the keyboard is on the page: ${JSON.stringify(c)}`);
            }
            // The view shows the caret before the frame after its placing draws, not in the task
            // that placed it (EDITOR_APP "Adoption and presentation").
            c = await caret(true);
            assert(c.inView, `${stage}: ${what}: the caret stands in view`);
            // The blank starter already shows the first line. Replacing the initial preview
            // with the first edit must keep the paper still, even if the caret stays visible.
            const top = before === blank ? await pageTop() : null;
            await b.type(key);
            await b.wait(async () => (await bytes()) !== before);
            assert.equal(await bytes(), expected, `${stage}: ${what}: the key lands there`);
            await ready();
            if (top !== null)
                assert.equal(await pageTop(), top, 'The first key keeps the page still');
            await b.key('z', [process.platform === 'darwin' ? 'Meta' : 'Control']);
            await b.wait(async () => (await bytes()) === before);
            await ready();
        };
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
        // The caret at the first document's end, once the worker has answered that it stands there:
        // the place this tab keeps.
        const end = first.indexOf('ends it.') + 'ends it.'.length;
        const toEnd = async () => {
            await b.evaluate(
                `(()=>{const send=window.fetch,asks='litrynPlace' in window;window.litrynPlace=null;if(asks)return;window.fetch=async(...args)=>{const reply=await send(...args);if(args[0]==='reveal'&&JSON.parse(args[1].body).visual)void reply.clone().json().then((at)=>(window.litrynPlace=at.postSelection?.from));return reply;};})()`,
            );
            await b.key('End', [ctrl]);
            await b.wait(async () => (await b.evaluate('window.litrynPlace')) === end);
        };
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await ready();
        await b.evaluate('window.confirm=()=>true');

        stage = 'a document opened takes a key with no click';
        await open('first.litryn', first);
        // With nothing to undo or redo, Ctrl+Z and Ctrl+Y do nothing and say nothing, as Word's.
        for (const k of ['z', 'y']) {
            await b.key(k, [ctrl]);
            await new Promise((resolve) => setTimeout(resolve, 400));
            assert.equal(await bytes(), first, `${stage}: Ctrl+${k.toUpperCase()} changes nothing`);
            const notice = await b.evaluate(
                `(()=>{const n=document.querySelector(${jsHook('status.notice')});return n&&!n.hidden?n.textContent:''})()`,
            );
            assert.equal(notice, '', `${stage}: Ctrl+${k.toUpperCase()} says nothing`);
        }
        await typed('at its first text', 'Q', first, first.replace('Alpha', 'QAlpha'));

        stage = 'reopened, a document goes back to where its caret rested';
        // Another document's Open keeps the place.
        await toEnd();
        await open('second.litryn', second);
        await typed('at the other one’s start', 'S', second, second.replace('Second', 'SSecond'));
        await open('first.litryn', first);
        const atEnd = first.replace('ends it.}', 'ends it.Z}');
        await typed('at its story’s end, pages down', 'Z', first, atEnd);
        console.log(`PASS ${stage}`);

        // The document opened again, the finding of its place held as a page still pending holds it.
        const reopenedHeld = async () => {
            await open('second.litryn', second);
            const at = `JSON.parse(args[1].body).from===${end}`;
            const finding = await holdReads(b, 'reveal', at);
            await open('first.litryn', first);
            await b.wait(async () => (await finding.held()) === 1);
            assert.equal((await caret()).shown, false, `${stage}: no caret stands yet`);
            return finding;
        };
        const lands = async (expected, what) => {
            await b.wait(async () => (await bytes()) === expected).catch(() => {});
            assert.equal(await bytes(), expected, `${stage}: ${what}`);
            await ready();
        };
        stage = 'what is typed before the place is found waits for the caret there';
        let finding = await reopenedHeld();
        await b.type('Z');
        await b.key('Enter');
        await b.type('Y');
        assert.equal(await bytes(), first, `${stage}: nothing lands before it`);
        await finding.release();
        await lands(first.replace('ends it.}', 'ends it.Z\n\nY}'), 'all of it lands there');
        const split = first.replace('ends it.}', 'ends it.Z\n\n\\blankline}');
        for (const kept of [split, atEnd, first]) {
            await b.key('z', [ctrl]);
            await lands(kept, 'Undo takes it back');
        }
        console.log(`PASS ${stage}`);

        stage = 'a press on the page before the place is found places its own caret';
        finding = await reopenedHeld();
        const alpha = await b.evaluate(
            `(()=>{const f=${frame},r=f.getBoundingClientRect(),p=f.contentDocument.querySelector('svg.page').getBoundingClientRect();return{x:r.x+p.x+p.width/12+1,y:r.y+p.y+p.height/8+8}})()`,
        );
        await b.click(alpha.x, alpha.y);
        await b.type('Q');
        await finding.release();
        await lands(first.replace('Alpha', 'QAlpha'), 'what is typed goes to the press');
        await b.key('z', [ctrl]);
        await lands(first, 'Undo takes it back');
        // The caret goes to the end again, for the reload.
        await toEnd();
        console.log(`PASS ${stage}`);

        stage = 'a reload';
        // What the page's paint answers (page 0's thumbnail lines and its frames' runs and
        // paints, and whether its glyphs are drawn and listed): a new frame's first publication
        // answers as an installed one does. Which later pages are exact differs, as the caret's
        // place asks.
        const paintAnswers = () =>
            b.evaluate(
                `(()=>{const w=${frame}.contentWindow,i=w.litrynPreviewInstallation,p=w.litrynPreview.publication;const g=i.glyphs(p);return {glyphs:g===null?null:g.length>0,lines:w.litrynPageLines(p,0),runs:i.frameRuns(p,0),paints:i.framePaints(p,0),drawn:w.document.querySelectorAll('canvas').length>0}})()`,
            );
        const installed = await paintAnswers();
        assert(installed.glyphs && installed.drawn, `${stage}: the installed page is drawn`);
        await b.navigate(app.url, { acceptBeforeUnload: true });
        // Chrome's reload prompt took the window's focus; the window has it again, as a
        // person's.
        if (!b.firefox) await b.activate();
        await b.evaluate(
            `(()=>{window.focusLog=[];addEventListener('focusin',e=>focusLog.push([Math.round(performance.now()),e.target.dataset?.test??e.target.tagName]),true)})()`,
        );
        await ready();
        await b.evaluate('window.confirm=()=>true');
        // Firefox delivers a press to the left panel's tabs as the editor reloads (a trusted
        // pointerdown where the pointer stands, with no input sent), and the page rightly leaves
        // the keyboard with it: the keyboard is given back to the caret where it stands, so the
        // key still shows where the caret is.
        if (b.firefox) {
            await b.wait(async () => (await caret()).shown);
            const c = await caret();
            if (!c.onPage && c.active === 'left.layers')
                await b.evaluate(
                    `(()=>{const f=${frame},p=f.contentWindow.litrynPreview;f.focus();return p.focusInput(p.publication)})()`,
                );
        }
        const loaded = await paintAnswers();
        // The browser route's starter, a new document, has no text yet: it answers, with none.
        if (route === 'wasm')
            assert(
                loaded.glyphs !== null && loaded.lines !== null && loaded.runs !== null,
                `${stage}: the new frame's page answers for its paint: ${JSON.stringify(loaded)}`,
            );
        else assert.deepEqual(loaded, installed, `${stage}: the new frame's page is drawn alike`);
        if (route === 'wasm') {
            // The browser route starts again from its starter, a new document: its text's start.
            const starter = await bytes();
            assert.equal(starter, blank, `${stage}: the starter opens`);
            await typed('in the starter', 'W', starter, storySource('', 'W'));
        } else {
            assert.equal(await bytes(), first, `${stage}: the host keeps the document`);
            await typed('where it rested', 'Y', first, first.replace('ends it.}', 'ends it.Y}'));
        }
        console.log(`PASS ${stage}`);

        stage = 'a press elsewhere while a document loads keeps the keyboard there';
        const name = await b.evaluate(
            `(()=>{const r=document.querySelector(${jsHook('file.name')}).getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2}})()`,
        );
        const file = path.join(b.downloadDir, 'large.litryn');
        await fs.writeFile(file, large);
        // The press must come while the large document loads: once the page it replaces has
        // retired, before the large one's first page is shown. A press that came before or
        // after is tried again.
        let during = false;
        for (let attempt = 0; attempt < 8 && !during; attempt++) {
            await open('second.litryn', second);
            // Not a wait for the current page: whether a page is active when the press lands is
            // recorded, the old page retired and the new one not yet shown.
            await b.evaluate(
                `(()=>{window.pressedDuring=null;document.addEventListener('pointerdown',()=>{window.pressedDuring=!${frame}?.contentWindow?.litrynPreview?.isActive()},{capture:true,once:true})})()`,
            );
            const shown = await b.evaluate(
                `${frame}.contentWindow.litrynPreview.identity.publication`,
            );
            await b.files(hook('file.open-input'), [file]);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const p=${frame}?.contentWindow?.litrynPreview;return !p?.isActive()||p.identity.publication!==${JSON.stringify(shown)}})()`,
                ),
            );
            await b.click(name.x, name.y);
            await b.wait(async () => (await bytes()) === large);
            await ready();
            during = await b.evaluate('window.pressedDuring');
        }
        assert(during, `${stage}: the press came while the document loaded`);
        const c = await caret();
        assert(!c.onPage && c.active === 'file.name', `${stage}: ${JSON.stringify(c)}`);
        assert(c.shown, `${stage}: the page shows its caret without the keyboard`);
        console.log(`PASS ${stage}`);

        stage = 'a document with no editable text has no caret';
        await open('empty.litryn', empty);
        assert.equal((await caret()).shown, false, stage);
        console.log(`PASS ${stage}`);

        stage = 'a starter from New takes a key with no click';
        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.new'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
        await b.clickElement(hookKey('new.starter', 'report'));
        await b.wait(async () => (await bytes()).includes('\\title{Reopening the Reading Room}'));
        await ready();
        const report = await bytes();
        await typed(
            'at its title',
            'Q',
            report,
            report.replace(
                '\\title{Reopening the Reading Room}',
                '\\title{QReopening the Reading Room}',
            ),
        );
        console.log(`PASS ${stage}`);
        console.log(
            `PASS a loaded document's caret: typing with no click, the place kept on reopening and reload, a press during the load, no text, a starter (${route}, ${browser})`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
