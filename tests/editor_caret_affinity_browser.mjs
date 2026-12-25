// The caret at a line break inside a word (EDITOR_APP "The caret"), on the Balanced columns
// example, where "auction" in its "In brief" frame is hyphenated "auc-" | "tion": the place
// between "c" and "t" is one position with two places on the page. Right onto it stands at the next line's start, before
// "t", where typing appears; Left from "t" stands there too and the next Left leaves it; End on
// the first line stands after "auc-", Home on the second before "t"; Shift+Right extends to the
// next line's start; a click takes the line clicked. Typed after each, the character lands between
// "c" and "t" and the caret is drawn right after it. Backspace before "t" deletes the "c", the caret
// moving with it, so a "c" typed there gives the example back.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { openSourcePane, sourceTextPoint, withEditorBrowser } from './editor_browser_driver.mjs';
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
const example = await fs.readFile('examples/column-balance.litryn', 'utf8');
const word = 'auction takes an hour';
assert(example.includes(`The ${word}`));
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const bytes = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=${frame}?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        const until = async (expected) => {
            try {
                await b.wait(async () => (await bytes()) === expected);
            } catch (error) {
                const have = await bytes();
                const at = have.indexOf('The auc');
                throw Error(
                    `${stage}: ${error.message}: have ${JSON.stringify(have.slice(at, at + 30))}`,
                );
            }
            await ready();
        };
        // The page's selection, its focus's place in the text (the same in any publication of it,
        // where a stop's number is not: pages made exact since number the stops apart) and the
        // caret line drawn over the page: its top end, in the page's document coordinates, and its
        // height; once the drawn caret stands where the engine's caret line is.
        const read = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,d=f.contentDocument,s=w.litrynPreview.selectionState().nativeSelection,c=d.querySelector('[data-native-edit=caret]'),m=c?.getScreenCTM(),ends=m&&[[c.x1,c.y1],[c.x2,c.y2]].map(([x,y])=>new w.DOMPoint(x.baseVal.value,y.baseVal.value).matrixTransform(m)).sort((a,b)=>a.y-b.y),drawn=w.litrynCaret.state();return{collapsed:s?.collapsed??null,focus:s?.focus??null,place:(([,f]=[])=>f?[f.target,f.page,f.logical,f.after].join(':'):null)(w.litrynPreview.selectionState().places??[]),x:ends?Math.round((ends[0].x+w.scrollX)*4)/4:null,y:ends?Math.round((ends[0].y+w.scrollY)*4)/4:null,h:ends?ends[1].y-ends[0].y:null,drawn:drawn?{x:Math.round(drawn.x*4)/4,y:Math.round(drawn.y*4)/4}:null}})()`,
            );
        const caret = async (what) => {
            let c = null;
            try {
                await b.wait(async () => {
                    c = await read();
                    return c.x !== null && c.drawn?.x === c.x && c.drawn?.y === c.y;
                });
            } catch {
                assert.fail(
                    `${stage}: ${what}: the caret is drawn where it stands: ${JSON.stringify(c)}`,
                );
            }
            return c;
        };
        const sameLine = (a, c) => Math.abs(a.y - c.y) < 1;
        const samePlace = (a, c) => sameLine(a, c) && Math.abs(a.x - c.x) < 1;
        const key = async (name, modifiers = []) => {
            const before = await read();
            await b.key(name, modifiers);
            await b.wait(async () => (await read()).place !== before.place);
            return caret(`${modifiers.join('+')}${modifiers.length ? '+' : ''}${name}`);
        };
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
        // The caret before "auction", placed in Source and shown on the page.
        // Placed again (`at`, the first placing), the caret stands there, not where Undo left it.
        const place = async (at = null) => {
            const prior = (await read()).place;
            // Source draws only the lines near its view: the frame's text is near the file's end.
            await b.evaluate(`document.querySelector('.cm-scroller').scrollTop=1e9`);
            await b.wait(() => b.evaluate(`(${sourceTextPoint(word)})(false)!==null`));
            await b.clickAt(sourceTextPoint(word));
            await b.reveal(hook('selection.reveal-document'));
            await b.clickElement(hook('selection.reveal-document'), { y: 10 });
            let c = null;
            try {
                await b.wait(async () => {
                    c = await read();
                    return (
                        c.collapsed === true &&
                        (at ? c.place === at.place : c.place !== null && c.place !== prior)
                    );
                });
            } catch {
                assert.fail(`${stage}: the caret is shown before "auction": ${JSON.stringify(c)}`);
            }
            return caret('shown on the page');
        };
        // The outlines painted now, and the boxes, in the page's document coordinates, of the
        // glyphs painted with an outline not among `known`.
        const outlines = () =>
            b.evaluate(
                `(()=>{const w=${frame}.contentWindow;return[...new Set(w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).map(g=>g.outline))]})()`,
            );
        const added = (known) =>
            b.evaluate(
                `(()=>{const w=${frame}.contentWindow,svgs=w.document.querySelectorAll('svg.page'),known=new Set(${JSON.stringify(known)});return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.ink&&!known.has(g.outline)).map(g=>{const m=svgs[g.page].getScreenCTM(),a=new w.DOMPoint(g.ink[0],g.ink[1]).matrixTransform(m),z=new w.DOMPoint(g.ink[2],g.ink[3]).matrixTransform(m);return{left:a.x+w.scrollX,right:z.x+w.scrollX,top:Math.min(a.y,z.y)+w.scrollY,bottom:Math.max(a.y,z.y)+w.scrollY}})})()`,
            );
        // Type "X" (a letter the example lacks) at the caret: it lands between "c" and "t" in the
        // source, and the caret is drawn right after it, wherever the balanced columns set the
        // line; Undo restores the example.
        const typed = async (what) => {
            const before = await bytes();
            const known = await outlines();
            await b.type('X');
            await until(example.replace(`The ${word}`, 'The aucXtion takes an hour'));
            const c = await caret(`${what}: after typing`);
            const x = await added(known);
            assert(
                x.some(
                    (g) =>
                        g.right <= c.x + 0.5 &&
                        c.x - g.right < 3 &&
                        g.bottom > c.y &&
                        g.top < c.y + c.h,
                ),
                `${stage}: ${what}: the caret is drawn right after the typed X: ${JSON.stringify({ c, x })}`,
            );
            await b.key('z', [ctrl]);
            await until(before);
        };
        // The page's point at a caret place, `dx` along its line, in the editor's coordinates.
        const point = (c, dx) =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,r=f.getBoundingClientRect();return{x:r.x+${c.x}-w.scrollX+${dx},y:r.y+${c.y}-w.scrollY+${c.h / 2}}})()`,
            );

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(`!!${frame}?.contentWindow?.litrynPreview`);
            } catch {
                return false;
            }
        });
        await ready();
        const file = path.join(b.downloadDir, 'column-balance.litryn');
        await fs.writeFile(file, example);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until(example);
        await openSourcePane(b);
        await ready();

        stage = 'Right across the break';
        const start = await place();
        await key('ArrowRight');
        const inside = await key('ArrowRight'); // Between "u" and "c".
        assert(sameLine(start, inside), `${stage}: "au" stands on one line`);
        const downstream = await key('ArrowRight');
        assert(
            !sameLine(inside, downstream),
            `${stage}: the example breaks "auction" after "auc" and Right goes to the next line's start: ${JSON.stringify({ inside, downstream })}`,
        );
        const t = await key('ArrowRight');
        assert(sameLine(downstream, t) && t.x > downstream.x, `${stage}: then along that line`);
        console.log(`PASS ${stage}`);

        stage = 'Left back across the break';
        assert(samePlace(await key('ArrowLeft'), downstream), `${stage}: Left stands before "t"`);
        assert(
            samePlace(await key('ArrowLeft'), inside),
            `${stage}: the next Left leaves the break`,
        );
        assert(samePlace(await key('ArrowRight'), downstream), `${stage}: Right again before "t"`);
        await typed('Right onto the break');
        console.log(`PASS ${stage}`);

        stage = 'End on the first line and Home on the second';
        await place(start);
        const upstream = await key('End');
        assert(
            sameLine(start, upstream) && upstream.x > inside.x,
            `${stage}: End stands after "auc-": ${JSON.stringify({ inside, upstream })}`,
        );
        await typed('End');
        await place(start);
        for (let i = 0; i < 5; ++i) await key('ArrowRight');
        assert(samePlace(await key('Home'), downstream), `${stage}: Home stands before "t"`);
        await typed('Home');
        console.log(`PASS ${stage}`);

        stage = 'Shift+Right onto the break';
        await place(start);
        await key('ArrowRight');
        await key('ArrowRight');
        const extended = await key('ArrowRight', ['Shift']);
        assert(
            extended.collapsed === false && samePlace(extended, downstream),
            `${stage}: the selection's end stands before "t": ${JSON.stringify(extended)}`,
        );
        console.log(`PASS ${stage}`);

        stage = 'a click takes the line clicked';
        const before = await point(downstream, 1);
        await b.click(before.x, before.y);
        await b.wait(async () => (await read()).collapsed === true);
        assert(samePlace(await caret('a click before "t"'), downstream), `${stage}: before "t"`);
        const after = await point(upstream, -1);
        await b.click(after.x, after.y);
        await b.wait(async () => (await read()).collapsed === true);
        const clicked = await caret('a click after "auc-"');
        assert(samePlace(clicked, upstream), `${stage}: after "auc-": ${JSON.stringify(clicked)}`);
        await typed('a click after "auc-"');
        console.log(`PASS ${stage}`);
        stage = 'Backspace at the next line start';
        // Before "t" of "tion", Backspace deletes the "c" before the break, and the caret moves
        // with it: typing "c" there gives the example back.
        await place(start);
        for (let i = 0; i < 3; ++i) await key('ArrowRight');
        await b.key('Backspace');
        const cut = example.replace(`The ${word}`, 'The aution takes an hour');
        await until(cut);
        await ready();
        await b.type('c');
        await until(example);
        await b.key('z', [ctrl]);
        await until(cut);
        await b.key('z', [ctrl]);
        await until(example);
        console.log(`PASS ${stage}`);
        console.log(
            `PASS at "auc-" | "tion" the caret stands where typing appears: Right, Left, End, Home, Shift+Right, clicks and Backspace (${route}, ${browser})`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
