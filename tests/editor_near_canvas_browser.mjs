// Select objects draws over the pages near the view alone (EDITOR_APP "Handles drawn again"): those
// the view shows and one on each side, so that it draws as much at 4 pages as at 103. Two prose
// documents, of 4 pages and of 103, the same paragraphs first, each with a small square written at
// the end of every paragraph, are opened in a window of one size, and Select objects is chosen in
// each: the canvas's own nodes on the pages (each element it marks its own, `data-canvas`, with all
// it holds) are as many in the one as in the other, and stand on the same pages, those in view and
// the one after them. Scrolled to the end of the long one, they stand on its last pages alone, none
// on the first; a square on the last page, clicked, has the keyboard, and keeps its handle and the
// keyboard when the view goes back to the first page. argv: worker, browser, route (native or
// wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    awaitPublication,
    queriesQuiet,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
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
// `n` paragraphs, each ending in a square written in its text: 60 make 4 pages, 1545 make 103.
const sourceOf = (n) =>
    '\\let(rust: (r: 180, g: 80, b: 40))\n' +
    documentSource(
        Array.from(
            { length: n },
            (_, i) => `${variedParagraph(i)} \\rectangle(width: 3mm, height: 3mm, fill: rust)`,
        ).join('\n\n'),
    );
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () => b.evaluate("(async()=> (await fetch('state')).json())()");
        const selecting = () =>
            b.evaluate(
                `document.querySelector(${jsHook('tool.select')})?.getAttribute('aria-pressed')==='true'`,
            );
        // The canvas's own nodes on the pages, the pages they stand on by index, and the object in
        // text whose handle has the page frame's keyboard.
        const canvas = () =>
            b.evaluate(
                `(()=>{const d=${frame}.contentDocument,pages=[...d.querySelectorAll('svg.page')],on=[];let nodes=0;for(const [i,p] of pages.entries()){const own=[...p.children].filter((c)=>c.hasAttribute('data-canvas'));if(own.length)on.push(i);for(const c of own)nodes+=1+c.getElementsByTagName('*').length;}return {pages:pages.length,on,nodes,focused:d.activeElement?.getAttribute?.('data-publishing-in-text')??null};})()`,
            );
        // The canvas as it stands once drawn: nothing asked of the session, every page made, and
        // the same canvas two frames apart, `more` true of it.
        const drawn = async (more = () => true) => {
            await awaitPublication(b);
            await queriesQuiet(b, 4000);
            let last = '',
                now = null;
            await b.wait(async () => {
                await b.evaluate(
                    'new Promise((r)=>requestAnimationFrame(()=>requestAnimationFrame(r)))',
                );
                now = await canvas();
                const same = JSON.stringify(now) === last;
                last = JSON.stringify(now);
                return same && more(now);
            }, 400);
            return now;
        };
        // Opens a document of `n` paragraphs, as File › Open does, with the Text tool, then chooses
        // Select objects.
        const open = async (name, n) => {
            stage = `open ${name}`;
            if (await selecting()) await b.clickElement(hook('tool.text'));
            const source = sourceOf(n);
            const file = path.join(b.downloadDir, `${name}.litryn`);
            await fs.writeFile(file, source);
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await state()).projection === source, 4000);
            if (!(await state()).authorized) await b.clickElement(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await awaitPublication(b);
            stage = `Select objects on ${name}`;
            await b.clickElement(hook('tool.select'));
            await b.wait(selecting);
            return drawn((c) => c.on.length > 0);
        };

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await b.evaluate('window.confirm=()=>true');

        const small = await open('near-4', 60);
        const large = await open('near-103', 1545);
        stage = 'as much drawn at 4 pages as at 103';
        assert.equal(small.pages, 4, 'the short document has 4 pages');
        assert.equal(large.pages, 103, 'the long one 103');
        assert(
            small.on[0] === 0 && small.on.length < 4,
            `drawn over the pages in view and the next alone: ${small.on}`,
        );
        assert.deepEqual(large.on, small.on, 'drawn over the same pages at 103 pages');
        assert.equal(large.nodes, small.nodes, 'as many nodes at 103 pages as at 4');

        stage = 'scrolled to the last page';
        await b.evaluate(
            `(()=>{const w=${frame}.contentWindow;w.scrollTo(0,w.document.scrollingElement.scrollHeight);})()`,
        );
        const end = await drawn((c) => c.on.includes(102));
        assert(
            end.on.length <= 3 && end.on.every((page) => page >= 100),
            `drawn over the last pages alone: ${end.on}`,
        );

        stage = 'a square on the last page clicked';
        const square = await b.evaluate(
            `(()=>{const f=${frame},p=f.contentDocument.querySelectorAll('svg.page')[102],h=p.querySelector('[data-publishing-in-text]');if(!h)return null;const r=h.getBoundingClientRect(),q=f.getBoundingClientRect();return {key:h.getAttribute('data-publishing-in-text'),x:q.left+r.left+r.width/2,y:q.top+r.top+r.height/2};})()`,
        );
        assert(square, 'a square on the last page has its handle');
        await b.click(square.x, square.y);
        await drawn((c) => c.focused === square.key);

        stage = 'back to the first page';
        await b.evaluate(`${frame}.contentWindow.scrollTo(0,0)`);
        const back = await drawn((c) => c.on.includes(0));
        assert.deepEqual(
            back.on,
            [...small.on, 102],
            'the first pages, and the square on the last',
        );
        assert.equal(back.focused, square.key, "the keyboard still on the square's handle");
        console.log(
            `PASS near canvas (${browser}, ${route}): ${small.nodes} nodes over pages ${small.on} at 4 pages and at 103; scrolled, over pages ${end.on}`,
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
