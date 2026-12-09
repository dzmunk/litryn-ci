// Balanced columns (`column-balance`, LANGUAGE_12 §5) in the running editor, through visible UI and
// real input only. The Balanced columns example opens from the gallery with the last page of its
// paginate balanced (both columns hold lines, about as many each) and its summary frame's three
// columns in use. Pages → Edit pages → Balance columns, cleared and applied, removes the option
// from the paginate, one Undo step, and the last page fills its first column; checked again it
// writes `column-balance:true` back. Selecting the summary frame with the object tool, clearing
// Balance columns and choosing Apply columns removes it from the frame, one Undo step, and the
// frame's text stands in one column. Every step checks the exact source bytes; read-only geometry
// from the installed packet counts each page's lines by column.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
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
const example = await fs.readFile('examples/column-balance.litryn', 'utf8');
const paginate = '\\paginate(notes, columns: 2, gutter: 6mm, column-balance: true';
const framed = 'gutter: 5mm,\n    column-balance: true, stroke:';
assert(example.includes(paginate) && example.includes(framed));
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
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
        const checked = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)}).checked`);
        // A checkbox clicked until it shows `value`.
        const tick = async (selector, value) => {
            if ((await checked(selector)) !== value) await click(selector);
            await b.wait(async () => (await checked(selector)) === value);
        };
        // Read-only oracle over the installed publication's native packet: each cell's page, line
        // and left edge in page inches. Geometry chooses nothing here; it is only counted.
        const layout = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;c.push({page:n(p+8),line:n(p+16),left:q(p+48)});}return c;})()`,
            );
        // Each page's lines by column: a line's column is where its leftmost cell starts, columns
        // in order from the left (a quarter inch apart at least).
        const columns = async () => {
            const lines = new Map();
            for (const c of await layout()) {
                const key = `${c.page}:${c.line}`;
                const line = lines.get(key);
                if (!line || c.left < line.left) lines.set(key, { page: c.page, left: c.left });
            }
            const pages = [];
            for (const { page, left } of lines.values()) {
                pages[page] ??= new Map();
                const at = Math.round(left * 4);
                pages[page].set(at, (pages[page].get(at) ?? 0) + 1);
            }
            return [...pages].map((p) =>
                [...(p ?? new Map()).entries()].sort(([x], [y]) => x - y).map(([, n]) => n),
            );
        };
        // The notes' last page (the second) and the summary page (the third), by column.
        const shape = async (check) => {
            let shown;
            try {
                await b.wait(async () => {
                    shown = await columns();
                    return shown.length === 3 && check(shown[1], shown[2]);
                });
            } catch (error) {
                throw Error(`${error.message}: columns ${JSON.stringify(shown)}`);
            }
        };
        const even = (page) => page.length === 2 && Math.abs(page[0] - page[1]) <= 3;
        const filling = (page) => page.length === 1 || page[0] - page[1] >= 6;
        const flowEdit = async (after, value) => {
            const step = (await state()).cursor;
            await choose('#publishing-flow-field', 'column-balance');
            await tick('#publishing-flow-balance', value);
            await click('#publishing-flow-apply');
            await until(after);
            assert.equal((await state()).cursor, step + 1, 'one history step');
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
            const shown = await b
                .evaluate(
                    `({action:document.querySelector('#publishing-action-error')?.textContent,canvas:document.querySelector('#publishing-canvas-error')?.textContent,notice:document.querySelector('#notice')?.textContent})`,
                )
                .catch((e) => String(e));
            throw Error(
                `${error.message}; shown ${JSON.stringify(shown)}; page errors ${JSON.stringify(b.errors)}`,
                { cause: error },
            );
        }
        async function journey() {
            stage = 'the Balanced columns example opens balanced';
            await click('details.app-menu:first-of-type summary');
            await click('[data-command=examples]');
            await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
            await clickExample(b, 'Balanced columns');
            await until(example);
            await shape((last, summary) => even(last) && summary.length === 3);
            console.log(`PASS ${stage}`);

            stage = 'Edit pages clears Balance columns on the paginate';
            const opened = (await state()).cursor;
            const pagesShown = () =>
                b.evaluate(
                    `getComputedStyle(document.querySelector('#pages-panel')).display!=='none'`,
                );
            if (!(await pagesShown())) {
                await click('.app-menu:nth-of-type(3) summary');
                await click('#pages-toggle');
                await b.wait(pagesShown);
            }
            await click('#page-list button[data-generated=true]');
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-flow-controls").disabled'),
            );
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-flow-choice").value'),
                'notes',
            );
            const off = example.replace(paginate, paginate.replace(', column-balance: true', ''));
            await flowEdit(off, false);
            await shape((last, summary) => filling(last) && summary.length === 3);
            console.log(`PASS ${stage}`);

            stage = 'Edit pages checks Balance columns again';
            // A new option follows the subject, written compactly as the planners write it.
            const on = off.replace(
                '\\paginate(notes, columns',
                '\\paginate(notes,column-balance:true, columns',
            );
            await flowEdit(on, true);
            await shape((last) => even(last));
            await click('[data-command=undo]');
            await until(off);
            await click('[data-command=undo]');
            await until(example);
            assert.equal((await state()).cursor, opened);
            console.log(`PASS ${stage}`);

            stage = 'Apply columns clears Balance columns on the summary frame';
            await click('#publishing-frame-tool');
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-object="brief"] rect')`,
                ),
            );
            const at = await b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),g=f.contentDocument.querySelector('[data-publishing-object="brief"] rect');g.scrollIntoView({block:'center'});const r=g.getBoundingClientRect(),fr=f.getBoundingClientRect();return{x:fr.x+r.x+r.width/2,y:fr.y+r.y+r.height*0.75};})()`,
            );
            await b.click(at.x, at.y);
            await b.wait(async () => (await checked('#publishing-column-balance')) === true);
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-columns").value'),
                '3',
            );
            await tick('#publishing-column-balance', false);
            const step = (await state()).cursor;
            await click('#frame-columns-apply');
            const single = example.replace(framed, 'gutter: 5mm, stroke:');
            await until(single);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await shape((last, summary) => even(last) && summary.length === 1);
            await click('[data-command=undo]');
            await until(example);
            await shape((last, summary) => even(last) && summary.length === 3);

            stage = "the summary frame's Column rule writes a colour's name, one Undo step";
            // Its two gutters' dashed rules, then black lines in their place.
            const ruled = (dashed) =>
                b.evaluate(
                    `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('path[data-graphic][stroke="#000000"]')].filter(e=>e.hasAttribute('stroke-dasharray')===${dashed}&&/^M (\\S+) \\S+ L \\1 /.test(e.getAttribute('d'))).length`,
                );
            assert.equal(await ruled(true), 2, "the frame's two dashed rules");
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector('#publishing-frame-column-rule');return !!e&&!e.disabled&&[...e.options].some(o=>o.value==='black')})()`,
                ),
            );
            const ruleStep = (await state()).cursor;
            await b.evaluate(
                `(()=>{const e=document.querySelector('#publishing-frame-column-rule');e.value='black';e.dispatchEvent(new Event('change',{bubbles:true}))})()`,
            );
            const black = example.replace(
                'column-rule: (width: 0.5pt, dash: [2pt, 2pt])',
                'column-rule: black',
            );
            await until(black);
            assert.equal((await state()).cursor, ruleStep + 1, 'one history step');
            assert.equal((await ruled(false)) >= 2 && (await ruled(true)) === 0, true);
            await click('[data-command=undo]');
            await until(example);
            assert.deepEqual(b.errors, []);
            console.log(
                'PASS balanced columns: the example opens balanced; Edit pages and Apply columns ' +
                    'clear and set column-balance, one Undo step each',
            );
        }
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
