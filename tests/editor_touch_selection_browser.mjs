// A finger on the page (EDITOR_APP "Touch selection"), in Chrome with touch and mobile emulation
// (`Input.dispatchTouchEvent`) and in Firefox (WebDriver BiDi touch pointer actions): a finger
// held on "harbour" selects the word, with a handle at each end and the selection's menu; the end
// handle dragged two characters back selects "harbo" inside the word, and text typed replaces it;
// held on "wall", the start handle dragged one character on selects "all", and Backspace deletes
// it; a tap places the caret and takes the handles and the menu away; a finger moved scrolls and
// selects nothing; held on "stands", the menu's Cut removes it.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { chooseValue, pause, withEditorBrowser } from './editor_browser_driver.mjs';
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
const source = String.raw`\style(basic,font-family:"Tinos",font-size:14pt,language:"en-us")
\document(style:basic)
\paginate(text,width:8in,height:20in){
The harbour wall stands.
}
`;
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = jsHook('preview.frame');
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const text = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${frame})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        if (!b.firefox) {
            await b.call('Emulation.setTouchEmulationEnabled', {
                enabled: true,
                maxTouchPoints: 5,
            });
            await b.call('Emulation.setDeviceMetricsOverride', {
                width: 1280,
                height: 900,
                deviceScaleFactor: 1,
                mobile: true,
            });
        } else await b.viewport(1280, 900);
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
        const file = path.join(b.downloadDir, 'touch.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await state()).document === '2');
        await ready();
        // At 100%, as a person reads on a tablet: a word's two handles stand apart. The zoom keeps
        // the middle of this tall page in view, so the page is scrolled up to its one line.
        await chooseValue(b, hook('view.zoom'), '1');
        await ready();
        await b.evaluate(`document.querySelector(${frame}).contentWindow.scrollTo(0,0)`);
        await pause(300);

        // The screen point of each inked glyph of the first page, in reading order: its middle.
        const glyphs = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame}),w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[0];const g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink),c=g.map(g=>({x:(g.ink[0]+g.ink[2])/2,y:(g.ink[1]+g.ink[3])/2,line:Math.round(g.matrix[5]*100)})).sort((a,b)=>a.line-b.line||a.x-b.x);const m=svg.getScreenCTM(),r=f.getBoundingClientRect();return c.map(p=>{const q=new w.DOMPoint(p.x,p.y).matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y}})})()`,
            );
        const line = async () => (await text()).split('\n')[3];
        const inFrame = (expression) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame}),w=f.contentWindow,d=w.document,r=f.getBoundingClientRect();${expression}})()`,
            );
        // Where the handles and the menu stand on the screen, the selection, and the scroll.
        const touchState = () =>
            inFrame(
                `const at=(id)=>{const e=typeof id==='string'?d.getElementById(id):id;if(!e||e.hidden)return null;const q=e.getBoundingClientRect();return{x:r.x+q.x+q.width/2,y:r.y+q.y+q.height/2}};const s=w.litrynPreview.observe().nativeSelection;return{anchor:at('litryn-handle-anchor'),focus:at('litryn-handle-focus'),menu:at('litryn-selection-menu'),cut:at(d.querySelector('#litryn-selection-menu [data-action=cut]')),collapsed:s?s.collapsed:null,scroll:w.scrollY,height:w.innerHeight,top:r.y}`,
            );
        const context = b.firefox
            ? (await b.call('browsingContext.getTree')).contexts[0].context
            : null;
        // A finger: down at the first point, held `hold` ms, through the others, held `last` ms
        // at the last, then lifted.
        const finger = async (points, hold = 0, last = 0) => {
            const [first, ...rest] = points.map((p) => ({
                x: Math.round(p.x),
                y: Math.round(p.y),
            }));
            if (b.firefox) {
                await b.call('input.performActions', {
                    context,
                    actions: [
                        {
                            type: 'pointer',
                            id: 'finger',
                            parameters: { pointerType: 'touch' },
                            actions: [
                                { type: 'pointerMove', ...first, duration: 0 },
                                { type: 'pointerDown', button: 0 },
                                ...(hold ? [{ type: 'pause', duration: hold }] : []),
                                ...rest.map((p) => ({ type: 'pointerMove', ...p, duration: 40 })),
                                ...(last ? [{ type: 'pause', duration: last }] : []),
                                { type: 'pointerUp', button: 0 },
                            ],
                        },
                    ],
                });
                await b.call('input.releaseActions', { context });
                return;
            }
            const touch = (type, p) =>
                b.call('Input.dispatchTouchEvent', {
                    type,
                    touchPoints: p ? [{ x: p.x, y: p.y, id: 1 }] : [],
                });
            await touch('touchStart', first);
            if (hold) await pause(hold);
            for (const p of rest) {
                await pause(40);
                await touch('touchMove', p);
            }
            if (last) await pause(last);
            await touch('touchEnd');
        };
        // From one point to another in steps.
        const path8 = (from, to) =>
            Array.from({ length: 9 }, (_, i) => ({
                x: from.x + ((to.x - from.x) * i) / 8,
                y: from.y + ((to.y - from.y) * i) / 8,
            }));
        const typeText = async (t) => {
            if (b.firefox) await b.type(t);
            else await b.call('Input.insertText', { text: t });
        };
        const between = (g, i) => (g[i - 1].x + g[i].x) / 2;
        // A finger held on a glyph: its word selected, both handles and the menu shown.
        const holdOn = async (at, what) => {
            stage = `a finger held on ${what}`;
            await finger([at], 800);
            let seen;
            await b.wait(async () => {
                seen = await touchState();
                return seen.anchor && seen.focus && seen.menu && seen.collapsed === false;
            });
            assert(seen.focus.x > seen.anchor.x, `the handles stand at ${what}'s two ends`);
            return seen;
        };

        // "The harbour wall stands.": The 0-2, harbour 3-9, wall 10-13, stands 14-19.
        let g = await glyphs();
        let seen = await holdOn(g[6], '"harbour"');
        stage = 'the end handle dragged two characters back, inside the word';
        // Between "o" (7) and "u" (8): "harbo" stays selected.
        await finger(path8(seen.focus, { x: between(g, 8), y: seen.focus.y }), 150);
        await b.wait(async () => {
            const s = await touchState();
            return s.focus && s.focus.x < seen.focus.x - 5 && s.menu;
        });
        stage = 'typing replaces "harbo"';
        await typeText('X');
        await b.wait(async () => (await line()) === 'The Xur wall stands.');
        await ready();
        assert.equal((await touchState()).anchor, null, 'typed over: no handles');

        // "The Xur wall stands.": Xur 3-5, wall 6-9, stands 10-15.
        g = await glyphs();
        seen = await holdOn(g[8], '"wall"');
        stage = 'the start handle dragged one character on';
        // Between "w" (6) and "a" (7): "all" stays selected.
        await finger(path8(seen.anchor, { x: between(g, 7), y: seen.anchor.y }), 150);
        await b.wait(async () => {
            const s = await touchState();
            return s.anchor && s.anchor.x > seen.anchor.x + 3 && s.menu;
        });
        stage = 'Backspace deletes "all"';
        await b.key('Backspace');
        await b.wait(async () => (await line()) === 'The Xur w stands.');
        await ready();

        stage = 'a tap places the caret and takes the handles away';
        g = await glyphs();
        seen = await holdOn(g[9], '"stands"');
        await finger([g[1]]);
        await b.wait(async () => {
            const s = await touchState();
            return !s.anchor && !s.focus && !s.menu && s.collapsed === true;
        });
        assert.equal(await line(), 'The Xur w stands.', 'a tap edits nothing');

        stage = 'a moving finger selects nothing';
        const before = await touchState();
        await finger(path8({ x: g[9].x, y: g[9].y + 300 }, { x: g[9].x, y: g[9].y + 100 }));
        await pause(700);
        const moved = await touchState();
        assert(!moved.anchor && !moved.menu && moved.collapsed === true, 'no selection');
        console.log(`a moving finger scrolled ${moved.scroll - before.scroll}px`);

        stage = "the menu's Cut";
        if (moved.scroll) {
            await inFrame('w.scrollTo(0,0);return 0');
            await pause(200);
        }
        g = await glyphs();
        seen = await holdOn(g[12], '"stands"');
        await finger([seen.cut]);
        await b.wait(async () => (await line()) === 'The Xur w .');
        await ready();

        stage = "a handle held at the window's edge scrolls";
        g = await glyphs();
        seen = await holdOn(g[1], '"The"');
        await finger(path8(seen.focus, { x: seen.focus.x, y: seen.top + seen.height - 6 }), 0, 800);
        const edge = await touchState();
        assert(
            edge.scroll > seen.scroll + 50,
            `the page scrolled (${seen.scroll} to ${edge.scroll})`,
        );
        assert.equal(edge.collapsed, false, 'the selection stays');
    });
    console.log(`PASS touch selection (${browser})`);
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
