// Spanning paragraphs (`span`, LANGUAGE_12 §4) in the running editor, through visible UI and real
// input only. The Spanning paragraphs example opens from the gallery with its title and its quote
// across all three columns, the text above the quote balanced in three columns over it and the text
// below going on under it, and its note across the first two columns. A click at the start of the
// quote's second line places the caret there, and one over the third column right of that line's
// end places it at the line's end: a typed letter lands in that line's source, and Backspace takes
// it away. Styles → Edit style sets the quote's Span to 2, writing `span: 2`, one Undo step, and the
// quote stands across two columns; Use inherited value removes it and the quote stands in a column.
// Every step checks the exact source bytes; read-only geometry from the installed packet reads each
// paragraph's lines and how far across the columns they reach.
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
const example = await fs.readFile('examples/span.litryn', 'utf8');
const quote = '\\style(quote, span: all,';
assert(example.includes(quote) && example.includes('forty years the ledgers go back.}'));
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
        // Each paragraph's lines: per line its leftmost cell (where it starts), its rightmost
        // cell's right edge and its top and bottom.
        const paragraphs = async () => {
            const cells = await layout(),
                targets = [...new Set(cells.map((c) => c.target))];
            return targets.map((target) => {
                const lines = new Map();
                for (const c of cells.filter((c) => c.target === target)) {
                    const key = `${c.page}:${c.line}`,
                        line = lines.get(key);
                    if (!line) lines.set(key, { first: c, right: c.right, end: c });
                    else {
                        if (c.left < line.first.left) line.first = c;
                        if (c.right > line.right) {
                            line.right = c.right;
                            line.end = c;
                        }
                    }
                }
                return [...lines.values()];
            });
        };
        // The columns' left edges, where the lines start.
        const columns = (shown) =>
            [...new Set(shown.flat().map((l) => Math.round(l.first.left * 100)))]
                .sort((x, y) => x - y)
                .map((x) => x / 100);
        // Whether a paragraph's lines start at the first column and reach into column `reach`
        // (0-based) but no further.
        const across = (lines, lefts, reach) =>
            lines.every(
                (l) =>
                    Math.abs(l.first.left - lefts[0]) < 0.01 &&
                    (reach + 1 >= lefts.length || l.right < lefts[reach + 1]),
            ) && lines.some((l) => reach === 0 || l.right > lefts[reach]);
        // Eight paragraphs: title, two above the quote, the quote, two below, the note, the last.
        const shape = async (check) => {
            let shown;
            try {
                await b.wait(async () => {
                    shown = await paragraphs();
                    return shown.length === 8 && columns(shown).length === 3 && check(shown);
                });
            } catch (error) {
                throw Error(
                    `${error.message}: lines ${JSON.stringify(shown?.map((p) => p.map((l) => [l.first.left, l.right, l.first.top])))}`,
                );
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
            stage = 'the Spanning paragraphs example opens in bands';
            await click('details.app-menu:first-of-type summary');
            await click('[data-command=examples]');
            await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
            await clickExample(b, 'Spanning paragraphs');
            await until(example);
            await shape((p) => {
                const lefts = columns(p),
                    quoteTop = Math.min(...p[3].map((l) => l.first.top)),
                    quoteBottom = Math.max(...p[3].map((l) => l.first.bottom));
                return (
                    // The short title: one line from the first column, wider than a column.
                    p[0].length === 1 &&
                    Math.abs(p[0][0].first.left - lefts[0]) < 0.01 &&
                    p[0][0].right > lefts[1] &&
                    across(p[3], lefts, 2) &&
                    across(p[6], lefts, 1) &&
                    [...p[1], ...p[2]].every((l) => l.first.bottom <= quoteTop) &&
                    [...p[4], ...p[5]].every((l) => l.first.top >= quoteBottom) &&
                    new Set(p[7].map((l) => Math.round(l.first.left))).size === 3
                );
            });
            console.log(`PASS ${stage}`);

            stage = "typing in the quote's second line, and right of it over the third column";
            await typeAt(
                (shown) => shown[3][1].first.at,
                example.replace('the ledgers go back.}', 'the Xledgers go back.}'),
            );
            await typeAt(
                (shown) => {
                    const lefts = columns(shown),
                        line = shown[3][1],
                        // Screen x of a page x, from two cells' known places in the first and third
                        // columns.
                        a = shown[1][0].first,
                        c = shown[2].at(-1).first,
                        page = (cell) => cell.left + (cell.right - cell.left) * 0.1,
                        x = lefts[2] + (lefts[2] - lefts[1]) * 0.75;
                    assert(line.right < lefts[2] && c.left > lefts[2] - 0.01);
                    return {
                        x: a.at.x + ((x - page(a)) * (c.at.x - a.at.x)) / (page(c) - page(a)),
                        y: line.end.at.y,
                    };
                },
                example.replace('the ledgers go back.}', 'the ledgers go back.X}'),
            );
            console.log(`PASS ${stage}`);

            stage = 'Up and Down follow reading order across the bands';
            {
                // Where a caret lands after these keys from a point: the offset of a letter typed
                // there, which Backspace takes away again.
                const landing = async (pick, keys) => {
                    const p = pick(await paragraphs());
                    await b.click(p.x, p.y);
                    await b.wait(() =>
                        preview(`?.selectionState()`).then(
                            (s) => s?.nativeSelection?.collapsed === true,
                        ),
                    );
                    for (const k of keys) await b.key(k);
                    await b.type('X');
                    await b.wait(async () => (await source()) !== example);
                    const typed = await source(),
                        at = [...typed].findIndex((c, i) => c !== example[i]);
                    assert.equal(typed, example.slice(0, at) + 'X' + example.slice(at));
                    await b.key('Backspace');
                    await until(example);
                    return at;
                };
                const after = (text, skip = 0) => {
                    assert.equal(example.split(text).length, 2, text);
                    return example.indexOf(text) + skip;
                };
                // Each band's lines by column, top first: the columns above the quote and below.
                const bands = (p) => {
                    const lefts = columns(p),
                        by = (lines) =>
                            lefts.map((x) =>
                                lines
                                    .filter((l) => Math.abs(l.first.left - x) < 0.01)
                                    .sort((a, b) => a.first.top - b.first.top),
                            );
                    return { one: by([...p[1], ...p[2]]), two: by([...p[4], ...p[5]]) };
                };
                const at = (xLine, yLine) => ({ x: xLine.first.at.x, y: yLine.first.at.y });
                // From a span over its columns into the first column, as the text reads, the
                // nearest x on its first line; from a column's top up to the column before it.
                assert.equal(
                    await landing((p) => at(bands(p).one[2][0], p[0][0]), ['ArrowDown']),
                    after('before the town', 6),
                );
                assert.equal(
                    await landing((p) => bands(p).one[2][0].first.at, ['ArrowUp']),
                    after('written by hand', 7),
                );
                // A column's end and the next column's top, each way.
                assert.equal(
                    await landing((p) => bands(p).one[0].at(-1).first.at, ['ArrowDown']),
                    after('the ice plant'),
                );
                assert.equal(
                    await landing((p) => bands(p).one[1][0].first.at, ['ArrowUp']),
                    after('quay the ice plant', 4),
                );
                // The last column's end goes on to the quote spanning below; from the quote's
                // last line into the next band's first column; and from there up into the quote.
                assert.equal(
                    await landing((p) => bands(p).one[2].at(-1).first.at, ['ArrowDown']),
                    after('years the ledgers', 1),
                );
                assert.equal(
                    await landing((p) => at(bands(p).two[2][0], p[3].at(-1)), ['ArrowDown']),
                    after('inner basin', 5),
                );
                assert.equal(
                    await landing((p) => bands(p).two[0][0].first.at, ['ArrowUp']),
                    after('ledgers go back'),
                );
            }
            console.log(`PASS ${stage}`);

            stage = "Styles sets the quote's Span to 2";
            const step = (await state()).cursor;
            await editStyle('quote', 'span');
            await current('Declared span: its columns are written in Source (span:).');
            await fill('#publishing-declaration-text', '2');
            const two = example.replace(quote, quote.replace('span: all', 'span: 2'));
            await click('#publishing-declaration-apply');
            await until(two);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await shape((p) => across(p[3], columns(p), 1));
            console.log(`PASS ${stage}`);

            stage = 'Use inherited value removes the span';
            await click('#publishing-declaration-inherit');
            const plain = two.replace('span: 2, ', '');
            await until(plain);
            assert.equal((await state()).cursor, step + 2, 'one history step');
            // In the columns again: no quote line wider than a column.
            await shape((p) =>
                p[3].every((l) => l.right - l.first.left < columns(p)[1] - columns(p)[0]),
            );
            await click('#styles-close');
            for (const before of [two, example]) {
                await click('[data-command=undo]');
                await until(before);
            }
            assert.equal((await state()).cursor, step);
            await shape((p) => across(p[3], columns(p), 2));
            assert.deepEqual(b.errors, []);
            console.log(
                'PASS spanning paragraphs: the example opens in bands; typing lands in a span line ' +
                    'and right of it; Span and Use inherited value write the style, one Undo step each',
            );
        }
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
