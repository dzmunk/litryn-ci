// A pinch zooms the document, never the interface (EDITOR_APP "Pinch zoom"): Ctrl+wheel,
// as Chrome, Edge and Firefox deliver a touchpad pinch, is taken from the browser. While it lasts
// the page as drawn is scaled about the pointer; once it rests the pages are drawn again at the
// new scale, sharp: every glyph canvas holds a device pixel per pixel shown. The interface keeps
// its size, the page point under the pointer stays within a pixel, a click afterwards lands on the
// character under it, and the zoom stays within the zoom menu's range, 10% to 800%. At 800% the
// glyphs are still drawn a device pixel per pixel shown, in tiles near the viewport only: their
// pixels stay within a few viewports' worth as the page scrolls. The caret, drawn over the pages,
// follows the pinch: mid-gesture and after it rests it stands on its line's glyphs within a pixel.
// A pinch the page held up past its rest (its next events made before the rest, taken after it, as
// while a publication lands) goes on as that pinch and ends on its point, though the rest could not
// keep it (Chrome, whose driver makes an event at a time of its own).
// Ctrl++ and Ctrl+- (the keypad's too) step the zoom about the caret, the interface still its own
// size; Ctrl+= at the caret is Subscript, and with no caret zooms in. With no caret in sight a zoom
// keeps the top edge of the topmost page whose top edge is in sight where it is, and with none the
// view's middle. A field takes the zoom keys as the page does, the document's name too, and the
// View menu names them. On a phone, with no caret in sight after Open (on a touch screen the
// keyboard stays down; Firefox, which emulates none, is left with no caret by Escape), a page of
// one line keeps the line in the window, from its start, at 100%, at Fit width and through the
// zoom steps from Fit Page. argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { chooseValue, pause, withEditorBrowser } from './editor_browser_driver.mjs';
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
// An ordinary page holding one line, at its top.
const oneLine = String.raw`\style(basic,font-family:"Tinos",font-size:12pt,language:"en-us")
\document(style:basic)
\paginate(text,width:8.5in,height:11in){
The harbour wall stands.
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
        const caretScript = `(()=>{const d=document.querySelector(${frame}).contentDocument,c=d.getElementById('litryn-caret'),l=d.querySelector('#document [data-native-edit=caret]'),r=d.querySelector('#document svg.page').getBoundingClientRect(),k=c&&!c.hidden?c.getBoundingClientRect():null,m=l?.getScreenCTM(),at=(x,y)=>new DOMPoint(x,y).matrixTransform(m),a=m&&at(l.x1.baseVal.value,l.y1.baseVal.value),z=m&&at(l.x2.baseVal.value,l.y2.baseVal.value);return{transform:d.getElementById('document').style.transform,dpr:devicePixelRatio,page:{left:r.left,top:r.top,width:r.width,height:r.height},line:a&&{x:a.x,top:Math.min(a.y,z.y),height:Math.abs(z.y-a.y)},caret:k&&{x:k.left+k.width/2,top:k.top,height:k.height}}})()`;
        const caretBox = () => b.evaluate(caretScript);
        // So many turns of the wheel with Ctrl held, and the caret after the last. The page gets
        // them, and is read, in one task: turns the driver makes stand as far apart as the machine
        // is busy, and further apart than a pinch rests they are two pinches.
        const pinch = (x, y, deltaY, turns) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame}),w=f.contentWindow,r=f.getBoundingClientRect(),at={clientX:${x}-r.x,clientY:${y}-r.y};for(let i=0;i<${turns};++i)w.document.elementFromPoint(at.clientX,at.clientY).dispatchEvent(new w.WheelEvent('wheel',{...at,deltaY:${deltaY},ctrlKey:true,bubbles:true,cancelable:true,view:w}));return ${caretScript}})()`,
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
        await b.wait(async () => (await text()) === source);
        await ready();
        // The rulers come half a second after the first pages, and a page this wide in its view then
        // moves clear of the left one (EDITOR_APP "Rulers and the page edge"): measured from there.
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${frame}).contentDocument.documentElement.style.paddingInline`,
            ),
        );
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
        // A whole pixel, the point a wheel event can name in either browser.
        const point = { x: Math.round(at.x), y: Math.round(at.y) };
        const local = { x: point.x - before.frame.x, y: point.y - before.frame.y };
        const fx = (local.x - before.left) / before.width,
            fy = (local.y - before.top) / before.height;
        const midway = await pinch(point.x, point.y, -10, 6);
        const turned = Date.now();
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
            `MEASURES ${browser} ${JSON.stringify({ before: before.zoom, after: after.zoom, fluid: midway.transform, restMs, anchor, canvases: after.canvases })}`,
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

        stage = 'a pinch the page held up past its rest ends on its point';
        if (!b.firefox) {
            // From Fit Page, where the page fills the pane's width less its margins: one turn of
            // the pinch, and its rest, which cannot keep the point (the page, wider than the pane
            // now, stands at the document's left edge with no margin, and no room for the rulers,
            // turned off).
            await b.clickElement(hook('menu.view'));
            await b.clickElement(hook('view.rulers'));
            await b.key('0', ['Control']);
            await b.wait(async () => {
                const p = await page();
                return !p.transform && p.zoom < after.zoom * 0.9;
            });
            await ready();
            await b.evaluate(`document.querySelector(${frame}).contentWindow.scrollTo(0, 0)`);
            const held = await page();
            g = await glyphs();
            const spot = { x: Math.round(g[7].x), y: Math.round(g[7].y) };
            const inside = { x: spot.x - held.frame.x, y: spot.y - held.frame.y };
            const fraction = {
                x: (inside.x - held.left) / held.width,
                y: (inside.y - held.top) / held.height,
            };
            // How far the page point first under the pointer stands from it.
            const off = (p) => ({
                x: p.left + fraction.x * p.width - inside.x,
                y: p.top + fraction.y * p.height - inside.y,
            });
            // Each event says when it was made: the first now, the others 5 ms apart after it.
            const made = Date.now();
            await b.wheel(spot.x, spot.y, -10, ['Control'], made);
            await b.wait(async () => {
                const p = await page();
                return !p.transform && p.zoom > held.zoom * 1.05;
            });
            const slipped = off(await page());
            assert(
                Math.abs(slipped.x) > 1 || Math.abs(slipped.y) > 1,
                `the rest could not keep the point (${JSON.stringify(slipped)})`,
            );
            // The rest of the pinch: made before its rest was due, taken after the rest.
            for (let i = 1; i < 6; ++i)
                await b.wheel(spot.x, spot.y, -10, ['Control'], made + i * 5);
            const end = held.zoom * Math.exp(0.6);
            await b.wait(async () => {
                const p = await page();
                return !p.transform && Math.abs(p.zoom - end) < end * 0.001;
            });
            await ready();
            const ended = off(await page());
            console.log(`MEASURES ${browser} held up ${JSON.stringify({ slipped, ended })}`);
            assert(
                Math.abs(ended.x) <= 1 && Math.abs(ended.y) <= 1,
                `the pinch ends on its point (${JSON.stringify({ slipped, ended })})`,
            );
        }

        stage = 'a click after the zoom lands on its character';
        g = await glyphs();
        await b.clicks(g[7].x, g[7].y, { count: 2 });
        await b.type('#');
        await b
            .wait(async () => (await text()).includes('First # here.'))
            .catch(async (cause) => {
                throw Error(`the text reads: ${(await text()).slice(150, 260)}`, { cause });
            });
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

        stage = 'Ctrl++ and Ctrl+- step the zoom about the caret, from the keypad too';
        const shownAt = (scale) =>
            b.wait(async () => {
                const p = await page();
                return !p.transform && Math.abs(p.zoom - scale) < 0.001;
            });
        await zoomTo(1);
        await shownAt(1);
        await ready();
        await b.evaluate(`document.querySelector(${frame}).contentWindow.scrollTo(0, 0)`);
        g = await glyphs();
        await b.clicks(g[12].x, g[12].y, { count: 1 });
        await b.wait(async () => !!(await caretBox()).caret);
        await ready();
        for (const [key, scale] of [
            ['NumpadAdd', 1.25],
            ['-', 1],
            ['NumpadAdd', 1.25],
            ['NumpadSubtract', 1],
        ]) {
            const was = (await caretBox()).line;
            await b.key(key, ['Control']);
            await shownAt(scale);
            await ready();
            const now = (await caretBox()).line;
            assert(
                Math.abs(now.x - was.x) <= 1 && Math.abs(now.top - was.top) <= 1,
                `Ctrl+${key} to ${scale}: the caret keeps its place (${JSON.stringify({ was, now })})`,
            );
        }
        assert.deepEqual(await chrome(), interfaceBefore, 'the interface keeps its size');

        stage = 'Ctrl+= at the caret is Subscript';
        const written = await text();
        await b.key('=', ['Control']);
        await b.type('2');
        await b.wait(async () => (await text()).includes('_{2}'));
        await ready();
        assert.equal((await page()).zoom, 1, 'Subscript, not a zoom');
        await b.key('z', ['Control']);
        await b.wait(async () => (await text()) === written);
        await ready();

        stage = "with no caret Ctrl+= zooms in, the topmost page's top edge in sight kept there";
        await b.key('Escape');
        await b.wait(async () => !(await caretBox()).caret);
        // The frame's viewport and each page's box in it.
        const view = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame});return{x:f.getBoundingClientRect().x,y:f.getBoundingClientRect().y,width:f.clientWidth,height:f.clientHeight,pages:[...f.contentDocument.querySelectorAll('#document svg.page')].map(s=>{const r=s.getBoundingClientRect();return{left:r.left,top:r.top,width:r.width,height:r.height}})}})()`,
            );
        const scrollBy = (x, y) =>
            b.evaluate(`document.querySelector(${frame}).contentWindow.scrollBy(${x}, ${y})`);
        // The second page's top a sixth of the way down, the third's in sight below it.
        const unscrolled = await view();
        await scrollBy(0, unscrolled.pages[1].top - unscrolled.height / 6);
        const edges = await view();
        assert(edges.pages[0].top < -1, "the first page's top edge is out of sight");
        assert(edges.pages[2].top < edges.height, "the third page's top edge is in sight too");
        await b.key('=', ['Control']);
        await shownAt(1.25);
        await ready();
        const edged = await view();
        assert(
            Math.abs(edged.pages[1].top - edges.pages[1].top) <= 1,
            `the second page's top edge keeps its place (${edges.pages[1].top}, ${edged.pages[1].top})`,
        );

        stage = "with no page's top edge in sight a zoom keeps the view's middle";
        await chooseValue(b, hook('view.zoom'), '2');
        await shownAt(2);
        await ready();
        // A sixth of the view into the second page, about its middle across: its foot and the
        // third's top below the view, and room to keep the middle either way.
        const doubled = await view();
        const second = doubled.pages[1];
        await scrollBy(
            second.left + second.width / 2 - doubled.width / 2,
            second.top + doubled.height / 6,
        );
        const into = await view();
        assert(
            into.pages.every((p) => p.top < -1 || p.top >= into.height),
            `no top edge is in sight (${JSON.stringify(into.pages.map((p) => p.top))})`,
        );
        // The second page's point at the middle of the frame's viewport, as a share of the page.
        const middle = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame}),r=f.contentDocument.querySelectorAll('#document svg.page')[1].getBoundingClientRect();return{x:(f.clientWidth/2-r.left)/r.width,y:(f.clientHeight/2-r.top)/r.height,width:r.width,height:r.height}})()`,
            );
        const centre = await middle();
        await b.key('-', ['Control']);
        await shownAt(1.5);
        await ready();
        const kept = await middle();
        assert(
            Math.abs((kept.x - centre.x) * kept.width) <= 1 &&
                Math.abs((kept.y - centre.y) * kept.height) <= 1,
            `the view's middle keeps its place (${JSON.stringify({ centre, kept })})`,
        );
        await b.key('-', ['Control']);
        await shownAt(1.25);
        await ready();

        stage = "a field takes the zoom keys, the document's name too; the View menu names them";
        await b.evaluate(`document.querySelector(${jsHook('view.zoom')}).focus()`);
        await b.key('-', ['Control']);
        await shownAt(1);
        const name = `document.querySelector(${jsHook('file.name')})`;
        const named = await b.evaluate(`${name}.value`);
        await b.evaluate(`${name}.focus()`);
        await b.key('NumpadAdd', ['Control']);
        await shownAt(1.25);
        assert.equal(await b.evaluate(`${name}.value`), named, 'the name is as it was');
        await b.key('-', ['Control']);
        await shownAt(1);
        await b.key('Escape');
        await b.clickElement(hook('menu.view'));
        const shortcuts = await b.evaluate(
            `['menu.zoom-in','menu.zoom-out'].map((h)=>document.querySelector('[data-test="'+h+'"] .kit-menu__shortcut')?.textContent)`,
        );
        assert.deepEqual(shortcuts, ['Ctrl++', 'Ctrl+-'], 'the View menu names the keys');
        await b.key('Escape');
        assert.deepEqual(await chrome(), interfaceBefore, 'the interface keeps its size');

        stage = 'a phone opens a page of one line, with no caret in sight';
        // A phone's touch screen from the start, where the page shows the caret Open places but
        // the keyboard stays down and the view is not the page's.
        if (!b.firefox) {
            await b.call('Emulation.setTouchEmulationEnabled', {
                enabled: true,
                maxTouchPoints: 5,
            });
            await b.call('Emulation.setDeviceMetricsOverride', {
                width: 390,
                height: 800,
                deviceScaleFactor: 1,
                mobile: true,
            });
        } else await b.viewport(390, 800);
        await b.navigate(app.url, { acceptBeforeUnload: true });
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
        await b.evaluate('window.confirm=()=>true');
        const oneLineFile = path.join(b.downloadDir, 'one-line.litryn');
        await fs.writeFile(oneLineFile, oneLine);
        await b.files(hook('file.open-input'), [oneLineFile]);
        await b.wait(async () => (await text()) === oneLine);
        await ready();
        // Firefox emulates no touch screen: there Open gives the page the caret and the keyboard,
        // and Escape leaves it with no caret.
        if (b.firefox) {
            await b.wait(async () => !!(await caretBox()).line);
            await b.key('Escape');
            await b.wait(async () => !(await caretBox()).line);
        }
        await pause(300);
        // The line stands in the frame's viewport: each glyph's height whole, and its start.
        const lineShown = async (label) => {
            const v = await view();
            const g = await glyphs();
            const down = g.every((p) => p.y >= v.y && p.y <= v.y + v.height);
            const across = g[0].x >= v.x && g[0].x <= v.x + v.width;
            assert(
                g.length > 1 && down && across,
                `${label}: the line stays in the window (${JSON.stringify({ v: { ...v, pages: v.pages[0] }, g: [g[0], g.at(-1)] })})`,
            );
            return v.pages[0];
        };
        const fitted = await lineShown('at Fit Page');
        // The page's top edge where it was, its left end in sight.
        const edgeKept = (box, label) =>
            assert(
                Math.abs(box.top - fitted.top) <= 1 && box.left >= -1,
                `${label}: the page's top edge keeps its place (${JSON.stringify({ fitted, box })})`,
            );

        stage = 'on a phone 100% keeps the one line in the window';
        await chooseValue(b, hook('view.zoom'), '1');
        await shownAt(1);
        await ready();
        edgeKept(await lineShown('at 100%'), 'at 100%');

        stage = 'on a phone Fit width keeps the one line in the window';
        await chooseValue(b, hook('view.zoom'), 'width');
        await b.wait(async () => {
            const p = await page();
            return !p.transform && Math.abs(p.width - ((await view()).width - 48)) < 1;
        });
        await ready();
        edgeKept(await lineShown('at Fit width'), 'at Fit width');

        stage = 'on a phone the zoom steps from Fit Page keep the one line in the window';
        await b.key('0', ['Control']);
        await b.wait(async () => {
            const p = await page();
            return !p.transform && p.zoom < 0.5;
        });
        await ready();
        for (const scale of [0.5, 0.75, 1, 1.25, 1.5, 2]) {
            await b.key('NumpadAdd', ['Control']);
            await shownAt(scale);
            await ready();
            edgeKept(await lineShown(`at ${scale * 100}%`), `at ${scale * 100}%`);
        }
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
