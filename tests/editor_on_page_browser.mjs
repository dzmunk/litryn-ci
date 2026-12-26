// Objects stay on their page (EDITOR_APP "Objects stay on their page"), through real input only. With
// Select, a rectangle on an A6 page flicked past the page's right edge, then past its foot, stops
// each time with a quarter inch of it on the page and stays chosen, its place written, one Undo
// step each; the arrows toward those edges then take it no farther, and the arrow away from them
// moves it a sixty-fourth of an inch, to the hundredth. A rectangle standing free in the paginate's
// text flicked past the right edge stops the same way, its anchor kept. A text frame flicked past
// the right edge stops so too, and flicked again, its text now set past the page, goes no farther.
// An ellipse written forty inches across is named in Problems, whose Bring onto Page writes the
// least move that puts it whole on the page, one Undo step. Every step checks the exact source
// bytes.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { queriesQuiet, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';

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
const inText = '\\rectangle(anchor: free, x: 1in, y: 0.2in, width: 0.5in, height: 0.5in)';
const square = '\\rectangle(x: 1in, y: 1in, width: 1in, height: 1in)';
const lost = '\\ellipse(x: 40in, y: 1in, width: 1in, height: 1in)';
const note = '\\frame(note, x: 1in, y: 3in, width: 1in, height: 0.5in)';
const opened = `\\paginate(text, size: a6, margin: 12mm){Line 1\n\nLine 2 ${inText} two\n\nLine 3}\n\n\\page(size: a6){\n  ${square}\n  ${lost}\n  ${note}\n}\n\\story(notes, through: note){Set past the page}\n`;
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
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&!e.closest('[hidden]')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const title = () =>
            b.evaluate(
                `document.querySelector(${jsHook('properties.title')})?.textContent.trim() ?? ''`,
            );
        const said = () =>
            b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent`);
        // A point of page `n` (from 1), in inches from its corner, on screen once the page stands
        // still over two frames (an Undo may scroll it); the page scrolled to the middle first when
        // `centre`.
        const point = async (x, y, n, centre = false) => {
            let at = null;
            await b.wait(async () => {
                at = await b.evaluate(
                    `new Promise((done)=>{const s=${frame}.contentDocument.querySelectorAll('svg.page')[${n - 1}];if(${centre})s.scrollIntoView({block:'center',inline:'center'});const m=()=>{const p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=${frame}.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y}};const frame=(next)=>{let ran=false;const go=()=>{if(!ran){ran=true;next()}};requestAnimationFrame(go);setTimeout(go,100)};const a=m();frame(()=>frame(()=>{const c=m();done(a.x===c.x&&a.y===c.y?c:null)}))})`,
                );
                return at !== null;
            });
            return at;
        };
        // The page frame's edge, a few pixels in: `right` across or `bottom` down, on screen.
        const edge = (side) => b.evaluate(`${frame}.getBoundingClientRect().${side} - 4`);
        // Once the source is `expected`, the page shows it and nothing was refused.
        const landed = async (expected) => {
            await b
                .wait(async () => (await bytes()) === expected)
                .catch(async (error) => {
                    console.error(JSON.stringify({ source: await bytes(), said: await said() }));
                    throw error;
                });
            await ready();
            await queriesQuiet(b);
            assert.equal(await bytes(), expected, stage);
            assert.equal(await said(), '', `${stage}: nothing refused`);
        };
        // One Undo takes back the change alone: the source is `before`, and what it put back is
        // chosen and in view, so that the next press falls where it is aimed.
        const undoOnce = async (before) => {
            const at = (await state()).cursor;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).cursor === at - 1);
            await ready();
            await queriesQuiet(b);
            assert.equal(await bytes(), before, `${stage}: one Undo takes back the change alone`);
        };
        const redo = async (after) => {
            await click(hook('edit.redo'));
            await landed(after);
        };

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate('window.confirm=()=>true');
        const file = path.join(b.downloadDir, 'on-page.litryn');
        await fs.writeFile(file, opened);
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await bytes()) === opened);
        await ready();
        await click(hook('view.workspace-design'));
        await click(hook('tool.select'));
        // At 50%, chosen in the status bar's zoom, the page frame reaches well past the page's edges.
        await b.evaluate(`document.querySelector(${jsHook('view.zoom')}).focus()`);
        await b.key('Home');
        for (let i = 0; i < 3; i++) await b.key('ArrowDown');
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('view.zoom')}).value==="0.5"`),
        );
        await ready();
        await queriesQuiet(b);

        stage = 'a rectangle on the page flicked past its right edge';
        // Its middle, then the page frame's right edge level with it: three inches and more away.
        const middle = await point(1.5, 1.5, 2, true);
        const right = { x: await edge('right'), y: middle.y };
        const inch = (await point(2.5, 1.5, 2)).x - middle.x;
        assert((right.x - middle.x) / inch > 3, `${stage}: the frame reaches past the page`);
        await b.drag(middle, right);
        // A6 is 105mm wide: a quarter inch of it stays, to the nearest hundredth of the inches its
        // call writes.
        const flicked = opened.replace(
            square,
            '\\rectangle(x: 3.88in, y: 1in, width: 1in, height: 1in)',
        );
        await landed(flicked);
        assert.equal(await title(), 'Rectangle', `${stage}: it stays chosen`);
        await undoOnce(opened);
        await redo(flicked);

        stage = 'the rectangle flicked past the foot of the page';
        // What is still on the page, pressed: a little more than a quarter inch across.
        const held = await point(4.05, 1.5, 2);
        const foot = { x: held.x, y: await edge('bottom') };
        assert((foot.y - held.y) / inch > 4.6, `${stage}: the frame reaches past the page`);
        await b.drag(held, foot);
        const dropped = flicked.replace('y: 1in, width: 1in', 'y: 5.58in, width: 1in');
        await landed(dropped);
        assert.equal(await title(), 'Rectangle', `${stage}: it stays chosen`);
        await undoOnce(flicked);
        await redo(dropped);

        stage = 'arrows at the edges';
        // A real click on what is on the page of it, once the page stands still.
        await b.clickAt(
            `(first)=>{const f=${frame},s=f.contentDocument.querySelectorAll('svg.page')[1];if(first)s.scrollIntoView({block:'center',inline:'center'});const p=s.createSVGPoint();p.x=4.05;p.y=5.7;const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y,within:f}}`,
        );
        await b.wait(async () => (await title()) === 'Rectangle');
        // Toward the edges nothing; away from the right one a sixty-fourth, after them.
        await b.key('ArrowRight', ['Shift']);
        await b.key('ArrowDown');
        await b.key('ArrowLeft');
        const nudged = dropped.replace('x: 3.88in', 'x: 3.86in');
        await landed(nudged);
        await undoOnce(dropped);

        stage = 'a rectangle standing free in text flicked past the right edge';
        const free = `[data-publishing-free="text 0"] rect`;
        const box = await b.evaluate(
            `(()=>{const f=${frame},e=f.contentDocument.querySelector(${JSON.stringify(free)});e.scrollIntoView({block:'center',inline:'center'});const r=e.getBoundingClientRect(),o=f.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
        );
        await b.drag(box, { x: await edge('right'), y: box.y });
        // Along its own line it keeps its anchor; a quarter inch of it stays on the page.
        const moved = dropped.replace(inText, inText.replace('x: 1in', 'x: 3.41in'));
        await landed(moved);
        await undoOnce(dropped);

        stage = 'a text frame flicked past the right edge, then again';
        const framed = await point(1.5, 3.25, 2, true);
        await b.drag(framed, { x: await edge('right'), y: framed.y });
        const edged = dropped.replace(note, note.replace('x: 1in', 'x: 3.88in'));
        await landed(edged);
        // Its text now stands past the page, which the page's paint shows beside it.
        const shown = await b.evaluate(
            `${frame}.contentDocument.querySelectorAll('svg.page')[1].viewBox.baseVal.width`,
        );
        assert(shown > 4.5, `${stage}: the page's paint shows the text past it (${shown}in)`);
        const again = await point(4.05, 3.25, 2);
        await b.drag(again, { x: await edge('right'), y: again.y });
        await ready();
        await queriesQuiet(b);
        assert.equal(await bytes(), edged, `${stage}: no farther`);
        assert.equal(await said(), '', `${stage}: nothing refused`);
        await undoOnce(dropped);

        stage = 'Bring onto Page';
        await click(hook('problems.toggle'));
        const onto = hookKey('problems.fix', 'onto-page');
        await b.wait(() => b.evaluate(`!!document.querySelector(${JSON.stringify(onto)})`));
        await b.clickElement(onto);
        // Its right edge at 4.13in, the last hundredth of an inch inside the page's.
        const back = dropped.replace(lost, lost.replace('x: 40in', 'x: 3.13in'));
        await landed(back);
        await undoOnce(dropped);
    });
    console.log(
        `PASS objects stay on their page (${browser}): a rectangle flicked past the right edge and the foot kept a quarter inch on the page, arrows no farther, one in text the same, Bring onto Page brought a lost ellipse back, one Undo each`,
    );
} catch (error) {
    console.error(`stage: ${stage}`);
    throw error;
} finally {
    await app.close();
}
