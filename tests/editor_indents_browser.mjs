// First and end indents in the running editor, through visible UI and real input only. The Indents
// example opens from the gallery with its first lines indented, except the first after a heading
// and the one after the pull quote, its glossary hanging, its pull quote narrowed from both sides
// and its list a step in from the block it stands in. Styles → Edit style sets the document's
// First-line indent to 12 points, `first-indent: 12pt` as typed, one Undo step; the glossary's set
// to -20mm hangs past its start indent, which the document refuses until Undo; the pull quote's End
// indent set to 0 and then inherited widens it. Properties' Indent the next paragraph, ticked on
// the pull quote, indents the paragraph after it, one Undo step. An item's Start indent there is
// its step alone, and 10mm typed moves it that far in from the block's text. A letter typed at the
// start of an indented first line keeps the indent, and Backspace restores. Every step checks the
// exact source bytes; read-only geometry from the installed packet checks where each line starts,
// in inches.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    chooseValue,
    clickExample,
    closeEditStyle,
    openEditStyle,
    resetStyleField,
    setStyleField,
    styleField,
    styleOrigin,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';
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
const indents = await fs.readFile('examples/indents.litryn', 'utf8');
const opening = 'margin: 20mm, first-indent: 6mm)';
const glossary = '\\style(glossary, start-indent: 12mm, first-indent: -12mm,';
const pull = '\\style(pull, start-indent: 15mm, end-indent: 15mm,';
assert(indents.includes(opening) && indents.includes(glossary) && indents.includes(pull));
const directory = temporaryDirectory('litryn-indents-');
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
        // A select changed with the keyboard, as a person does.
        const choose = (selector, value) => chooseValue(b, selector, value);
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
        const open = async (name, text) => {
            const at = path.join(directory, name);
            await fs.writeFile(at, text);
            await b.files(hook('file.open-input'), [at]);
            await until(text);
        };
        // Read-only oracle over the installed publication's native packet: per paragraph (edit
        // target), its cells' lines, logical offsets (story-wide) and edges, in page units (a cell's
        // top and bottom are its line's). Geometry chooses where to click; it grants nothing.
        const layout = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;const page=n(p+8),left=q(p+48),right=q(p+64),top=q(p+56),bottom=q(p+72);c.push({target:n(p),page,line:n(p+16),start:n(p+32),left,right,top,bottom,at:point(page,left+(right-left)*0.1,(top+bottom)/2)});}return c;})()`,
            );
        // Each paragraph's lines' start edges, in order, and its first cell (for clicking).
        const paragraphs = async () => {
            const cells = await layout(),
                targets = [...new Set(cells.map((c) => c.target))];
            return targets.map((target) => {
                const own = cells.filter((c) => c.target === target),
                    keys = [...new Set(own.map((c) => `${c.page}:${c.line}`))];
                return {
                    first: own.reduce((a, c) => (c.start < a.start ? c : a)),
                    starts: keys.map((key) =>
                        Math.min(
                            ...own.filter((c) => `${c.page}:${c.line}` === key).map((c) => c.left),
                        ),
                    ),
                    ends: keys.map((key) =>
                        Math.max(
                            ...own.filter((c) => `${c.page}:${c.line}` === key).map((c) => c.right),
                        ),
                    ),
                };
            });
        };
        const mm = 1 / 25.4;
        const near = (a, b, what) => assert(Math.abs(a - b) < 0.002, `${what}: ${a} against ${b}`);
        // Heading, the first after it, two more, pull, the one after it, heading, glossary × 3,
        // heading, a block's text, its two items: the two paragraphs' first lines stand `first` in
        // from the column's edge (`after` the one after the pull quote), the glossary's later lines
        // and the last block's text 12mm in, and its items `step` further.
        const drawn = async (first, after = 0, steps = [1 / 4, 1 / 4]) => {
            let shown;
            await b.wait(async () => {
                shown = await paragraphs();
                return shown.length === 14;
            });
            const edge = shown[1].starts[0];
            shown[1].starts.forEach((x, i) => near(x, edge, `first line ${i}`));
            near(shown[5].starts[0], edge + after, 'after the pull quote');
            shown[5].starts.slice(1).forEach((x, i) => near(x, edge, `after the quote ${i + 1}`));
            for (const p of [2, 3]) {
                near(shown[p].starts[0], edge + first, `paragraph ${p} first line`);
                shown[p].starts
                    .slice(1)
                    .forEach((x, i) => near(x, edge, `paragraph ${p} line ${i + 1}`));
            }
            for (const p of [7, 8, 9]) {
                near(shown[p].starts[0], edge, `glossary ${p} first line`);
                shown[p].starts
                    .slice(1)
                    .forEach((x, i) => near(x, edge + 12 * mm, `glossary ${p} line ${i + 1}`));
            }
            near(shown[11].starts[0], edge + 12 * mm, 'the text of the last block');
            steps.forEach((step, i) =>
                near(shown[12 + i].starts[0], edge + 12 * mm + step, `its item ${i + 1}`),
            );
            return shown;
        };
        // The pull quote's lines stay within its indents: `end` from the right edge.
        const quoted = async (end) => {
            const shown = await paragraphs(),
                // The column's edge, which the second paragraph's full lines reach: no letter of the
                // first one's does (a line ends in a hyphen, another short of it).
                right = Math.max(...shown[2].ends);
            shown[4].starts.forEach((x) => assert(x >= shown[1].starts[0] + 15 * mm - 0.002));
            shown[4].ends.forEach((x) => assert(x <= right - end + 0.002));
            return shown;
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
                    `({action:document.querySelector(${jsHook('properties.action-error')})?.textContent,notice:document.querySelector(${jsHook('status.notice')})?.textContent,refusal:[...document.querySelectorAll(${jsHook('edit-style.error')})].map(e=>e.textContent).join('')})`,
                )
                .catch((e) => String(e));
            throw Error(
                `${error.message}; shown ${JSON.stringify(shown)}; page errors ${JSON.stringify(b.errors)}`,
                { cause: error },
            );
        }
        async function journey() {
            stage = 'the Indents example opens with its indents drawn';
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, 'Indents');
            await until(indents);
            await drawn(6 * mm);
            await quoted(15 * mm);

            stage = "Edit Style sets the document's first-line indent to 12 points";
            await openEditStyle(b, '#document');
            assert.equal(await styleOrigin(b, 'first-indent'), 'Written on this style');
            const twelve = indents.replace(opening, 'margin: 20mm, first-indent: 12pt)');
            const step = (await state()).cursor;
            await setStyleField(b, 'first-indent', '12pt');
            await until(twelve);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await drawn(1 / 6);
            await closeEditStyle(b);
            await click(hook('edit.undo'));
            await until(indents);
            await drawn(6 * mm);

            // Its paragraphs' call stands as its bytes, a problem (3302), until Undo.
            stage = 'a first line hanging past its start indent is a problem until Undo';
            await openEditStyle(b, 'glossary');
            await setStyleField(b, 'first-indent', '-20mm');
            const hanging = indents.replace(glossary, glossary.replace('-12mm', '-20mm'));
            await b.wait(async () => (await source()) === hanging);
            await b.wait(async () => (await state()).problems?.some((p) => p.code === 3302));
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await closeEditStyle(b);
            await click(hook('edit.undo'));
            await until(indents);
            await drawn(6 * mm);

            stage = "the pull quote's end indent set to 0, then reset";
            await openEditStyle(b, 'pull');
            assert.equal(await styleOrigin(b, 'end-indent'), 'Written on this style');
            await setStyleField(b, 'end-indent', '0');
            const zero = indents.replace(pull, pull.replace('end-indent: 15mm', 'end-indent: 0pt'));
            await until(zero);
            await quoted(0);
            await openEditStyle(b, 'pull');
            await resetStyleField(b, 'end-indent');
            const inherited = indents.replace(pull, pull.replace(' end-indent: 15mm,', ''));
            await until(inherited);
            await openEditStyle(b, 'pull');
            assert.notEqual(await styleOrigin(b, 'end-indent'), 'Written on this style');
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${JSON.stringify(styleField('end-indent'))}).value`,
                ),
                '',
            );
            await quoted(0);
            await closeEditStyle(b);
            await click(hook('edit.undo'));
            await until(zero);
            await click(hook('edit.undo'));
            await until(indents);
            await quoted(15 * mm);

            // The pull quote's style says false; ticked, the quote's own option says true.
            stage = 'Indent the next paragraph, ticked on the pull quote, indents the one after it';
            const tick = `${hookKey('paragraph.field', 'indent-after')} input`;
            const quote = (await drawn(6 * mm))[4].first;
            await b.click(quote.at.x, quote.at.y);
            await b.reveal(tick);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(tick)});return !!e&&!e.disabled&&!e.checked&&!e.indeterminate&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            const ticked = (await state()).cursor;
            await b.clickElement(tick);
            const indented = indents.replace(
                '\\block(pull){',
                '\\block(pull, indent-after: true){',
            );
            await until(indented);
            assert.equal((await state()).cursor, ticked + 1, 'one history step');
            await drawn(6 * mm, 6 * mm);
            await click(hook('edit.undo'));
            await until(indents);
            await drawn(6 * mm);

            stage = "an item's Start indent is its step from the text it stands in";
            const start = `${hookKey('paragraph.field', 'start-indent')} input`;
            const item = (await drawn(6 * mm))[12].first;
            await b.click(item.at.x, item.at.y);
            await b.wait(() =>
                b.evaluate(
                    `(e=>!!e&&e.value===''&&e.placeholder==='18')(document.querySelector(${JSON.stringify(start)}))`,
                ),
            );
            await fill(start, '10mm');
            await b.key('Enter');
            await until(indents.replace('\\item{take', '\\item(start-indent: 10mm){take'));
            await drawn(6 * mm, 0, [10 * mm, 1 / 4]);
            await click(hook('edit.undo'));
            await until(indents);

            stage = 'a letter typed at an indented first line keeps the indent';
            const before = (await drawn(6 * mm))[2].first;
            await b.click(before.at.x, before.at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type('A');
            const typed = indents.replace('\n\nBoats leave', '\n\nABoats leave');
            await until(typed);
            await drawn(6 * mm);
            await b.key('Backspace');
            await until(indents);
            await drawn(6 * mm);
            assert.deepEqual(b.errors, []);
            console.log(
                'PASS indents draw; First-line indent sets 12 points and a hanging one is refused ' +
                    'until Undo; End indent sets 0 and inherits; Indent the next paragraph indents ' +
                    "the one after the quote; an item's Start indent is its step from the block " +
                    'round it; typing keeps the first line indented',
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
