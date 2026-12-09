// Discretionary hyphens in the running editor, through visible UI and real input only: a word
// broken at `\-` renders with its hyphen, Backspace after the soft hyphen in Pages removes the
// `\-` whole and the word no longer breaks, Undo restores it; `--` typed at a paragraph's start is
// written `\--` and typed mid-line stays as typed; Edit → Insert discretionary hyphen writes `\-`
// at the Source caret and refuses before a hyphen. Every step checks the exact source bytes.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { chooseSplit, withEditorBrowser } from './editor_browser_driver.mjs';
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
// A 1.6in frame takes "Long words: incompre" and the hyphen, so the word breaks at its mark.
// The paragraph does not hyphenate, so without the mark the word stays whole on one line.
const head = [
    '\\style(basic,font-family:"Tinos",font-size:12pt,hyphenate:false,objective:fit-first,align:start)',
    '\\document(style: basic)',
    '\\page(p,width:3in,height:3in,bleed:0in){',
    '  \\frame(f,x:0.5in,y:0.5in,width:1.6in,height:2in,inset:0in,gutter:0in,columns:1)',
    '}',
    '\\story(s,through:[f]){Long words: incompre',
].join('\n');
const story = (word, second) => `${head}${word}\n\n${second}\n}\n`;
const document_ = story('\\-hensibilities', 'Second');
const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-discretionary-'));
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
        // Current pages for the current revision and a drained queue: the inspection packet was
        // admitted and installed, and the canvas takes input.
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
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const undoTo = async (expected) => {
            for (let i = 0; i < 20 && (await source()) !== expected; i++) {
                const before = (await state()).cursor;
                await click('[data-command=undo]');
                await b.wait(async () => (await state()).cursor !== before);
            }
            await until(expected);
        };
        // Read-only oracle over the installed publication's native packet: each text cell's
        // line and logical range, with its point on screen, and the generated marks (a taken
        // discretionary hyphen shows one). Geometry chooses where to click; it grants nothing.
        const layout = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,regions=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16,cells=regions+n(96)*104+n(104)*8;let marks=0;for(let i=0;i<n(96);i++){const p=regions+i*104;if(n(p+72)===1&&(n(p+80)&2))marks++;}const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96,page=n(p+8),left=q(p+48),right=q(p+64);c.push({target:n(p),page,line:n(p+16),start:n(p+32),end:n(p+32)+n(p+40),at:point(page,left+(right-left)*0.1,(q(p+56)+q(p+72))/2)});}return{marks,cells:c};})()`,
            );
        // The first paragraph's cell that begins at a logical offset.
        const cellAt = (shown, logical) => {
            const target = shown.cells[0].target;
            const cell = shown.cells.find((c) => c.target === target && c.start === logical);
            assert(cell, `no cell at ${logical}: ${JSON.stringify(shown.cells.slice(0, 40))}`);
            return cell;
        };
        // "Long words: " is 12 bytes; the soft hyphen, U+00AD, two more after "incompre".
        const broken = async () => {
            const shown = await layout();
            assert.equal(shown.marks, 1, 'the taken break shows one hyphen');
            assert.equal(cellAt(shown, 22).line, cellAt(shown, 12).line + 1, 'breaks at \\-');
            return shown;
        };
        // A Source click at a byte offset; the caret lands there.
        const sourceCaret = async (offset) => {
            const p = await b.evaluate(
                `(()=>{const k=document.querySelector('.cm-content').cmTile.root.view.coordsAtPos(${offset});if(!k)throw Error('Source position not shown');return{x:k.left+0.5,y:(k.top+k.bottom)/2}})()`,
            );
            await b.click(p.x, p.y);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const s=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return s.empty&&s.head===${offset}})()`,
                ),
            );
        };
        const insertDiscretionary = async () => {
            await click('details.app-menu:nth-of-type(2)>summary');
            await click('[data-menu-command=discretionary-hyphen]');
        };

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

        stage = 'a word broken at \\- renders';
        const at = path.join(directory, 'discretionary.litryn');
        await fs.writeFile(at, document_);
        await b.files('#open-file', [at]);
        await until(document_);
        const opened = await broken();

        stage = 'Backspace after the soft hyphen removes \\- whole';
        await b.click(cellAt(opened, 22).at.x, cellAt(opened, 22).at.y);
        await b.wait(() =>
            preview(`?.selectionState()`).then(
                (s) => s?.story === 's' && s.nativeSelection?.collapsed === true,
            ),
        );
        await b.key('Backspace');
        await until(story('hensibilities', 'Second'));
        const whole = await layout();
        assert.equal(whole.marks, 0, 'no hyphen shows');
        assert.equal(cellAt(whole, 20).line, cellAt(whole, 12).line, 'the word stays whole');

        stage = 'Undo restores \\-';
        await click('[data-command=undo]');
        await until(document_);
        const restored = await broken();

        stage = '-- typed at a paragraph start is written \\--';
        // The last line on screen, and its leftmost cell.
        const start = restored.cells.reduce((a, c) =>
            c.at.y > a.at.y + 1 || (Math.abs(c.at.y - a.at.y) <= 1 && c.at.x < a.at.x) ? c : a,
        );
        await b.click(start.at.x, start.at.y);
        await b.wait(() => preview(`?.selectionState().story==='s'`));
        await b.type('-');
        await until(story('\\-hensibilities', '-Second'));
        await b.type('-');
        await until(story('\\-hensibilities', '\\--Second'));
        await b.type(' x');
        await until(story('\\-hensibilities', '\\-- xSecond'));

        stage = '-- typed mid-line stays as typed';
        // Pages has no Home or End: past "Second" a letter at a time.
        for (let i = 0; i < 'Second'.length; i++) await b.key('ArrowRight');
        await b.type(' a--b');
        const typed = story('\\-hensibilities', '\\-- xSecond a--b');
        await until(typed);

        stage = 'Insert discretionary hyphen is refused before a hyphen';
        await chooseSplit(b);
        await ready();
        await sourceCaret(typed.indexOf('a--b') + 1);
        await insertDiscretionary();
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('#notice').textContent.includes('cannot stand just before a hyphen')`,
            ),
        );
        assert.equal(await source(), typed);

        stage = 'Insert discretionary hyphen writes \\- at the Source caret';
        await sourceCaret(typed.indexOf('Second') + 3);
        await insertDiscretionary();
        await until(story('\\-hensibilities', '\\-- xSec\\-ond a--b'));

        stage = 'Undo returns the opened bytes';
        await undoTo(document_);
        await broken();
        console.log(
            'PASS \\- breaks a word with a hyphen; Backspace removes it whole and Undo restores it; ' +
                'a typed line-start -- is written \\--; Insert discretionary hyphen writes \\-',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
