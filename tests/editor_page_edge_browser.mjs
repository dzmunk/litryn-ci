// What stands off a page (EDITOR_APP "Rulers and the page edge"), at 100%. With the Text tool a
// page is cut at its bleed box, as it prints; with Select objects what stands off it stays in view,
// weaker under a veil of the pasteboard's colour, the grips of a chosen object over it at full
// strength. In Design the rulers lie over the top and left of the view with every tool, 0 at the
// corner of the chosen object's page, else of the page most in view, moved by a scroll and left by
// a change of tool without being drawn again. Turned off (View › Rulers), and in Write and Review,
// the page's own pixels reach the pane's edges, and nothing on the pages moves by it; each
// workspace keeps its own choice.
// Nothing clips a page, and its shadow stands as it does with both tools. The first page, 5 by 4
// inches with a quarter inch of bleed, holds a rust rectangle half off its left edge; the second,
// with none, a smaller one; two blank pages make the view scroll. Colours are read from the shots
// themselves: the rectangle's on its page, the pasteboard's far from the pages, the paper's on the
// second page. argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    awaitPublication,
    chooseValue,
    queriesQuiet,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { decodePng } from './png_pixels.mjs';

// The rulers along the top and the left of the view.
const STRIPS = { top: jsHook('canvas.ruler-top'), left: jsHook('canvas.ruler-left') };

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
const source = `\\let(rust: (r: 180, g: 80, b: 40))
\\page(edge, width: 5in, height: 4in, bleed: 0.25in){
  \\rectangle(x: -1in, y: 1in, width: 2in, height: 1in, fill: rust)
}
\\page(plain, width: 5in, height: 4in){
  \\rectangle(x: -0.5in, y: 2in, width: 1in, height: 0.5in, fill: rust)
}
\\page(blank1, width: 5in, height: 4in){}
\\page(blank2, width: 5in, height: 4in){}
`;
// How much of what stands off a page the veil hides (page_edge.ts `VEIL`).
const VEIL = 0.6;
// Points in a page's inches: on the first page's rectangle past the bleed, in the bleed and on the
// page; on the second's past its paper and on it; its paper; its shadow, three pixels below it; and
// the pasteboard far left of a page.
const POINTS = {
    past: [-0.5, 1.5],
    bleed: [-0.125, 1.5],
    on: [0.5, 1.5],
    plainPast: [-0.3, 2.25],
    plainOn: [0.25, 2.25],
    paper: [2.5, 1],
    shadow: [2.5, 4 + 3 / 96],
    pasteboard: [-1.5, 3.5],
};
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () => b.evaluate("(async()=> (await fetch('state')).json())()");
        const selecting = () =>
            b.evaluate(
                `document.querySelector(${jsHook('tool.select')})?.getAttribute('aria-pressed')==='true'`,
            );
        // The pane's box, the page frame's view in it, each page's inches in the window, its clip and
        // its bands' strengths, whether the rulers show and are drawn, and the chosen object's grip
        // at its top left corner.
        const read = () =>
            b.evaluate(
                `(()=>{const f=${frame},o=f.getBoundingClientRect(),d=f.contentDocument,x0=o.x+f.clientLeft,y0=o.y+f.clientTop;const rulers=[${STRIPS.top},${STRIPS.left}].map((s)=>document.querySelector(s));const grip=d.querySelector('[data-publishing-object][aria-pressed="true"] [data-grip="nw"]')?.getBoundingClientRect();const q=f.parentElement.getBoundingClientRect(),e=d.documentElement;return {pane:[q.x,q.y,q.right,q.bottom],view:[x0,y0,x0+e.clientWidth,y0+e.clientHeight],pages:[...d.querySelectorAll('svg.page')].map((p)=>{const m=p.getScreenCTM();return {x:x0+m.e,y:y0+m.f,inch:m.a,cut:getComputedStyle(p).clipPath,bands:[...p.querySelectorAll('rect[data-publishing-edge]')].map((e)=>e.getAttribute('fill-opacity'))}}),rulers:rulers.every((r)=>r&&!r.hidden),hidden:rulers.every((r)=>!r||r.hidden),drawn:rulers.every((r)=>!r||!r.querySelector('canvas')||r.querySelector('canvas').width>0),grip:grip?[x0+grip.x+grip.width/2,y0+grip.y+grip.height/2]:null,chosen:d.querySelector('[data-publishing-object][aria-pressed="true"]')?.closest('svg.page')===d.querySelectorAll('svg.page')[1]}})()`,
            );
        // The canvas as it stands once drawn: nothing asked of the session, and the same reading
        // two frames apart, `ready` true of it.
        const settled = async (ready) => {
            await awaitPublication(b);
            await queriesQuiet(b);
            let last = '',
                now = null;
            await b.wait(async () => {
                await b.evaluate(
                    `new Promise((r)=>${frame}.contentWindow.requestAnimationFrame(()=>requestAnimationFrame(r)))`,
                );
                now = await read();
                const same = JSON.stringify(now) === last;
                last = JSON.stringify(now);
                return same && ready(now);
            }, 400);
            return now;
        };
        const pixels = async (name) => {
            const file = path.join(b.downloadDir, `page-edge-${name}.png`);
            await b.screenshot(file);
            return decodePng(await fs.readFile(file));
        };
        // The window's pixels, read at the points of each page.
        const shoot = async (name, view) => {
            const shot = await pixels(name);
            return (page, point) => {
                const [x, y] = [
                    Math.round(view.pages[page].x + POINTS[point][0] * view.pages[page].inch),
                    Math.round(view.pages[page].y + POINTS[point][1] * view.pages[page].inch),
                ];
                assert(
                    x >= view.view[0] && x < view.view[2] && y >= view.view[1] && y < view.view[3],
                    `${stage}: ${point} on page ${page + 1} stands in the page frame's view`,
                );
                return [
                    ...shot.rgb.subarray((y * shot.width + x) * 3, (y * shot.width + x) * 3 + 3),
                ];
            };
        };
        // Whether every band round page `p` has `strength`.
        const banded = (p, strength) => p.bands.length > 0 && p.bands.every((o) => o === strength);
        const like = (got, want, tolerance, what) =>
            assert(
                got.every((v, k) => Math.abs(v - want[k]) <= tolerance),
                `${stage}: ${what}: ${got} where ${want.map(Math.round)} is drawn`,
            );
        const mix = (a, b, k) => a.map((v, i) => v * (1 - k) + b[i] * k);
        // Whether the ruler along `side` has a tick across its whole depth at the window's `at`, to
        // a pixel, and none four pixels before it: zero, its label standing after it.
        const zeroAt = (side, at) =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${STRIPS[side]}),c=s.querySelector('canvas'),q=c.getBoundingClientRect(),k=c.width/q.width,g=c.getContext('2d'),top=${side === 'top'};const ink=(w)=>{const x=top?Math.round((w-q.x)*k):1,y=top?1:Math.round((w-q.y)*k);return g.getImageData(x,y,1,1).data[3]>0};return [-1,0,1].some((d)=>ink(${at}+d))&&!ink(${at}-4)})()`,
            );
        const ruler = (side) =>
            b.evaluate(
                `(()=>{const c=document.querySelector(${STRIPS[side]}).querySelector('canvas');return {transform:c.style.transform,data:c.toDataURL()}})()`,
            );
        const rulers = async () => ({ top: await ruler('top'), left: await ruler('left') });
        // An item of the View menu, by its selector.
        const chooseView = async (item) => {
            await b.clickElement(hook('menu.view'));
            await b.clickElement(item);
        };
        // The second page's point in the middle of the view, in its inches.
        const middle = ({ view, pages: [, { x, y, inch }] }) => [
            ((view[0] + view[2]) / 2 - x) / inch,
            ((view[1] + view[3]) / 2 - y) / inch,
        ];
        // The second page's middle in the middle of the view.
        const centre = () =>
            b.evaluate(
                `(()=>{const w=${frame}.contentWindow,e=w.document.documentElement,p=w.document.querySelectorAll('svg.page')[1].getBoundingClientRect();w.scrollBy(p.left+p.width/2-e.clientWidth/2,p.top+p.height/2-e.clientHeight/2)})()`,
            );
        // The pointer off every page, where it shows nothing.
        const away = async (view) => {
            const page = view.pages[0];
            await b.move(page.x + POINTS.pasteboard[0] * page.inch, page.y + 0.5 * page.inch);
        };

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await b.evaluate('window.confirm=()=>true');
        stage = 'open';
        const file = path.join(b.downloadDir, 'page-edge.litryn');
        await fs.writeFile(file, source);
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await state()).projection === source, 4000);
        if (!(await state()).authorized) await b.clickElement(hook('scripts.trust'));
        await b.wait(async () => (await state()).authorized);
        await awaitPublication(b);
        if (await selecting()) await b.clickElement(hook('tool.text'));
        await chooseValue(b, hook('view.zoom'), '1');
        await b.evaluate(`${frame}.contentWindow.scrollTo(0,0)`);

        stage = 'the Text tool';
        let view = await settled((v) => v.pages.length === 4 && banded(v.pages[1], '1'));
        await away(view);
        view = await settled((v) => banded(v.pages[0], '1') && v.rulers && v.drawn);
        const writing = await rulers();
        assert(
            view.pages.every((p) => p.cut === 'none'),
            `${stage}: nothing clips a page`,
        );
        let at = await shoot('text', view);
        const [rust, pasteboard, paper] = [at(0, 'on'), at(0, 'pasteboard'), at(1, 'paper')];
        assert(
            Math.abs(rust[0] - pasteboard[0]) > 40,
            `${stage}: the rectangle ${rust} stands out from the pasteboard ${pasteboard}`,
        );
        like(at(0, 'past'), pasteboard, 3, 'past the bleed, the page is cut');
        like(at(0, 'bleed'), rust, 3, 'in the bleed, the rectangle as it prints');
        like(at(1, 'plainPast'), pasteboard, 3, 'past a page with no bleed, cut at its paper');
        like(at(1, 'plainOn'), rust, 3, 'on that page, the rectangle');
        const shadow = at(1, 'shadow');
        assert(
            shadow.every((v, k) => v <= pasteboard[k] - 4),
            `${stage}: below the page its shadow ${shadow}, darker than the pasteboard ${pasteboard}`,
        );

        stage = 'Select objects';
        await b.clickElement(hook('tool.select'));
        await b.wait(selecting);
        await away(view);
        view = await settled(
            (v) =>
                v.pages.slice(0, 2).every((p) => p.cut === 'none' && banded(p, String(VEIL))) &&
                v.rulers,
        );
        at = await shoot('select', view);
        const veiled = mix(rust, pasteboard, VEIL);
        like(at(0, 'past'), veiled, 6, 'past the bleed, the rectangle under the veil');
        like(at(0, 'bleed'), rust, 3, 'in the bleed, at full strength');
        like(at(0, 'on'), rust, 3, 'on the page, at full strength');
        like(at(1, 'plainPast'), veiled, 6, 'past a page with no bleed, under the veil');
        like(at(0, 'pasteboard'), pasteboard, 3, 'the pasteboard as it was');
        like(at(1, 'shadow'), shadow, 3, "the page's shadow as it was");
        stage = 'the rulers, nothing chosen';
        assert.deepEqual(await rulers(), writing, `${stage}: as they stood with the Text tool`);
        assert(
            await zeroAt('top', view.pages[0].x),
            `${stage}: 0 across at the first page's corner`,
        );
        assert(
            await zeroAt('left', view.pages[0].y),
            `${stage}: 0 down at the first page's corner`,
        );

        stage = "the second page's rectangle chosen";
        const plain = view.pages[1];
        await b.click(
            plain.x + POINTS.plainOn[0] * plain.inch,
            plain.y + POINTS.plainOn[1] * plain.inch,
        );
        await away(view);
        view = await settled((v) => v.chosen && !!v.grip);
        assert(await zeroAt('left', view.pages[1].y), `${stage}: 0 down at its page's corner`);
        assert(await zeroAt('top', view.pages[1].x), `${stage}: 0 across at its page's corner`);
        at = await shoot('chosen', view);
        // Its top left grip stands past the page, over the veil.
        const [gx, gy] = view.grip.map(Math.round);
        const page = view.pages[1];
        assert(gx < page.x, `${stage}: its top left grip stands off its page`);
        POINTS.grip = [(gx - page.x) / page.inch, (gy - page.y) / page.inch];
        like(at(1, 'grip'), paper, 3, 'its grip, white at full strength over the veil');

        stage = 'a scroll';
        const was = await rulers();
        await b.evaluate(`${frame}.contentWindow.scrollBy(0,40)`);
        const scrolled = await settled((v) => Math.abs(v.pages[1].y - (page.y - 40)) < 1);
        const now = await rulers();
        assert.notEqual(now.left.transform, was.left.transform, `${stage}: the left ruler moved`);
        assert.equal(now.left.data, was.left.data, `${stage}: and was not drawn again`);
        assert.equal(now.top.data, was.top.data, `${stage}: nor the top one`);
        assert(await zeroAt('left', scrolled.pages[1].y), `${stage}: 0 down follows the page`);

        stage = 'the Text tool again';
        await b.clickElement(hook('tool.text'));
        await away(scrolled);
        view = await settled((v) => banded(v.pages[0], '1') && v.rulers);
        at = await shoot('text-again', view);
        like(at(0, 'past'), pasteboard, 3, 'past the bleed, cut again');
        like(at(0, 'bleed'), rust, 3, 'in the bleed, the rectangle');

        // The second page wider and higher than the view, blank paper all over the view.
        stage = 'at 400%, the rulers turned off';
        await chooseValue(b, hook('view.zoom'), '4');
        await settled((v) => v.pages[1].inch === 384);
        await centre();
        const wide = await settled((v) => v.rulers && Math.abs(middle(v)[0] - 2.5) < 0.01);
        // Nothing on the pages moved: the second page stands at `from`'s place in the window.
        const still = (view, from, what) => {
            for (const side of ['x', 'y'])
                assert(
                    Math.abs(view.pages[1][side] - from.pages[1][side]) < 0.5,
                    `${stage}: ${what}: the page's ${side} at ${view.pages[1][side]}, before at ${from.pages[1][side]}`,
                );
        };
        // Up to the pane's top and left edges the window shows the page's paper.
        const reaches = async (name, { pane, view }) => {
            const shot = await pixels(name);
            const [x0, y0] = [Math.ceil(pane[0]), Math.ceil(pane[1])];
            const [x1, y1] = [Math.floor(view[2]), Math.floor(view[3])];
            const off = [];
            for (let y = y0; y < y1; y++)
                for (let x = x0; x < (y < y0 + 24 ? x1 : x0 + 24); x++) {
                    const k = (y * shot.width + x) * 3;
                    if ([0, 1, 2].some((c) => Math.abs(shot.rgb[k + c] - paper[c]) > 3))
                        off.push([x, y]);
                }
            assert.equal(
                off.length,
                0,
                `${stage}: the paper reaches the pane's edges: ${off.length} pixels do not show it, the first at ${off[0]}`,
            );
        };
        // The page point in the middle of the view stayed there, to a pixel, in a view as high.
        const sameMiddle = (view, from) => {
            const [now, was] = [middle(view), middle(from)];
            assert(
                now.every((at, i) => Math.abs(at - was[i]) * view.pages[1].inch < 1),
                `${stage}: the page point in the middle of the view: ${now}, before ${was}`,
            );
        };
        await chooseView(hook('view.rulers'));
        const bare = await settled((v) => v.hidden);
        still(bare, wide, 'turned off');
        await reaches('bare', bare);
        stage = 'Write, at 400%';
        await chooseView(hook('view.workspace-write'));
        const write = await settled(
            (v) => v.hidden && v.view[2] - v.view[0] > bare.view[2] - bare.view[0],
        );
        sameMiddle(write, bare);
        await reaches('write', write);
        stage = 'Review, at 400%';
        await chooseView(hook('view.workspace-review'));
        const review = await settled((v) => v.hidden && v.view[3] < bare.view[3]);
        still(review, bare, 'as in Design');
        await reaches('review', review);
        stage = 'Design again, the rulers turned on';
        await chooseView(hook('view.workspace-design'));
        still(await settled((v) => v.hidden && v.view[3] === bare.view[3]), bare, 'still off');
        await chooseView(hook('view.rulers'));
        still(await settled((v) => v.rulers && v.drawn), wide, 'turned on');
        // Turned off, as a page nearly as wide as the view stands clear of the left one.
        stage = 'Write and Design again, at Fit Width without the rulers';
        await chooseView(hook('view.rulers'));
        await chooseValue(b, hook('view.zoom'), 'width');
        await settled((v) => v.hidden && v.pages[1].inch < 384);
        await centre();
        const fitted = await settled((v) => Math.abs(middle(v)[1] - 2) < 0.01);
        await chooseView(hook('view.workspace-write'));
        const wider = await settled((v) => v.hidden && v.pages[1].inch > fitted.pages[1].inch);
        sameMiddle(wider, fitted);
        await chooseView(hook('view.workspace-design'));
        sameMiddle(await settled((v) => v.pages[1].inch === fitted.pages[1].inch), fitted);
        console.log(
            `PASS page edge (${browser}, ${route}): the Text tool cuts at the bleed; Select veils what stands off (${at(0, 'bleed')} on the page, ${veiled.map(Math.round)} past it), its grips at full strength; the rulers at the page's corner with both tools, moved by a scroll without drawing again, turned on and off with nothing moved`,
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
