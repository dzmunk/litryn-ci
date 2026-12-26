// Placed PDF pages in the running editor. The Placed PDF pages example opens from the gallery with
// its two PDFs: its source is the example's bytes, and each placed page in the preview, which
// renders no PDF, is its box: an SVG image of the fixed markup the preview admits, naming the
// file and the page with the notice that the page paints in PDF output only, which the browser
// decodes and draws at the page's shape (the leaflet's 288 by 180 point pages, the cover turned
// to 156 by 264).
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { clickExample, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';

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
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
const example = await fs.readFile('examples/placed-pdf.litryn', 'utf8');
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
                ),
            );
        await b.viewport(1280, 800);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('file.new')})&&!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await b.wait(() =>
            b.evaluate(`!!document.querySelector(${jsHook('problems.diagnostics')})?.textContent`),
        );
        await ready();
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };

        stage = 'the Placed PDF pages example opens with its two files';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Placed PDF pages');
        await b.wait(async () => (await source()) === example);
        await ready();
        const now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);

        stage = "each placed page is its box, the preview's own markup, drawn by the browser";
        const pages = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,out=[];for(const e of d.querySelectorAll('svg[data-image] image')){const href=e.getAttribute('href'),box=e.getBoundingClientRect(),i=new w.Image();i.src=href;await i.decode();const c=d.createElement('canvas');c.width=200;c.height=Math.round(200*box.height/box.width);const x=c.getContext('2d');x.drawImage(i,0,0,c.width,c.height);out.push({prefix:href.slice(0,26),text:w.atob(href.slice(26)),ratio:box.width/box.height,ground:[...x.getImageData(50,Math.round(c.height*0.08),1,1).data]});}return out;})()`,
        );
        assert.equal(pages.length, 3);
        const named = pages.map((p) => /<text [^>]*>([^<]*)<\/text>/.exec(p.text)[1]).sort();
        assert.deepEqual(named, [
            'leaflet-cover.pdf, page 1',
            'leaflet.pdf, page 1',
            'leaflet.pdf, page 2',
        ]);
        for (const page of pages) {
            assert.equal(page.prefix, 'data:image/svg+xml;base64,');
            assert(page.text.includes('>placed PDF pages paint in PDF output only</text>'));
            assert(!/script|href|url\(/i.test(page.text), 'nothing reaches out of the box');
            // The box's ground, #f2efe8, away from its crossing lines and text.
            assert(
                [242, 239, 232].every((v, k) => Math.abs(page.ground[k] - v) <= 3),
                JSON.stringify(page.ground),
            );
        }
        const ratio = (name) => pages.find((p) => p.text.includes(`>${name}</text>`)).ratio;
        // The leaflet's pages keep their 288 by 180 shape; the cover is turned and cropped.
        assert(Math.abs(ratio('leaflet.pdf, page 1') - 1.6) < 0.01);
        assert(Math.abs(ratio('leaflet.pdf, page 2') - 1.6) < 0.01);
        assert(Math.abs(ratio('leaflet-cover.pdf, page 1') - 156 / 264) < 0.01);
        stage = 'Duplicate the back page with its page number, explicit box and file pin';
        await click(hook('tool.select'));
        const back = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),e=[...f.contentDocument.querySelectorAll('[data-publishing-object] rect')].find(r=>r.getAttribute('y')==='4'&&r.getAttribute('width')==='3');if(!e)return null;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect();return{id:e.closest('[data-publishing-object]').getAttribute('data-publishing-object'),x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
            );
        if (await b.evaluate(`document.querySelector(${jsHook('properties.panel')}).hidden`))
            await click(hook('properties.toggle'));
        // The picture is selected once its Properties show; a click landing while the page is
        // still being installed selects nothing, so it is clicked again until then.
        await b.wait(async () => {
            const point = await back();
            if (!point) return false;
            await b.click(point.x, point.y);
            return b.evaluate(
                `!!document.querySelector(${JSON.stringify(hookKey('properties.image', point.id))}+':not([hidden])')`,
            );
        });
        await click(hook('object.duplicate'));
        await b.wait(async () => (await source()).match(/\\image\(/g)?.length === 4);
        await ready();
        const pictures = (await source()).match(/\\image\([^)]*\)/g);
        assert.equal(pictures[2], pictures[1].replace('x: 1in, y: 4in', 'x: 1.25in, y: 4.25in'));
        assert(pictures[2].includes('pdf-page: 2, pdf-box: crop'));
        const backs = await b.evaluate(
            `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return [...w.document.querySelectorAll('svg[data-image] image')].filter(e=>w.atob(e.getAttribute('href').slice(26)).includes('>leaflet.pdf, page 2</text>')).length})()`,
        );
        assert.equal(backs, 2);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === example);
        await ready();
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS placed PDF: the Placed PDF pages example opens; each page previews as its box, ' +
                'named with its file and page and the PDF-only notice, at its own shape. Duplicate keeps the page and box through Undo',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
