// A paste puts the caret at the pasted text's end, a line or more away (EDITOR_APP "The caret"):
// from the paste's dispatch no frame draws the caret where the paste began, the caret is drawn at
// the paste's end once the page shows it, and the view stays where it was. In Firefox the window
// must hold the keyboard: run it windowed (LITRYN_FIREFOX_WINDOWED=1) on a display with a window
// manager.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    pause,
    awaitShownPage,
    awaitPublication,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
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
const paragraph = (n) =>
    `Paragraph ${n} runs on for a while, long enough to fill a few lines of the page, so that a ` +
    `copy of it pasted in the middle of another paragraph moves the caret down a line or more.`;
const document = storySource(
    '',
    Array.from({ length: 6 }, (_, i) => paragraph(i + 1)).join('\n\n'),
);
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const bytes = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () => awaitPublication(b);
        const clickPage = async (x, y) => {
            const at = await b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y}})()`,
            );
            await b.click(at.x, at.y);
        };
        // The caret drawn now (null when hidden), in the page's coordinates.
        const drawn = () =>
            b.evaluate(
                `(()=>{const c=${frame}.contentWindow.litrynCaret.state();return c&&{x:Math.round(c.x),y:Math.round(c.y)}})()`,
            );
        // Where the page places the caret: the top of its line, as the caret layer measures it.
        const placed = () =>
            b.evaluate(
                `(()=>{const w=${frame}.contentWindow,l=w.document.querySelector('[data-native-edit=caret]'),m=l?.getScreenCTM();if(!m)return null;const a=new w.DOMPoint(l.x1.baseVal.value,l.y1.baseVal.value).matrixTransform(m),z=new w.DOMPoint(l.x2.baseVal.value,l.y2.baseVal.value).matrixTransform(m);const t=a.y<=z.y?a:z;return{x:Math.round(t.x+w.scrollX),y:Math.round(t.y+w.scrollY)}})()`,
            );
        const caret = () =>
            b.evaluate(
                `JSON.stringify(${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection ?? null)`,
            );

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        // The app's own first page before the host is asked for its state.
        await awaitShownPage(b);
        await ready();
        const file = path.join(process.env.TMPDIR ?? '/tmp', 'paste-caret.litryn');
        await fs.writeFile(file, document);
        const opened = (await state()).document;
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(
            async () => (await state()).document !== opened && (await bytes()) === document,
        );
        await ready();

        stage = 'the window holds the keyboard';
        await clickPage(1.2, 1.1);
        await b.wait(async () => (await caret()) !== 'null');
        assert(
            await b.evaluate(`document.hasFocus()&&${frame}.contentDocument.hasFocus()`),
            `the page has no keyboard (in Firefox, run windowed with a window manager)`,
        );

        stage = 'a paragraph copied';
        await b.key('Home', ['Control']);
        await b.key('ArrowDown', ['Control', 'Shift']);
        await ready();
        await b.key('c', ['Control']);
        await pause(300);

        stage = "the caret waits hidden for the paste's end";
        // The middle of the third paragraph: its third line's start.
        await b.key('ArrowDown', ['Control']);
        await b.key('ArrowDown', ['Control']);
        await b.key('ArrowDown');
        await b.key('ArrowDown');
        await b.key('Home');
        await ready();
        // The keys' caret, drawn where the page has it: a frame draws it after the page moves it.
        const settled = async () => {
            const [now, page] = [await drawn(), await placed()];
            return !!now && !!page && now.x === page.x && now.y === page.y;
        };
        await b.wait(settled);
        const start = await drawn();
        // Each frame's drawn caret from the paste's dispatch, and the view's scroll.
        await b.evaluate(
            `(()=>{const w=${frame}.contentWindow;w.litrynPasteFrames=[];w.addEventListener('paste',()=>{const t0=w.performance.now();const tick=()=>{const c=w.litrynCaret.state();w.litrynPasteFrames.push({ms:Math.round(w.performance.now()-t0),caret:c&&{x:Math.round(c.x),y:Math.round(c.y)},scroll:Math.round(w.scrollY)});if(w.litrynPasteFrames.length<600)w.requestAnimationFrame(tick)};w.requestAnimationFrame(tick)},{capture:true,once:true})})()`,
        );
        const scroll = await b.evaluate(`Math.round(${frame}.contentWindow.scrollY)`);
        await b.key('v', ['Control']);
        await b.wait(async () => (await bytes()).split('Paragraph 1 runs').length === 3);
        await ready();
        await b.wait(settled);
        // The frames up to the first that draws the caret: a fast paste is shown before the next.
        await b.wait(() =>
            b.evaluate(`${frame}.contentWindow.litrynPasteFrames.some((f) => f.caret)`),
        );
        const end = await drawn();
        assert.notDeepEqual(end, start, `the paste moved the caret`);
        assert(end.y > start.y, `the caret stands below where the paste began`);
        const frames = await b.evaluate(`${frame}.contentWindow.litrynPasteFrames`);
        const atStart = frames.filter(
            (f) => f.caret && f.caret.x === start.x && f.caret.y === start.y,
        );
        assert.deepEqual(
            atStart,
            [],
            `no frame from the dispatch draws the caret where the paste began: ${JSON.stringify(frames.slice(0, 40))}`,
        );
        const shown = frames.filter((f) => f.caret);
        assert(shown.length, `a frame draws the caret: ${JSON.stringify(frames.slice(0, 40))}`);
        assert.deepEqual(
            shown[0].caret,
            end,
            `the first frame drawing it draws it at the paste's end: ${JSON.stringify(frames.slice(0, 40))}`,
        );
        assert(
            frames.every((f) => f.scroll === scroll),
            `the view stays: ${JSON.stringify(frames.filter((f) => f.scroll !== scroll).slice(0, 5))}`,
        );

        stage = 'typing goes on at the caret';
        await b.type('X');
        await b.wait(async () => (await bytes()).includes('X'));
        assert(!b.errors.length, JSON.stringify(b.errors));
        console.log(`PASS a paste's caret waits hidden for its end (${route})`);
    });
} catch (error) {
    throw Error(`${error.message}`, { cause: error });
} finally {
    await app.close();
}
