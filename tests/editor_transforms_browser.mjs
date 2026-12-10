// Character transforms in the running editor, through visible UI and real input only. The
// Transforms example opens from the gallery; read-only geometry from the installed packet checks
// that the widened title's letters abut and its line is centred; Type › Edit Style… sets the
// condensed style's Horizontal scale to 70%, writing `horizontal-scale: 70%`, one Undo step, and the
// paragraph re-breaks; 0% is refused with Source unchanged; the leaning style's Slant is set to
// -8deg, one Undo step; a click on the right of a widened letter puts the caret after it, so typing
// there lands between the two letters. The Variable fonts example opens with its bundled variable
// face; Edit Style's Weight sets the heavy style to 620, one Undo step, and its letters draw
// narrower; 1200 is refused with Source unchanged; Dependencies lists the weights drawn, 620 and
// after Undo 850. Every step checks the exact source bytes.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    clickExample,
    closeEditStyle,
    openEditStyle,
    setStyleField,
    styleRefusal,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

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
const example = await fs.readFile('examples/transforms.litryn', 'utf8');
const condensed = '\\style(condensed, horizontal-scale: 82%)';
const leaningStyle = '\\style(leaning, slant: 12deg)';
assert(example.includes(condensed) && example.includes(leaningStyle));
const variable = await fs.readFile('examples/variable-fonts.litryn', 'utf8');
const heavy = '\\style(heavy, font-weight: 850)';
assert(variable.includes(heavy));
const directory = temporaryDirectory('litryn-transforms-');
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const preview = (expression) =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview${expression}`,
            );
        // Current pages for the current revision and a drained queue.
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
                ),
            );
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await source())}`,
                );
            }
            await ready();
            const now = await state();
            assert.equal(now.renderStatus, 0, now.diagnostic);
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // Read-only oracle over the installed publication's native packet: per paragraph (edit
        // target), its cells' lines, logical offsets (story-wide) and edges, in page units (a cell's
        // top and bottom are its line's). Geometry chooses where to click; it grants nothing.
        const layout = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;const page=n(p+8),left=q(p+48),right=q(p+64),top=q(p+56),bottom=q(p+72);c.push({target:n(p),page,line:n(p+16),start:n(p+32),left,right,top,bottom,at:point(page,left+(right-left)*0.1,(top+bottom)/2),end:point(page,left+(right-left)*0.85,(top+bottom)/2)});}return c;})()`,
            );
        // Each paragraph (edit target) in order: its cells and its distinct lines.
        const paragraphs = async () => {
            const cells = await layout(),
                targets = [...new Set(cells.map((c) => c.target))];
            return targets.map((target) => {
                const own = cells
                    .filter((c) => c.target === target)
                    .sort((x, y) => x.start - y.start);
                return { own, lines: new Set(own.map((c) => `${c.page}:${c.line}`)).size };
            });
        };
        // Each ink glyph the preview paints, in paint order: its matrix (page units) and the
        // screen point 0.04in above its origin, on its baseline. Read-only; it grants nothing.
        const glyphs = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,r=f.getBoundingClientRect(),pages=w.document.querySelectorAll('svg.page');return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.ink).map(g=>{const p=new w.DOMPoint(g.matrix[4],g.matrix[5]-0.04).matrixTransform(pages[g.page].getScreenCTM());return{m:[...g.matrix],x:r.x+p.x,y:r.y+p.y}})})()`,
            );
        // The glyphs leaning by `tangent` (c / a) or stretched by `scale` (-d / a), in reading
        // order: by line (baseline), then left to right.
        const order = (x, y) => x.m[5] - y.m[5] || x.m[4] - y.m[4];
        const leaning = (all, tangent) =>
            all
                .filter((g) => Math.abs(g.m[2] / g.m[0] - tangent) < 1e-3 && g.m[1] === 0)
                .sort(order);
        const tall = (all, scale) =>
            all
                .filter((g) => Math.abs(-g.m[3] / g.m[0] - scale) < 1e-3 && g.m[2] === 0)
                .sort(order);
        // Click just right of glyph `i`'s left edge, type x, see it land before that letter, Undo.
        const typeBefore = async (run, i, expected) => {
            const at = run[i],
                next = run[i + 1];
            await b.click(at.x + 0.15 * (next.x - at.x), at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type('x');
            await until(expected);
            await click(hook('edit.undo'));
            await until(example);
        };
        await b.viewport(1440, 1000);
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
        try {
            await journey();
        } catch (error) {
            // What the person sees: the messages and the styles Edit Style offers.
            const shown = await b
                .evaluate(
                    `({action:document.querySelector(${jsHook('properties.action-error')})?.textContent,notice:document.querySelector(${jsHook('status.notice')})?.textContent,refusal:[...document.querySelectorAll(${jsHook('edit-style.error')})].map(e=>e.textContent).join(''),styles:(document.querySelector(${jsHook('edit-style.style', ' .kit-dropdown__trigger')})?.choices??[]).map(o=>o.value)})`,
                )
                .catch((e) => String(e));
            throw Error(
                `${error.message}; shown ${JSON.stringify(shown)}; page errors ${JSON.stringify(b.errors)}`,
                { cause: error },
            );
        }
        async function journey() {
            stage = 'the Transforms example opens with its title widened and centred';
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, 'Transforms');
            await until(example);
            const before = await paragraphs();
            const title = before[0].own;
            assert.equal(title.length, 7, 'Harbour');
            // A horizontal scale widens each letter's advance, and its cell with it: they abut.
            for (let i = 1; i < title.length; i++)
                assert(Math.abs(title[i].left - title[i - 1].right) < 1e-6, `cell ${i} abuts`);
            // Centred on its scaled widths. A6 is 105mm wide with 14mm margins; page units are
            // inches.
            const mm = 1 / 25.4,
                left = title[0].left - 14 * mm,
                right = (105 - 14) * mm - title[title.length - 1].right;
            assert(Math.abs(left - right) < 1e-3, `centred ${left} ${right}`);
            // The preview paints what the PDF does: in her own hand leans by tan(12deg), its 12
            // letters; NO MOORING's 9 are half as tall again, upright.
            const painted = await glyphs();
            const slanted = leaning(painted, Math.tan((12 * Math.PI) / 180)),
                stretched = tall(painted, 1.35);
            assert.equal(slanted.length, 12, JSON.stringify(painted.slice(0, 3)));
            assert.equal(stretched.length, 9);
            const cells = (all) => all.flatMap((p) => p.own);
            const first = cells(before);

            stage = "Edit Style sets the condensed style's horizontal scale to 70%";
            await openEditStyle(b, 'condensed');
            const narrower = example.replace(
                condensed,
                '\\style(condensed, horizontal-scale: 70%)',
            );
            const step = (await state()).cursor;
            await setStyleField(b, 'horizontal-scale', '70%');
            await until(narrower);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await b.wait(async () => {
                const now = cells(await paragraphs());
                return (
                    now.length === first.length &&
                    now.some((c, i) => c.line !== first[i].line || c.left !== first[i].left)
                );
            });

            stage = 'a horizontal scale of 0% is refused and changes nothing';
            await openEditStyle(b, 'condensed');
            await setStyleField(b, 'horizontal-scale', '0%');
            await b.wait(async () => (await styleRefusal(b)).length > 0);
            assert.equal(await source(), narrower);
            assert.equal((await state()).cursor, step + 1);
            await closeEditStyle(b);
            await click(hook('edit.undo'));
            await until(example);
            assert.equal((await state()).cursor, step);

            stage = "Edit Style sets the leaning style's slant to -8deg";
            await openEditStyle(b, 'leaning');
            const back = (await state()).cursor;
            await setStyleField(b, 'slant', '-8deg');
            await until(example.replace(leaningStyle, '\\style(leaning, slant: -8deg)'));
            assert.equal((await state()).cursor, back + 1, 'one history step');
            await b.wait(
                async () => leaning(await glyphs(), Math.tan((-8 * Math.PI) / 180)).length === 12,
            );
            await closeEditStyle(b);
            await click(hook('edit.undo'));
            await until(example);
            assert.equal((await state()).cursor, back, 'one Undo step');

            stage = 'typing inside leaning and stretched letters lands between them';
            const now = await glyphs();
            // Before the e of her, and before the R of MOORING: a leaning or tall glyph keeps its
            // upright caret stops.
            await typeBefore(
                leaning(now, Math.tan((12 * Math.PI) / 180)),
                3,
                example.replace('{in her own hand}', '{in hxer own hand}'),
            );
            await typeBefore(tall(now, 1.35), 5, example.replace('{NO MOORING}', '{NO MOOxRING}'));

            stage = 'a click on the right of a widened letter puts the caret after it';
            const shown = await paragraphs();
            const h = shown[0].own[0]; // The H of Harbour, 140% wide.
            await b.click(h.end.x, h.end.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type('-');
            await until(example.replace('{Harbour}', '{H-arbour}'));
            await b.key('Backspace');
            await until(example);

            stage = 'the Variable fonts example sets its heavy style to weight 620';
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, 'Variable fonts');
            await until(variable);
            // Each painted glyph's origin, in paint order.
            const advances = (all) => all.map((g) => g.m[4]);
            const was = advances(await glyphs());
            await openEditStyle(b, 'heavy');
            const lighter = variable.replace(heavy, '\\style(heavy, font-weight: 620)');
            const weightStep = (await state()).cursor;
            await setStyleField(b, 'font-weight', '620');
            await until(lighter);
            assert.equal((await state()).cursor, weightStep + 1, 'one history step');
            // Lighter letters are narrower: some glyph after them now stands elsewhere.
            await b.wait(async () => {
                const now = advances(await glyphs());
                return now.length === was.length && now.some((x, i) => x !== was[i]);
            });

            stage = 'a weight of 1200 is refused and changes nothing';
            await openEditStyle(b, 'heavy');
            await setStyleField(b, 'font-weight', '1200');
            await b.wait(async () => (await styleRefusal(b)).length > 0);
            assert.equal(await source(), lighter);
            assert.equal((await state()).cursor, weightStep + 1);
            await closeEditStyle(b);

            stage = 'Dependencies lists the instances the text is drawn in';
            const face = 'resources/SourceSerifVariable-Roman.ttf';
            const inUse = () =>
                b.evaluate(
                    `[...document.querySelectorAll(${jsHook('dependencies.list', ' [data-project-file]')})].find((r)=>r.dataset.projectFile===${JSON.stringify(face)})?.textContent ?? ''`,
                );
            const weights = (list) => 'In use: ' + list.map((w) => `weight ${w}`).join(', ');
            const drawn = [200, 250, 300, 400, 500, 530, 600, 650, 700, 800, 900];
            await click(hook('file.dependencies'));
            await b.wait(async () =>
                (await inUse()).includes(weights([...drawn, 620].sort((x, y) => x - y))),
            );
            await b.evaluate(`document.querySelector(${jsHook('dependencies.close')}).click()`);
            await click(hook('edit.undo'));
            await until(variable);
            assert.equal((await state()).cursor, weightStep, 'one Undo step');
            await click(hook('file.dependencies'));
            await b.wait(async () =>
                (await inUse()).includes(weights([...drawn, 850].sort((x, y) => x - y))),
            );
            await b.evaluate(`document.querySelector(${jsHook('dependencies.close')}).click()`);
            assert.deepEqual(b.errors, []);
            console.log(
                'PASS transforms: the widened title abuts and is centred; Edit Style sets a 70% ' +
                    'horizontal scale, one Undo step, and the paragraph re-breaks; 0% is refused; ' +
                    'the preview leans and stretches glyphs as the PDF does; a slant of -8deg is ' +
                    'one Undo step; typing in leaning and tall letters lands between them; a click ' +
                    "on a widened letter's right puts the caret after it; a variable face's " +
                    'weight set to 620, one Undo step, and 1200 refused; Dependencies lists the ' +
                    'instances in use before and after Undo',
            );
        }
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
