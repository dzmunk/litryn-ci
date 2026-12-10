// Split paragraphs (`split`, LANGUAGE §4) in the running editor, through visible UI and real
// input only. The Split paragraphs example opens from the gallery with its ingredients in two lanes
// of six lines and its glossary in three lanes of six, six and four. A click at the start of a line
// in the second lane places the caret there, and one in the glossary's third lane below its last
// line, level with a line of the second lane, places it on that third lane's last line: a typed
// letter lands in that line's source, and Backspace takes it away. Type › Edit Style sets the
// ingredients' Split to 3, writing `split: 3`, one Undo step, and the list stands in three lanes of
// four; Split gutter 36pt writes `split-gutter: 36pt` and the lanes stand further apart; Reset
// on Split removes it and the list stands in one column. Up and Down follow reading order through
// the lanes, the first lane to its end and then the second from its top, and Up retraces it. Every step checks the exact source bytes;
// read-only geometry from the installed packet counts each paragraph's lines by lane. The second
// step of the serving list, an item in the ingredients' style, stands in two lanes of two, each
// lane indented as the item is; a letter typed in its second lane lands in that line's source.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    clickExample,
    closeEditStyle,
    openEditStyle,
    resetStyleField,
    setStyleField,
    styleOrigin,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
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
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
const example = await fs.readFile('examples/split-paragraphs.litryn', 'utf8');
const ingredients = '\\style(ingredients, split: 2, split-gutter: 6mm)';
assert(example.includes(ingredients) && example.includes('Olive oil\\newline{}Salt\nand pepper}'));
assert(example.includes('Winch\\newline{}Yard}'));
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
        // Whether the style Edit Style shows writes option `name` itself, as its mark says once
        // the dialog has read the current revision.
        const written = (name, expected) =>
            b.wait(
                async () => ((await styleOrigin(b, name)) === 'Written on this style') === expected,
            );
        // Read-only oracle over the installed publication's native packet: per paragraph (edit
        // target), its cells' lines, logical offsets (story-wide) and edges, in page units (a cell's
        // top and bottom are its line's). Geometry chooses where to click; it grants nothing.
        const layout = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;const page=n(p+8),left=q(p+48),right=q(p+64),top=q(p+56),bottom=q(p+72);c.push({target:n(p),page,line:n(p+16),start:n(p+32),left,right,top,bottom,at:point(page,left+(right-left)*0.1,(top+bottom)/2)});}return c;})()`,
            );
        // Each paragraph's lanes: its lines grouped by where each starts (its leftmost cell), the
        // lanes from the left with their line counts and left edges, and each line's first cell.
        const paragraphs = async () => {
            const cells = await layout(),
                targets = [...new Set(cells.map((c) => c.target))];
            return targets.map((target) => {
                const own = cells.filter((c) => c.target === target),
                    lines = new Map();
                for (const c of own) {
                    const key = `${c.page}:${c.line}`,
                        line = lines.get(key);
                    if (!line || c.left < line.left) lines.set(key, c);
                }
                const lanes = new Map();
                for (const c of lines.values()) {
                    const at = Math.round(c.left * 100);
                    lanes.set(at, [...(lanes.get(at) ?? []), c]);
                }
                return [...lanes.entries()]
                    .sort(([x], [y]) => x - y)
                    .map(([at, firsts]) => ({ left: at / 100, firsts }));
            });
        };
        // The ingredients (the third paragraph), the serving list's second item (the sixth) and the
        // glossary (the eighth) by lane.
        const shape = async (check) => {
            let shown;
            try {
                await b.wait(async () => {
                    shown = await paragraphs();
                    return shown.length === 9 && check(shown[2], shown[7], shown[5]);
                });
            } catch (error) {
                throw Error(
                    `${error.message}: lanes ${JSON.stringify(shown?.map((p) => p.map((l) => l.firsts.length)))}`,
                );
            }
            return shown;
        };
        const counts = (lanes) => JSON.stringify(lanes.map((l) => l.firsts.length));
        // A click at a line's first cell, read afresh (the page may have scrolled), a letter typed
        // there, then Backspace.
        const typeAt = async (pick, typed) => {
            const cell = pick(await paragraphs());
            await b.click(cell.at.x, cell.at.y);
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
            const shown = await b
                .evaluate(
                    `({action:document.querySelector(${jsHook('properties.action-error')})?.textContent,notice:document.querySelector(${jsHook('status.notice')})?.textContent,style:document.querySelector(${jsHook('edit-style.state')})?.textContent,refusal:[...document.querySelectorAll(${jsHook('edit-style.error')})].map(e=>e.textContent).join('')})`,
                )
                .catch((e) => String(e));
            throw Error(
                `${error.message}; shown ${JSON.stringify(shown)}; page errors ${JSON.stringify(b.errors)}`,
                { cause: error },
            );
        }
        async function journey() {
            stage = 'the Split paragraphs example opens in lanes';
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, 'Split paragraphs');
            await until(example);
            const opened = await shape(
                (list, glossary) => counts(list) === '[6,6]' && counts(glossary) === '[6,6,4]',
            );
            // Each lane's lines start at its top, one under another.
            for (const lane of [...opened[2], ...opened[7]])
                assert(lane.firsts.every((c, i) => !i || c.top > lane.firsts[i - 1].top));
            assert.equal(opened[2][0].firsts[0].top, opened[2][1].firsts[0].top);
            console.log(`PASS ${stage}`);

            stage = 'typing in the second lane, and below the glossary third lane';
            await typeAt(
                (shown) => shown[2][1].firsts[5],
                example.replace('Olive oil\\newline{}Salt', 'Olive oil\\newline{}XSalt'),
            );
            await typeAt(
                // The third lane's left, level with the second lane's fifth line.
                (shown) => ({
                    at: { x: shown[7][2].firsts[0].at.x, y: shown[7][1].firsts[4].at.y },
                }),
                example.replace('Winch\\newline{}Yard', 'Winch\\newline{}XYard'),
            );
            console.log(`PASS ${stage}`);

            stage =
                "a list item's lanes: each takes the item's indent, a letter lands in the second";
            {
                const item = opened[5],
                    list = opened[2];
                assert.equal(counts(item), '[2,2]');
                assert(item[0].left > list[0].left, "the item's first lane is indented");
                assert(
                    Math.abs(item[1].left - item[0].left - (list[1].left - list[0].left)) < 0.01,
                    "the item's second lane is indented as its first",
                );
                await typeAt(
                    (shown) => shown[5][1].firsts[0],
                    example.replace('{}Grated cheese', '{}XGrated cheese'),
                );
            }
            console.log(`PASS ${stage}`);

            stage = 'Up and Down follow reading order through the lanes';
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
                // The ingredients' lines in reading order, the first lane's then the second's,
                // and the paragraph after them; each lane's line found by where it starts.
                const lines = [
                    '800 g firm',
                    '400 g mussels',
                    '2 onions',
                    '3\ncloves',
                    '1 fennel',
                    '400 g tomatoes',
                    '1 pinch',
                    '2\nbay',
                    '150 ml',
                    '1 litre',
                    'Olive oil',
                    'Salt\nand',
                    'Soften the onions',
                ].map((text) => example.indexOf(text));
                assert(lines.every((at, i) => at > 0 && (!i || at > lines[i - 1])));
                const above = (shown) => shown[1][0].firsts.at(-1).at,
                    below = (shown) => shown[3][0].firsts[0].at;
                const start = await landing(above, []);
                // Down from the line above visits every lane line once, the first lane to its
                // end and then the second from its top, and leaves below them; Up retraces it,
                // the preferred x kept from the line where the walk began.
                for (let k = 1; k <= lines.length; ++k)
                    assert.equal(
                        await landing(above, Array(k).fill('ArrowDown')),
                        lines[k - 1],
                        `Down ${k}`,
                    );
                const back = [...lines.slice(0, -1).reverse(), start];
                for (let k = 1; k <= back.length; ++k)
                    assert.equal(
                        await landing(below, Array(k).fill('ArrowUp')),
                        back[k - 1],
                        `Up ${k}`,
                    );
                // Right at the end of the first lane's last line goes on to the second lane.
                assert.equal(
                    await landing((shown) => shown[2][0].firsts[5].at, ['End', 'ArrowRight']),
                    lines[6],
                );
            }
            console.log(`PASS ${stage}`);

            stage = 'Edit Style sets the ingredients Split to 3';
            const step = (await state()).cursor;
            await openEditStyle(b, 'ingredients');
            await written('split', true);
            const three = example.replace(ingredients, ingredients.replace('split: 2', 'split: 3'));
            await setStyleField(b, 'split', '3');
            await until(three);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            const third = await shape((list) => counts(list) === '[4,4,4]');
            console.log(`PASS ${stage}`);

            stage = 'Split gutter 36 points';
            await openEditStyle(b, 'ingredients');
            await written('split-gutter', true);
            const wide = three.replace('split-gutter: 6mm', 'split-gutter: 36pt');
            await setStyleField(b, 'split-gutter', '36pt');
            await until(wide);
            assert.equal((await state()).cursor, step + 2, 'one history step');
            // The lanes narrow, so the first ingredient breaks at their measure: one line more.
            await shape(
                (list) =>
                    counts(list) === '[5,5,3]' &&
                    list[1].left - list[0].left > third[2][1].left - third[2][0].left,
            );
            console.log(`PASS ${stage}`);

            stage = 'Reset removes the split';
            await openEditStyle(b, 'ingredients');
            await written('split', true);
            await resetStyleField(b, 'split');
            const single = wide.replace('split: 3, ', '');
            await until(single);
            assert.equal((await state()).cursor, step + 3, 'one history step');
            await shape((list) => counts(list) === '[12]');
            await openEditStyle(b, 'ingredients');
            await written('split', false);
            await closeEditStyle(b);
            for (const before of [wide, three, example]) {
                await click(hook('edit.undo'));
                await until(before);
            }
            assert.equal((await state()).cursor, step);
            await shape(
                (list, glossary) => counts(list) === '[6,6]' && counts(glossary) === '[6,6,4]',
            );
            assert.deepEqual(b.errors, []);
            console.log(
                'PASS split paragraphs: the example opens in lanes; typing lands in a lane line; ' +
                    'Split, Split gutter and Reset write the style, one Undo step each',
            );
        }
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
