// Placed SVG in the running editor. The Placed SVG example opens from the gallery with its
// drawing: its source is the example's bytes, each placed SVG is an empty image in its place (the
// editor's handle on its geometry) followed by native paint of the image's source, never the
// file itself, and the page's paint, rendered by the browser, matches the browser's own
// rendering of the file at the image's place and size. The small copy keeps its shape.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { clickExample, withEditorBrowser } from './editor_browser_driver.mjs';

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
                  path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
const example = await fs.readFile('examples/placed-svg.litryn', 'utf8');
const drawing = (await fs.readFile('examples/resources/compass.svg')).toString('base64');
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
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector('#diagnostics').textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
                ),
            );
        await b.viewport(1280, 800);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector('[data-command=new]')&&!!document.querySelector('#native-frame')?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await b.wait(() => b.evaluate(`!!document.querySelector('#diagnostics')?.textContent`));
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

        stage = 'the Placed SVG example opens with its drawing';
        await click('details.app-menu:first-of-type summary');
        await click('[data-command=examples]');
        await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
        await clickExample(b, 'Placed SVG');
        await b.wait(async () => (await source()) === example);
        await ready();
        const now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);

        stage = 'each placed SVG is its place, then native paint of its source';
        const places = await b.evaluate(
            `(()=>{const d=document.querySelector('#native-frame').contentDocument,out=[];for(const e of d.querySelectorAll('svg[data-image]')){const source=e.getAttribute('data-image').split(' ')[1],r=e.querySelector('image').getBoundingClientRect();out.push({href:e.querySelector('image').getAttribute('href'),width:r.width,height:r.height,paths:d.querySelectorAll('g[data-scope] path[data-graphic^="1 '+source+' "]').length});}return out;})()`,
        );
        assert.equal(places.length, 2);
        for (const place of places) {
            assert.equal(
                place.href,
                'data:image/svg+xml;base64,' +
                    Buffer.from('<svg xmlns="http://www.w3.org/2000/svg"/>').toString('base64'),
            );
            assert(place.paths >= 20, `the drawing's records: ${place.paths}`);
            assert(Math.abs(place.width / place.height - 1) < 0.01, 'a square rose');
        }
        assert.equal(places[0].paths, places[1].paths);
        const sizes = places.map((p) => p.width).sort((x, y) => x - y);
        assert(Math.abs(sizes[1] / sizes[0] - 2) < 0.02, `2in and 1in wide: ${sizes}`);
        const html = await b.evaluate(
            'document.querySelector("#native-frame").contentDocument.documentElement.outerHTML',
        );
        assert(!html.includes(drawing.slice(0, 64)), "the file's own bytes never reach the page");

        stage = "the page's paint is the browser's own rendering of the file";
        const compared = await b.evaluate(
            `(async()=>{const w=document.querySelector('#native-frame').contentWindow,d=w.document,page=d.querySelector('svg.page'),copy=page.cloneNode(true);for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect.paper'))e.remove();const vb=page.viewBox.baseVal,scale=96;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy)))));const own=await load('data:image/svg+xml;base64,${drawing}');const size=2*scale,a=d.createElement('canvas'),c=d.createElement('canvas');a.width=c.width=size;a.height=c.height=size;const x=a.getContext('2d'),y=c.getContext('2d');x.fillStyle=y.fillStyle='#fff';x.fillRect(0,0,size,size);y.fillRect(0,0,size,size);x.drawImage(painted,-(0.75-vb.x)*scale,-(0.75-vb.y)*scale);y.drawImage(own,0,0,size,size);const p=x.getImageData(0,0,size,size).data,q=y.getImageData(0,0,size,size).data;let sum=0,inked=0;for(let k=0;k<p.length;k+=4){sum+=Math.abs(p[k]-q[k])+Math.abs(p[k+1]-q[k+1])+Math.abs(p[k+2]-q[k+2]);inked+=q[k]<250?1:0;}return{mean:sum/(p.length/4*3),inked:inked/(p.length/4)};})()`,
        );
        assert(compared.inked > 0.5, `the rose is drawn: ${JSON.stringify(compared)}`);
        assert(compared.mean < 4, `the paint matches the file: ${JSON.stringify(compared)}`);
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS placed SVG: the Placed SVG example opens; each drawing is native paint in its ' +
                "place, as the browser renders the file, never the file's own bytes",
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
