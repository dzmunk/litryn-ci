// A pinch zooms the document, never the interface (EDITOR_APP "Pinch zoom"): Ctrl+wheel,
// as Chrome, Edge and Firefox deliver a touchpad pinch, is taken from the browser. While it lasts
// the page as drawn is scaled about the pointer; once it rests the pages are drawn again at the
// new scale, sharp: every glyph canvas holds a device pixel per pixel shown. The interface keeps
// its size, the page point under the pointer stays within a pixel, a click afterwards lands on the
// character under it, and the zoom stays within the zoom menu's range, 10% to 800%. At 800% the
// glyphs are still drawn a device pixel per pixel shown, in tiles near the viewport only: their
// pixels stay within a few viewports' worth as the page scrolls. The caret, drawn over the pages,
// follows the pinch: mid-gesture and after it rests it stands on its line's glyphs within a pixel.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { pause, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
});
const lead = 'First sentence here. Second sentence follows it! Third one?';
// Pages wider than the pane and text for several of them: the pane can scroll the page point
// under the pointer back under it (at a document's edge, or with a page narrower than the pane and
// so centred, the page keeps its place instead).
const filler = Array.from({ length: 40 }, (_, i) => `Paragraph ${i + 1} fills the pages below.`);
const source = String.raw`\style(basic,font-family:"Tinos",font-size:12pt,language:"en-us")
\document(style:basic)
\paginate(text,width:11in,height:6in){
${lead}

${filler.join('\n\n')}
}
`;
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const text = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        const frame = jsHook('preview.frame');
        // The first page's box in the frame's viewport, the zoom it is shown at, the transform on
        // the document and, per glyph canvas, its device pixels against its shown pixels.
        const page = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame}),d=f.contentDocument,s=d.querySelector('#document svg.page'),r=s.getBoundingClientRect(),c=[...d.querySelectorAll('#document canvas')].filter(c=>c.width>1).map(c=>c.width/(c.getBoundingClientRect().width*devicePixelRatio));return{left:r.left,top:r.top,width:r.width,height:r.height,zoom:parseFloat(s.style.width)/Number(s.getAttribute('width')),transform:d.getElementById('document').style.transform,canvases:c,frame:(({x,y})=>({x,y}))(f.getBoundingClientRect())}})()`,
            );
        // The interface's sizes: what a browser zoom would change (the zoom menu's width follows
        // the percentage it shows, so its height and type size stand for it).
        const chrome = () =>
            b.evaluate(
                `(()=>{const q=(h)=>{const e=document.querySelector('[data-test="'+h+'"]');if(!e)return null;const r=e.getBoundingClientRect();return [r.width,r.height,getComputedStyle(e).fontSize].join()};const z=document.querySelector('[data-test="view.zoom"]');return{scale:visualViewport?.scale??1,dpr:devicePixelRatio,width:document.documentElement.clientWidth,zoom:z&&[z.getBoundingClientRect().height,getComputedStyle(z).fontSize].join(),panel:q('properties.panel'),frame:q('preview.frame')}})()`,
            );
        // The screen point of each inked glyph of the first page, in reading order.
        const glyphs = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame}),w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[0];const g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink),c=g.map(g=>({x:(g.ink[0]+g.ink[2])/2,y:(g.ink[1]+g.ink[3])/2,line:Math.round(g.matrix[5]*100)})).sort((a,b)=>a.line-b.line||a.x-b.x);const m=svg.getScreenCTM(),r=f.getBoundingClientRect();return c.map(p=>{const q=new w.DOMPoint(p.x,p.y).matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y}})})()`,
            );
        // The caret's line, the drawn caret and the first page's box, in the frame's viewport,
        // with the transform shown: read at once, so mid-gesture they are of one frame. The line
        // (`[data-native-edit=caret]`) is the caret's place on the page; the drawn caret stands on
        // whole device pixels (native_caret.js), so it is compared with the line, never across
        // scales.
        const caretBox = () =>
            b.evaluate(
                `(()=>{const d=document.querySelector(${frame}).contentDocument,c=d.getElementById('litryn-caret'),l=d.querySelector('#document [data-native-edit=caret]'),r=d.querySelector('#document svg.page').getBoundingClientRect(),k=c&&!c.hidden?c.getBoundingClientRect():null,m=l?.getScreenCTM(),at=(x,y)=>new DOMPoint(x,y).matrixTransform(m),a=m&&at(l.x1.baseVal.value,l.y1.baseVal.value),z=m&&at(l.x2.baseVal.value,l.y2.baseVal.value);return{transform:d.getElementById('document').style.transform,dpr:devicePixelRatio,page:{left:r.left,top:r.top,width:r.width,height:r.height},line:a&&{x:a.x,top:Math.min(a.y,z.y),height:Math.abs(z.y-a.y)},caret:k&&{x:k.left+k.width/2,top:k.top,height:k.height}}})()`,
            );
        // Where the caret's line stands as a share of its page, to compare across scales.
        const share = ({ page: p, line: c }) => ({
            x: (c.x - p.left) / p.width,
            y: (c.top - p.top) / p.height,
            h: c.height / p.height,
        });
        // The line keeps its share of the page within 0.05 px, and the caret is drawn on it,
        // within one device pixel.
        const sameShare = (box, was, label) => {
            assert(box.caret && box.line, `${label}: the caret is shown`);
            const { page: p, line: l, caret: c } = box;
            const off = {
                x: l.x - (p.left + was.x * p.width),
                y: l.top - (p.top + was.y * p.height),
                h: l.height - was.h * p.height,
            };
            const drawn = { x: c.x - l.x, y: c.top - l.top, h: c.height - l.height };
            console.log(`MEASURES ${browser} caret ${label} ${JSON.stringify({ off, drawn })}`);
            assert(
                Math.abs(off.x) <= 0.05 && Math.abs(off.y) <= 0.05 && Math.abs(off.h) <= 0.05,
                `${label}: the caret stays on its line's glyphs (${JSON.stringify(off)})`,
            );
            const pixel = 1 / box.dpr;
            assert(
                Math.abs(drawn.x) <= pixel &&
                    Math.abs(drawn.y) <= pixel &&
                    Math.abs(drawn.h) <= pixel,
                `${label}: the caret is drawn on its line (${JSON.stringify(drawn)})`,
            );
        };
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `!!document.querySelector(${frame})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await ready();
        stage = 'open';
        const file = path.join(b.downloadDir, 'pinch.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await state()).document === '2');
        await ready();
        await pause(300);

        stage = 'a pinch spreading over "sentence"';
        const interfaceBefore = await chrome();
        const before = await page();
        // "First"(0-4) "sentence"(5-12).
        let g = await glyphs();
        const at = g[7];
        // A caret in "sentence", on its glyphs: between the centres of the glyphs about it.
        await b.clicks(at.x, at.y, { count: 1 });
        await b.wait(async () => !!(await caretBox()).caret);
        await pause(200);
        const placed = await caretBox();
        {
            const x = placed.caret.x + before.frame.x,
                top = placed.caret.top + before.frame.y;
            assert(x > g[6].x && x < g[8].x, `the caret stands in "sentence" (${x})`);
            assert(top < at.y && top + placed.caret.height > at.y, 'the caret spans its line');
        }
        sameShare(placed, share(placed), 'placed');
        const caretShare = share(placed);
        // The wheel turns at a whole pixel, the point a wheel event can name in either browser.
        const point = { x: Math.round(at.x), y: Math.round(at.y) };
        const local = { x: point.x - before.frame.x, y: point.y - before.frame.y };
        const fx = (local.x - before.left) / before.width,
            fy = (local.y - before.top) / before.height;
        for (let i = 0; i < 6; ++i) await b.wheel(point.x, point.y, -10, ['Control']);
        const turned = Date.now();
        const midway = await caretBox();
        const during = await page();
        await b.wait(async () => {
            const p = await page();
            return !p.transform && Math.abs(p.zoom - before.zoom) > 0.1;
        });
        // From the last wheel event to the pages drawn again (the rest is 150 ms of it).
        const restMs = Date.now() - turned;
        await ready();
        await pause(300);
        const after = await page();
        const interfaceAfter = await chrome();
        const anchor = {
            x: after.left + fx * after.width - local.x,
            y: after.top + fy * after.height - local.y,
        };
        console.log(
            `MEASURES ${browser} ${JSON.stringify({ before: before.zoom, after: after.zoom, fluid: during.transform, restMs, anchor, canvases: after.canvases })}`,
        );
        assert.deepEqual(interfaceAfter, interfaceBefore, 'the interface keeps its size');
        assert.equal(interfaceAfter.scale, 1, 'no browser zoom');
        assert(after.zoom > before.zoom * 1.5, `zoomed in (${before.zoom} to ${after.zoom})`);
        assert(after.zoom <= 8, 'within the zoom menu');
        assert(
            Math.abs(anchor.x) <= 1 && Math.abs(anchor.y) <= 1,
            'the point stays under the pointer',
        );
        assert(after.canvases.length > 0, 'the page draws its glyphs on canvases');
        for (const ratio of after.canvases)
            assert(Math.abs(ratio - 1) < 0.02, `drawn again sharp at the new scale (${ratio})`);

        stage = 'the caret follows the pinch';
        assert(midway.transform, 'measured mid-gesture');
        sameShare(midway, caretShare, 'mid-gesture');
        sameShare(await caretBox(), caretShare, 'at rest');

        stage = 'a click after the zoom lands on its character';
        g = await glyphs();
        await b.clicks(g[7].x, g[7].y, { count: 2 });
        await b.type('#');
        await b.wait(async () => (await text()).includes('First # here.'));
        await ready();

        stage = 'at 800% the glyphs are sharp, drawn in tiles near the viewport';
        const zoomTo = (value) =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('view.zoom')});s.value='${value}';s.dispatchEvent(new Event('change'))})()`,
            );
        // The glyph canvases' device pixels, against the frame's viewport's; how many meet it.
        const pixels = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${frame}).contentWindow,d=w.document,c=[...d.querySelectorAll('#document canvas')].filter(c=>c.width>1);return{total:c.reduce((n,c)=>n+c.width*c.height,0),width:w.innerWidth*w.devicePixelRatio,height:w.innerHeight*w.devicePixelRatio,largest:Math.max(0,...c.map(c=>c.width)),shown:c.filter(c=>{const r=c.getBoundingClientRect();return r.bottom>0&&r.top<w.innerHeight&&r.right>0&&r.left<w.innerWidth}).length}})()`,
            );
        const sharpAt = async (scale, label) => {
            await b.wait(async () => {
                const p = await page();
                return !p.transform && Math.abs(p.zoom - scale) < 0.001;
            });
            await ready();
            await pause(300);
            const shown = await page();
            const drawn = await pixels();
            console.log(`MEASURES ${browser} ${label} ${JSON.stringify(drawn)}`);
            assert(shown.canvases.length > 0 && drawn.shown > 0, `${label}: glyphs drawn`);
            for (const ratio of shown.canvases)
                assert(Math.abs(ratio - 1) < 0.02, `${label}: sharp (${ratio})`);
            return drawn;
        };
        await zoomTo(8);
        // A layer's tiles stand within half the viewport's size around it, each 512 device pixels
        // square: no more than that area, a tile wider on each side.
        const bound = (p) => (2 * p.width + 1024) * (2 * p.height + 1024);
        const near = await sharpAt(8, 'at 800%');
        assert(near.largest <= 512, `at 800% the glyphs are tiles (${near.largest})`);
        assert(near.total <= bound(near), `at 800% within the viewport's tiles (${near.total})`);
        await b.evaluate(
            `document.querySelector(${frame}).contentWindow.scrollBy(0, 3 * document.querySelector(${frame}).contentWindow.innerHeight)`,
        );
        await pause(300);
        const scrolled = await sharpAt(8, 'at 800% scrolled');
        assert(scrolled.total <= bound(scrolled), `scrolled within the viewport's tiles`);
        await zoomTo(0.1);
        await sharpAt(0.1, 'at 10%');

        stage = 'Ctrl+wheel from a mouse zooms out, no further than the zoom menu';
        await zoomTo(1);
        await ready();
        for (let i = 0; i < 16; ++i) await b.wheel(at.x, at.y, 120, ['Control']);
        await b.wait(async () => {
            const p = await page();
            return !p.transform && Math.abs(p.zoom - 0.1) < 0.001;
        });
        assert.deepEqual(await chrome(), interfaceBefore, 'the interface keeps its size');
        console.log(
            `PASS pinch zoom (${browser}): the page, not the interface, from ${before.zoom.toFixed(2)} to ${after.zoom.toFixed(2)}, anchored within a pixel and drawn again sharp`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
