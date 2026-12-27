// Objects a command's call makes in text, through visible UI and real input only (EDITOR_APP
// "Objects in text"). The Generated report example opens from the gallery: each \section call
// draws a figure and a gauge that no source writes. With Select objects a click on the first
// figure chooses it, says nothing and outlines it, with no grip; Properties names it Object, "Made
// by \section", and that name, pressed, selects the whole call in Source. Chosen again on the
// page, Delete says where it changes and the source keeps its bytes; Escape gives it up. The
// first gauge, chosen the same way, names the same call. Every step checks the exact source
// bytes. argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    awaitPublication,
    clickExample,
    queriesQuiet,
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
const MADE = "A command's call makes this object: it changes where that call is written.";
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
                `(()=>{const d=${frame}.contentDocument,k=${JSON.stringify(key)},h=d.querySelector('[data-publishing-in-text="'+k+'"]'),t=(n)=>document.querySelector('[data-test="'+n+'"]'),seen=(e)=>!!e&&e.getClientRects().length>0;return{outline:!!d.querySelector('[data-chosen-in-text="'+k+'"]'),pressed:h?.getAttribute('aria-pressed')??null,grips:!!d.querySelector('[data-publishing-free="'+k+'"]')||!!h?.querySelector('[data-grip]'),notice:t('status.notice')?.hidden?'':(t('status.notice')?.textContent??''),canvas:t('canvas.error')?.textContent??'',kind:t('properties.title')?.textContent??'',made:seen(t('in-text.made'))?t('in-text.made').textContent:''}})()`,
            );
        // Chooses the object `key` with a click at the middle of its handle, scrolled into view:
        // outlined, its handle pressed, with no grip, Properties naming it Object, made by
        // \section. The click says nothing: the notice line and the canvas's say what they said
        // before it, or nothing.
        const choose = async (key) => {
            const before = await shown(key);
            await b.clickAt(
                `(first)=>{const f=${frame},d=f.contentDocument,h=d.querySelector('[data-publishing-in-text=${JSON.stringify(key)}] rect');if(!h)return null;if(first)h.scrollIntoView({block:'center'});const o=f.getBoundingClientRect(),r=h.getBoundingClientRect(),x=r.x+r.width/2,y=r.y+r.height/2;return h.parentElement.contains(d.elementFromPoint(x,y))?{x:o.x+x,y:o.y+y,within:f}:null}`,
            );
            await b
                .wait(async () => {
                    const s = await shown(key);
                    return s.outline && s.pressed === 'true' && s.made.includes('\\section');
                })
                .catch(async (error) => {
                    throw Error(`${error.message}: ${JSON.stringify(await shown(key))}`);
                });
            const s = await shown(key);
            assert.equal(s.grips, false, 'no grip: nothing on the page changes it');
            for (const line of ['notice', 'canvas'])
                assert(['', before[line]].includes(s[line]), `it says nothing: ${s[line]}`);
            assert.equal(s.kind, 'Object');
            assert.match(s.made, /Made by\s*\\section/);
        };

        stage = 'open Generated report';
        await b.evaluate('window.confirm=()=>true');
        await click(hook('file.examples'));
        await clickExample(b, 'Generated report');
        await awaitPublication(b);
        const written = await source();
        assert(written.includes(CALL), 'the report writes the call');
        await click(hook('tool.select'));
        await queriesQuiet(b);
        // The objects calls made: the first figure and the first gauge (a shape in a line).
        const made = await b.evaluate(
            `(()=>{const d=${frame}.contentDocument,key=(s)=>d.querySelector(s)?.getAttribute('data-object')??null;return{figure:key('g[data-object][data-made][data-figure]'),gauge:key('g[data-object][data-made]:not([data-figure])')}})()`,
        );
        assert(
            made.figure && made.gauge,
            `the page paints objects calls made: ${JSON.stringify(made)}`,
        );

        stage = 'a click on the figure chooses it';
        await choose(made.figure);

        stage = 'Made by selects the call in Source';
        await click(hook('in-text.made-call'));
        const selected = () =>
            b.evaluate(
                `document.querySelector('.cm-content')?.ownerDocument.getSelection()?.toString()??''`,
            );
        await b
            .wait(
                async () =>
                    (await selected()) === CALL &&
                    (await b.evaluate(`!!document.activeElement?.closest('.cm-editor')`)),
            )
            .catch(async (error) => {
                throw Error(`${error.message}: selected ${JSON.stringify(await selected())}`);
            });
        assert.equal(await source(), written);

        stage = 'Delete on the page says where it changes';
        await choose(made.figure);
        await b.key('Delete');
        await b
            .wait(async () => (await shown(made.figure)).canvas === MADE)
            .catch(async (error) => {
                throw Error(`${error.message}: ${JSON.stringify(await shown(made.figure))}`);
            });
        assert.equal(await source(), written, 'Delete changes nothing');
        await b.key('Escape');
        await b.wait(async () => !(await shown(made.figure)).outline);

        stage = 'the gauge names its call too';
        await choose(made.gauge);
        await click(hook('in-text.made-call'));
        await b
            .wait(async () => (await selected()) === CALL)
            .catch(async (error) => {
                throw Error(`${error.message}: selected ${JSON.stringify(await selected())}`);
            });
        assert.equal(await source(), written);
        console.log(
            `PASS objects calls make (${browser}, ${route}): chosen alone by a click, outlined with no grip, ` +
                'Made by their command, which selects its call in Source; Delete says where they change',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
