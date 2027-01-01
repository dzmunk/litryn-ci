// A selection's highlight on the page (EDITOR_APP "Selection by unit"): one rectangle for each run
// of a selected line, never one a character, over pages as Shift+PageDown extends it; and on lines
// that mix directions (Hebrew inside an English paragraph, English inside a Hebrew one), whatever
// part of the line a selection covers as Shift and the arrows move its end across the direction
// changes, exactly its letters are highlighted. Letters side by side on the page but not in the
// text keep the gap between them: the oracle is each letter's place in the text, from the line's
// characters in their visual order, against the glyphs' ink on the page.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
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
// Each mixed line: its text, and its letters left to right on the page, by their index in it
// (spaces paint no ink). The English line keeps its Hebrew word right to left; the Hebrew line,
// right to left, keeps its English word left to right.
const MIXED = [
    {
        text: 'Harbour נמל in Hebrew.',
        rtl: false,
        visual: [0, 1, 2, 3, 4, 5, 6, 10, 9, 8, 12, 13, 15, 16, 17, 18, 19, 20, 21],
    },
    {
        text: 'שלום Ferry טוב',
        rtl: true,
        visual: [13, 12, 11, 5, 6, 7, 8, 9, 3, 2, 1, 0],
    },
];
const paragraphs = Array.from({ length: 60 }, (_, i) => `Paragraph ${i + 1} holds a line.`);
const source = String.raw`\document(width: 6in, height: 4in, margin: 0.5in, font-size: 14pt, hyphenate: false)
\style(rtl, direction: rtl)
\paginate(story){${MIXED[0].text}

\block(rtl){${MIXED[1].text}}

${paragraphs.join('\n\n')}}
`;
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
        // The selection's ends in the text, the caret line's band, the highlight's rectangles and
        // the inked glyphs, all in the page window's coordinates.
        const look = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,d=w.document,p=w.litrynPreview,st=p.selectionState(),svgs=d.querySelectorAll('svg.page'),c=d.querySelector('[data-native-edit=caret]')?.getBoundingClientRect();const box=(r)=>[r.left,r.top,r.right,r.bottom];return{places:st.places,collapsed:st.nativeSelection?.collapsed??null,band:c?[c.top,c.bottom]:null,rects:[...d.querySelectorAll('rect[data-native-edit=range]')].map(e=>box(e.getBoundingClientRect())),glyphs:w.litrynPreviewInstallation.glyphs(p.publication).filter(g=>g.ink).map(g=>{const m=svgs[g.page].getScreenCTM(),a=new w.DOMPoint(g.ink[0],g.ink[1]).matrixTransform(m),z=new w.DOMPoint(g.ink[2],g.ink[3]).matrixTransform(m);return{x:(a.x+z.x)/2,y:(a.y+z.y)/2}})}})()`,
            );
        // Highlight rectangles side by side on one line, touching: a line painted in pieces.
        const beside = (rects) =>
            rects.filter((a, i) =>
                rects.some(
                    (c, j) =>
                        j !== i &&
                        Math.abs(a[1] - c[1]) < 0.5 &&
                        Math.abs(a[3] - c[3]) < 0.5 &&
                        a[0] <= c[2] + 0.5 &&
                        a[2] >= c[0] - 0.5,
                ),
            );
        const key = async (name, modifiers = []) => {
            const before = JSON.stringify((await look()).places);
            await b.key(name, modifiers);
            await b.wait(async () => JSON.stringify((await look()).places) !== before);
            return look();
        };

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
        const file = path.join(b.downloadDir, 'selection-highlight.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await bytes()) === source);
        await ready();

        // The page's text lines from the top, as their glyphs' ink centres group.
        const lines = (glyphs) => {
            const rows = [];
            for (const g of [...glyphs].sort((a, z) => a.y - z.y)) {
                const row = rows.at(-1);
                if (row && g.y - row.at(-1).y < 15) row.push(g);
                else rows.push([g]);
            }
            return rows;
        };
        const clickLine = async (n) => {
            const [g] = lines((await look()).glyphs)[n];
            const at = await b.evaluate(
                `(()=>{const r=${frame}.getBoundingClientRect();return{x:r.x+${g.x},y:r.y+${g.y}}})()`,
            );
            await b.click(at.x, at.y);
        };
        // Where the caret stands now in the text: its paragraph and byte, as `logical` counts.
        const caretAt = async (target, logical) => {
            const { places, collapsed } = await look();
            return collapsed && places[1].target === target && places[1].logical === logical;
        };
        let gaps = 0,
            start = 0;
        for (const [n, line] of MIXED.entries()) {
            stage = `a selection across the ${line.rtl ? 'right-to-left' : 'left-to-right'} line`;
            // Each letter's byte offset in the line, and the line's in its story's text.
            const letters = [...line.text];
            const offsets = letters.map((_, i) => Buffer.byteLength(letters.slice(0, i).join('')));
            const end = start + Buffer.byteLength(line.text);
            await clickLine(n);
            await b.key('Home');
            await b.wait(() => caretAt(n, start));
            // Away from the line's start along the page to its end, then back from its end.
            const away = line.rtl ? 'ArrowLeft' : 'ArrowRight';
            const back = line.rtl ? 'ArrowRight' : 'ArrowLeft';
            const steps = [];
            const extend = async (arrow, to) => {
                for (let i = 0; i < 3 * letters.length; i++) {
                    const step = await key(arrow, ['Shift']);
                    steps.push(step);
                    if (step.places[1].logical === to) return;
                }
                assert.fail(`${stage}: Shift+${arrow} reaches the line's other end`);
            };
            await extend(away, end);
            await b.key('End');
            await b.wait(() => caretAt(n, end));
            await extend(back, start);
            for (const step of steps) {
                const [anchor, focus] = step.places;
                assert(anchor.target === n && focus.target === n, `${stage}: in its paragraph`);
                const low = Math.min(anchor.logical, focus.logical) - start,
                    high = Math.max(anchor.logical, focus.logical) - start;
                const [top, bottom] = step.band;
                const onLine = step.glyphs
                    .filter((g) => g.y > top && g.y < bottom)
                    .sort((a, z) => a.x - z.x);
                assert.equal(onLine.length, line.visual.length, `${stage}: every letter is inked`);
                const lit = step.rects.filter(
                    (r) => (r[1] + r[3]) / 2 > top && (r[1] + r[3]) / 2 < bottom,
                );
                const covered = onLine.map((g) =>
                    lit.some((r) => g.x > r[0] && g.x < r[2] && g.y > r[1] && g.y < r[3]),
                );
                const selected = line.visual.map((i) => offsets[i] >= low && offsets[i] < high);
                assert.deepEqual(
                    covered,
                    selected,
                    `${stage}: exactly the letters of bytes ${low} to ${high} are highlighted`,
                );
                assert.deepEqual(
                    beside(lit),
                    [],
                    `${stage}: bytes ${low} to ${high}, each run of the line one rectangle: ${JSON.stringify(lit)}`,
                );
                const from = selected.indexOf(true),
                    to = selected.lastIndexOf(true);
                if (from >= 0 && selected.slice(from, to).includes(false)) ++gaps;
            }
            start = end;
        }
        assert(gaps > 0, 'some selection covers letters apart on the page, a gap between them');
        console.log(`PASS mixed-direction lines: ${gaps} selections with a gap`);

        stage = 'Shift+PageDown over pages';
        // From the first plain paragraph, two views' worth: every line one rectangle.
        await clickLine(MIXED.length);
        await b.wait(async () => (await look()).places?.[1].target === MIXED.length);
        await key('PageDown', ['Shift']);
        const over = await key('PageDown', ['Shift']);
        assert(over.places[1].page > 0, `${stage}: the selection goes on to the next page`);
        assert(over.rects.length > 10, `${stage}: the selection is highlighted`);
        assert.deepEqual(beside(over.rects), [], `${stage}: each selected line is one rectangle`);
        assert.equal(await bytes(), source, 'selecting writes nothing');
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);
    });
} catch (error) {
    console.error(`stage: ${stage}`);
    throw error;
} finally {
    await app.close();
}
