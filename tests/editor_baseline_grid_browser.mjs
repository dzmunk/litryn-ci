// The baseline grid (`baseline-grid`, LANGUAGE_12 §4) in the running editor, through visible UI
// and real input only. The Baseline grid example opens from the gallery with its two columns of
// body text level across the gutter, line for line, despite its headings and its quote in another
// size. A letter typed into a body line lands in that line's source and Backspace takes it away.
// Styles → Edit style clears the quote's Align to baseline grid, writing
// `baseline-grid-align: false`, one Undo step, and the quote is set at its own leading; View →
// Document typography sets the Baseline grid to 24, writing `baseline-grid: 24pt`, and the body
// lines stand 24 points apart. View → Baseline grid lines draws the grid on screen, every painted
// baseline on one of its lines, and changes nothing in Source or history. Every step checks the exact source bytes; read-only geometry from
// the installed packet reads each line's top.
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
const example = await fs.readFile('examples/baseline-grid.litryn', 'utf8');
const quote = '\\style(quote, base: body, font-size: 10pt, leading: 12pt, italic: true,';
assert(example.includes(quote) && example.includes('baseline-grid: 12pt)'));
assert(example.includes('the wheelhouse and the harbour master pins'));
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
                `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;const page=n(p+8),left=q(p+48),right=q(p+64),top=q(p+56),bottom=q(p+72);c.push({target:n(p),page,line:n(p+16),start:n(p+32),left,right,top,bottom,at:point(page,left+(right-left)*0.1,(top+bottom)/2)});}return c;})()`,
            );
        // Each paragraph's lines: per line its leftmost cell, its top and bottom.
        const paragraphs = async () => {
            const cells = await layout(),
                targets = [...new Set(cells.map((c) => c.target))];
            return targets.map((target) => {
                const lines = new Map();
                for (const c of cells.filter((c) => c.target === target)) {
                    const key = `${c.page}:${c.line}`,
                        line = lines.get(key);
                    if (!line || c.left < line.first.left) lines.set(key, { first: c });
                }
                return [...lines.values()];
            });
        };
        // The body text's line tops in each column, in points from the first column's top line.
        const tops = (shown, body) => {
            const lines = body.flatMap((i) => shown[i]),
                lefts = [...new Set(lines.map((l) => Math.round(l.first.left * 100)))].sort(
                    (x, y) => x - y,
                );
            return lefts.map((left) =>
                lines
                    .filter((l) => Math.round(l.first.left * 100) === left)
                    .map((l) => Math.round(l.first.top * 72 * 100) / 100),
            );
        };
        // Whether every body line in either column stands a whole number of `step` points from
        // every other: the columns level, line for line, on one grid.
        const level = (shown, body, step) => {
            const all = tops(shown, body).flat();
            return all.every(
                (t) =>
                    Math.abs(((t - all[0]) / step) % 1) < 0.01 ||
                    Math.abs((((t - all[0]) / step) % 1) - 1) < 0.01,
            );
        };
        // The paragraphs: two headings, body paragraphs, and the quote (the fourth).
        const BODY = [1, 2, 4, 6, 7];
        const shape = async (check) => {
            let shown;
            try {
                await b.wait(async () => {
                    shown = await paragraphs();
                    return shown.length === 8 && check(shown);
                });
            } catch (error) {
                throw Error(`${error.message}: tops ${JSON.stringify(shown && tops(shown, BODY))}`);
            }
            return shown;
        };
        // A click at a point read afresh (the page may have scrolled), a letter typed there, then
        // Backspace.
        const typeAt = async (pick, typed) => {
            const at = pick(await paragraphs());
            await b.click(at.x, at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type('X');
            await until(typed);
            await b.key('Backspace');
            await until(example);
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
                    `({action:document.querySelector('#publishing-action-error')?.textContent,notice:document.querySelector('#notice')?.textContent,current:document.querySelector('#publishing-declaration-current')?.textContent})`,
                )
                .catch((e) => String(e));
            throw Error(
                `${error.message}; shown ${JSON.stringify(shown)}; page errors ${JSON.stringify(b.errors)}`,
                { cause: error },
            );
        }
        async function journey() {
            stage = 'the Baseline grid example opens with its columns level';
            await click('details.app-menu:first-of-type summary');
            await click('[data-command=examples]');
            await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
            await clickExample(b, 'Baseline grid');
            await until(example);
            await shape((p) => {
                const columns = tops(p, BODY);
                return (
                    columns.length === 2 &&
                    level(p, BODY, 12) &&
                    Math.abs(columns[0][1] - columns[0][0] - 12) < 0.01
                );
            });
            console.log(`PASS ${stage}`);

            stage = 'typing in a body line';
            await typeAt(
                (shown) => {
                    // The first body paragraph's second line, which starts at "printed".
                    const line = shown[1].find((l) => l.first.top > shown[1][0].first.top);
                    return line.first.at;
                },
                example.replace('are printed each winter', 'are Xprinted each winter'),
            );
            console.log(`PASS ${stage}`);

            stage = "Styles clears the quote's Align to baseline grid";
            const step = (await state()).cursor;
            await editStyle('quote', 'baseline-grid-align');
            await current('Current value is inherited.');
            if (
                await b.evaluate(
                    `document.querySelector('#publishing-declaration-boolean').checked`,
                )
            )
                await click('#publishing-declaration-boolean');
            const off = example.replace(
                '\\style(quote, base: body,',
                '\\style(quote, baseline-grid-align: false, base: body,',
            );
            await click('#publishing-declaration-apply');
            await until(off);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await click('#styles-close');
            await click('[data-command=undo]');
            await until(example);
            console.log(`PASS ${stage}`);

            stage = 'Document typography sets a 24pt grid';
            await click('details.app-menu:has([data-command=typography]) summary');
            await click('[data-command=typography]');
            await b.wait(() => b.evaluate(`!document.querySelector('#typography-panel').hidden`));
            await b.wait(() => b.evaluate(`document.querySelector('#baseline-grid').value==='12'`));
            await fill('#baseline-grid', '24');
            await click('#baseline-grid-apply');
            const wide = example.replace(
                'margin: 15mm, baseline-grid: 12pt)',
                'margin: 15mm, baseline-grid: 24pt)',
            );
            await until(wide);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            // Every body line a whole number of 24 points from every other, one column's lines
            // 24 points apart.
            await shape((p) => {
                const [first] = tops(p, BODY);
                return level(p, BODY, 24) && Math.abs(first[1] - first[0] - 24) < 0.01;
            });
            await click('[data-command=undo]');
            await until(example);
            await shape((p) => level(p, BODY, 12));
            console.log(`PASS ${stage}`);

            // View → Baseline grid lines draws the grid down every frame, on screen only: lines
            // 12 points apart from the columns' top, every painted glyph's baseline on one, and
            // Source and history untouched; clearing it removes them.
            stage = 'View draws the baseline grid lines';
            const before = await state();
            const gridLines = `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('[data-baseline-grid] path')]`;
            assert.equal(await b.evaluate(`${gridLines}.length`), 0);
            await click('details.app-menu:has(#view-baseline-grid) summary');
            await click('#view-baseline-grid');
            await b.wait(() => b.evaluate(`${gridLines}.length>0`));
            const drawn = await b.evaluate(
                `(()=>{const w=document.querySelector('#native-frame').contentWindow,pages=[...w.document.querySelectorAll('svg.page')],lines=[];for(const p of ${gridLines}){const g=p.parentNode;if(g.getAttribute('transform'))return null;const page=pages.indexOf(g.ownerSVGElement);for(const m of p.getAttribute('d').matchAll(/M([-0-9.e]+) ([-0-9.e]+)H([-0-9.e]+)/g))lines.push({page,y:Number(m[2]),left:Number(m[1]),right:Number(m[3])});}const glyphs=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.ink).map(g=>({page:g.page,x:g.matrix[4],y:g.matrix[5]}));return{lines,glyphs,events:${gridLines}.map(p=>p.parentNode.getAttribute('pointer-events'))};})()`,
            );
            assert(drawn && drawn.lines.length > 2, JSON.stringify(drawn));
            assert(drawn.events.every((e) => e === 'none'));
            const first = drawn.lines.filter((l) => l.page === drawn.lines[0].page);
            for (let i = 1; i < first.length && first[i].left === first[0].left; ++i)
                assert(
                    Math.abs(first[i].y - first[i - 1].y - 12 / 72) < 1e-9,
                    JSON.stringify(first),
                );
            assert(drawn.glyphs.length > 100);
            for (const g of drawn.glyphs)
                assert(
                    drawn.lines.some(
                        (l) =>
                            l.page === g.page &&
                            l.left <= g.x + 1e-6 &&
                            g.x <= l.right + 1e-6 &&
                            Math.abs(l.y - g.y) < 1e-4,
                    ),
                    `glyph off the grid: ${JSON.stringify(g)}`,
                );
            const after = await state();
            assert.equal(await source(), example);
            assert.equal(after.cursor, before.cursor);
            assert.equal(after.revision, before.revision);
            await click('details.app-menu:has(#view-baseline-grid) summary');
            await click('#view-baseline-grid');
            await b.wait(() => b.evaluate(`${gridLines}.length===0`));
            console.log(`PASS ${stage}`);
            assert.deepEqual(b.errors, []);
            console.log(
                'PASS baseline grid: the example opens with its columns level; typing lands in a ' +
                    'body line; Align to baseline grid and the document grid write Source, one ' +
                    'Undo step each',
            );
        }
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
