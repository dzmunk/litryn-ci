// Tracking in the running editor, through visible UI and real input only. The Tracking example
// opens from the gallery; read-only geometry from the installed packet checks that the title's
// centred line is centred with its letters spaced; Styles → Edit style sets the open style's
// Tracking to 0.06em, writing `tracking: 0.06em`, one Undo step, and the paragraph re-breaks; 2em is
// refused with Source unchanged; a click on the right of a tracked letter puts the caret after it,
// so typing there lands between the two letters. Every step checks the exact source bytes.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { clickExample, withEditorBrowser } from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';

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
const example = await fs.readFile('examples/tracking.litryn', 'utf8');
const open = '\\style(open, tracking: 0.03em)';
assert(example.includes(open));
const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-tracking-'));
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
                `document.querySelector('#native-frame').contentWindow.litrynPreview${expression}`,
            );
        // Current pages for the current revision and a drained queue.
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector('#diagnostics').textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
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
        // A select changed with the keyboard, as a person does.
        const choose = async (selector, value) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&[...e.options].some(o=>o.value===${JSON.stringify(value)})})()`,
                ),
            );
            const index = await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.focus();return [...e.options].findIndex(o=>o.value===${JSON.stringify(value)})})()`,
            );
            await b.key('Home');
            for (let i = 0; i < index; i++) await b.key('ArrowDown');
            await b.key('Tab');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
                ),
            );
        };
        const fill = async (selector, value) => {
            await click(selector);
            await b.key('a', ['Control']);
            await b.type(value);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
                ),
            );
        };
        const said = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)})?.textContent??''`);
        const current = (expected) =>
            b.wait(async () => (await said('#publishing-declaration-current')) === expected);
        // A Styles edit applied, then closed: exactly one history step, and one Undo restores.
        const styled = async (before, after, apply) => {
            const step = (await state()).cursor;
            await click(apply);
            await until(after);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await click('#styles-close');
            await click('[data-command=undo]');
            await until(before);
            assert.equal((await state()).cursor, step, 'one Undo step');
        };
        // Styles → Edit style — all references, with a style and a property chosen.
        const editStyle = async (style, field) => {
            await click('#styles-open');
            await choose('#publishing-declaration', style);
            await choose('#publishing-declaration-field', field);
        };
        // Read-only oracle over the installed publication's native packet: per paragraph (edit
        // target), its cells' lines, logical offsets (story-wide) and edges, in page units (a cell's
        // top and bottom are its line's). Geometry chooses where to click; it grants nothing.
        const layout = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;const page=n(p+8),left=q(p+48),right=q(p+64),top=q(p+56),bottom=q(p+72);c.push({target:n(p),page,line:n(p+16),start:n(p+32),left,right,top,bottom,at:point(page,left+(right-left)*0.1,(top+bottom)/2),end:point(page,left+(right-left)*0.85,(top+bottom)/2)});}return c;})()`,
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
        await b.viewport(1440, 1000);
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
        try {
            await journey();
        } catch (error) {
            // What the person sees: the messages and the styles Styles offers.
            const shown = await b
                .evaluate(
                    `({action:document.querySelector('#publishing-action-error')?.textContent,notice:document.querySelector('#notice')?.textContent,current:document.querySelector('#publishing-declaration-current')?.textContent,styles:[...document.querySelector('#publishing-declaration').options].map(o=>o.value)})`,
                )
                .catch((e) => String(e));
            throw Error(
                `${error.message}; shown ${JSON.stringify(shown)}; page errors ${JSON.stringify(b.errors)}`,
                { cause: error },
            );
        }
        async function journey() {
            stage = 'the Tracking example opens with its title spaced and centred';
            await click('details.app-menu:first-of-type summary');
            await click('[data-command=examples]');
            await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
            await clickExample(b, 'Tracking');
            await until(example);
            const before = await paragraphs();
            // Title, the label (its \\format is an edit target of its own), the rest of the first
            // paragraph, the open and the tight paragraphs.
            assert.equal(
                before.length,
                5,
                JSON.stringify(before.map((p) => [p.own.length, p.own[0].start, p.lines])),
            );
            const title = before[0].own;
            assert.equal(title.length, 13, 'HARBOUR NOTES');
            // Each letter's cell holds its glyph and its spacing, so the cells abut.
            for (let i = 1; i < title.length; i++)
                assert(Math.abs(title[i].left - title[i - 1].right) < 1e-6, `cell ${i} abuts`);
            // Centred: the line's ink is as far from the left margin as from the right one. A6 is
            // 105mm wide with 14mm margins; page units are inches.
            const mm = 1 / 25.4,
                left = title[0].left - 14 * mm,
                right = (105 - 14) * mm - title[title.length - 1].right;
            assert(Math.abs(left - right) < 1e-3, `centred ${left} ${right}`);
            const openLines = before[3].lines;

            stage = "Styles sets the open style's tracking to 0.06em";
            await click('#styles-open');
            await choose('#publishing-declaration', 'open');
            await choose('#publishing-declaration-field', 'tracking');
            await fill('#publishing-declaration-text', '0.06em');
            const wider = example.replace(open, '\\style(open, tracking: 0.06em)');
            const step = (await state()).cursor;
            await click('#publishing-declaration-apply');
            await until(wider);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            let after;
            await b.wait(async () => {
                after = await paragraphs();
                return after.length === 5 && after[3].lines >= openLines;
            });
            const moved = after[3].own.some(
                (c, i) => c.line !== before[3].own[i].line || c.left !== before[3].own[i].left,
            );
            assert(moved, 'the open paragraph re-breaks');

            stage = 'a tracking of 2em is refused and changes nothing';
            await fill('#publishing-declaration-text', '2em');
            await click('#publishing-declaration-apply');
            await b.wait(async () => (await said('#publishing-action-error')).length > 0);
            assert.equal(await source(), wider);
            assert.equal((await state()).cursor, step + 1);
            await click('#styles-close');
            await click('[data-command=undo]');
            await until(example);
            assert.equal((await state()).cursor, step);

            stage = 'a click on the right of a tracked letter puts the caret after it';
            const shown = await paragraphs();
            const t = shown[0].own[10]; // The T of NOTES; its cell holds its spacing.
            await b.click(t.end.x, t.end.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type('-');
            await until(example.replace('HARBOUR NOTES', 'HARBOUR NOT-ES'));
            await b.key('Backspace');
            await until(example);
            assert.deepEqual(b.errors, []);
            console.log(
                'PASS tracking: the title is spaced and centred; Styles sets 0.06em, one Undo ' +
                    'step, and the paragraph re-breaks; 2em is refused; a click on a tracked ' +
                    "letter's right puts the caret after it",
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
