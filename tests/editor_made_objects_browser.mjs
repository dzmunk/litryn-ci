// Objects a command's call makes in text, through visible UI and real input only (EDITOR_APP
// "Objects in text"). The Generated report example opens from the gallery: each \section call
// draws a figure and a gauge that no source writes. With Select objects a click on the first
// figure chooses it, says nothing and outlines it, with no grip; Properties names it Object, "Made
// by \section", and that name, pressed, selects the whole call in Source. Chosen again on the
// page, Delete says where it changes and the source keeps its bytes; Escape gives it up. The
// first gauge names the same call. The footer's mark names \swatch. Both select the exact call
// in Source without changing the document. In a book, an object added to a chapter is chosen
// in the main file and points back to its chapter, with no control for moving or editing it.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    awaitPublication,
    clickExample,
    openSourcePane,
    queriesQuiet,
    sourceTextPoint,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve('dependencies/fonts/tinos/Tinos-' + f + '.ttf'),
              ),
          });
// The call that makes the report's first figure and its first gauge.
const CALL =
    '\\section(key: reach){The comment under each generated heading is authored here and edits like any other text.}';
const SWATCH = '\\swatch';
const MADE = "A command's call makes this object: it changes where that call is written.";
const PART = 'chapters/two.litryn';
const ELSEWHERE = `This object is written in ${PART}, another file of this book: open that file from File › Dependencies.`;
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        const state = () => b.evaluate("(async()=> (await fetch('state')).json())()");
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        // What the window shows of the object `key`: its outline, its handle pressed, a grip or a
        // free handle of its own, the notice line and the canvas's, and Properties' kind and Made
        // by.
        const shown = (key) =>
            b.evaluate(
                `(()=>{const d=${frame}.contentDocument,k=${JSON.stringify(key)},h=d.querySelector('[data-publishing-in-text="'+k+'"]'),t=(n)=>document.querySelector('[data-test="'+n+'"]'),seen=(e)=>!!e&&e.getClientRects().length>0;return{outline:!!d.querySelector('[data-chosen-in-text="'+k+'"]'),pressed:h?.getAttribute('aria-pressed')??null,grips:!!d.querySelector('[data-publishing-free="'+k+'"]')||!!h?.querySelector('[data-grip]'),notice:t('status.notice')?.hidden?'':(t('status.notice')?.textContent??''),kind:t('properties.title')?.textContent??'',made:seen(t('in-text.made'))?t('in-text.made').textContent:''}})()`,
            );
        // Chooses the object `key` with a click at the middle of its handle, scrolled into view:
        // outlined, its handle pressed, with no grip, Properties naming it Object, made by
        // the command. The click brings no notice.
        const choose = async (key, command, file = null) => {
            const before = await shown(key);
            // The chapter may be several pages away. Its handle exists only near the view.
            await b.clickAt(
                `(first)=>{
                    const f=${frame},d=f.contentDocument;
                    if(first)d.querySelector('g[data-object=${JSON.stringify(key)}]')?.scrollIntoView({block:'center'});
                    const h=d.querySelector('[data-publishing-in-text=${JSON.stringify(key)}] rect');
                    if(!h)return null;
                    const o=f.getBoundingClientRect(),r=h.getBoundingClientRect(),x=r.x+r.width/2,y=r.y+r.height/2;
                    return h.parentElement.contains(d.elementFromPoint(x,y))?{x:o.x+x,y:o.y+y,within:f}:null
                }`,
            );
            await b
                .wait(async () => {
                    const s = await shown(key);
                    return s.outline && s.pressed === 'true' && s.made.includes(command);
                })
                .catch(async (error) => {
                    throw Error(`${error.message}: ${JSON.stringify(await shown(key))}`);
                });
            const s = await shown(key);
            assert.equal(s.grips, false, 'no grip: nothing on the page changes it');
            assert(['', before.notice].includes(s.notice), `it says nothing: ${s.notice}`);
            assert.equal(s.kind, 'Object');
            assert(s.made.includes('Made by'), s.made);
            const link = await b.evaluate(
                `document.querySelector(${jsHook('in-text.made-call')})?.textContent ?? null`,
            );
            assert.equal(link, file ? null : command);
            if (file)
                assert(s.made.includes(`Written in ${file}, another file of this book.`), s.made);
        };

        // Delete with the object chosen: it says `why`, and Escape gives the choice up.
        const refuses = async (key, why) => {
            await b.key('Delete');
            await b
                .wait(async () => (await shown(key)).notice === why)
                .catch(async (error) => {
                    throw Error(`${error.message}: ${JSON.stringify(await shown(key))}`);
                });
            await b.key('Escape');
            await b.wait(async () => !(await shown(key)).outline);
        };

        stage = 'open Generated report';
        await b.evaluate('window.confirm=()=>true');
        await click(hook('file.examples'));
        await clickExample(b, 'Generated report');
        await awaitPublication(b);
        const written = await source();
        assert(written.includes(CALL) && written.includes(SWATCH), 'the report writes both calls');
        await click(hook('tool.select'));
        await queriesQuiet(b);
        // The report's figure and gauge belong to the paginate. The repeated footer paints
        // a swatch in a separate text, before the gauge in paint order.
        const made = await b.evaluate(
            `(()=>{const d=${frame}.contentDocument,key=(s)=>d.querySelector(s)?.getAttribute('data-object')??null;
            return {
                figure:key('g[data-object^="report "][data-made][data-figure]'),
                gauge:key('g[data-object^="report "][data-made]:not([data-figure])'),
                swatch:key('g[data-object][data-made]:not([data-object^="report "]):not([data-figure])')
            }})()`,
        );
        assert(
            made.figure && made.gauge && made.swatch,
            `the page paints objects calls made: ${JSON.stringify(made)}`,
        );

        const selected = () =>
            b.evaluate(
                `document.querySelector('.cm-content')?.ownerDocument.getSelection()?.toString()??''`,
            );
        const selectCall = async (expected) => {
            await click(hook('in-text.made-call'));
            await b
                .wait(
                    async () =>
                        (await selected()) === expected &&
                        (await b.evaluate(`!!document.activeElement?.closest('.cm-editor')`)),
                )
                .catch(async (error) => {
                    throw Error(`${error.message}: selected ${JSON.stringify(await selected())}`);
                });
            assert.equal(await source(), written);
        };

        stage = 'a click on the figure chooses it';
        await choose(made.figure, '\\section');

        stage = 'Made by selects the call in Source';
        await selectCall(CALL);

        stage = 'Delete on the page says where it changes';
        await choose(made.figure, '\\section');
        await refuses(made.figure, MADE);
        assert.equal(await source(), written, 'Delete changes nothing');

        stage = 'the gauge names its call too';
        await choose(made.gauge, '\\section');
        await selectCall(CALL);

        stage = 'the footer swatch names its own call and selects it in Source';
        await choose(made.swatch, SWATCH);
        await selectCall(SWATCH);
        stage = "a rectangle written in the book's second chapter";
        await click(hook('file.examples'));
        await clickExample(b, 'A book in three files');
        await b.wait(async () => (await source()).includes(`\\include("${PART}")`));
        await awaitPublication(b);
        const book = await source();
        // Another file of the book, opened from File › Dependencies.
        const open = async (which) => {
            await click(hook('menu.file'));
            await click(hook('file.dependencies'));
            await click(`${hook('dependencies.list')} [data-${which}] button`);
        };
        await open(`included="${PART}"`);
        await b.wait(async () => (await source()).startsWith('-- Chapter two'));
        await awaitPublication(b);
        const chapter = await source();
        const at = chapter.indexOf('Twice a day');
        const shape = '\\rectangle(width: 20mm, height: 8mm, fill: gray) ';
        await openSourcePane(b);
        assert(at >= 0);
        await b.clickAt(sourceTextPoint('Twice a day'));
        await b.type(shape);
        const edited = chapter.slice(0, at) + shape + chapter.slice(at);
        await b.wait(async () => (await source()) === edited);
        await awaitPublication(b);
        await open('book');
        await b.wait(async () => (await source()) === book);
        await awaitPublication(b);
        await click(hook('tool.select'));
        await queriesQuiet(b);

        stage = 'the book names the file that writes it';
        const other = await b.evaluate(
            `[...${frame}.contentDocument.querySelectorAll('g[data-object]')].map((e)=>[e.getAttribute('data-object'),e.hasAttribute('data-made')])`,
        );
        assert.equal(JSON.stringify(other.map(([, by]) => by)), '[true]', JSON.stringify(other));
        const [[key]] = other;
        await choose(key, '\\rectangle', PART);
        await refuses(key, ELSEWHERE);
        assert.equal(await source(), book, 'the main file stays unchanged');
        await open(`included="${PART}"`);
        await b.wait(async () => (await source()) === edited);
        await awaitPublication(b);
        assert.equal(await source(), edited, 'the chapter keeps its rectangle');
        console.log(
            `PASS objects chosen in text (${browser}, ${route}): each Generated report call opens in Source. ` +
                'The book names the chapter containing the rectangle. Delete keeps both files intact.',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
