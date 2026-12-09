// First-line styles in the running editor, through visible UI and real input only. The First-line
// styles example opens from the gallery with each opening's first line in small capitals, wherever
// the measure ends it. Type › Edit Style names another style for the opening's first line,
// `first-line-style: capital` (colour alone, so the first line holds the text's own widths and
// ends elsewhere), one Undo step; Reset in its mark's menu removes it. A word typed at the start of the
// opening keeps the first line styled and moves its break, and Backspace restores. Every step
// checks the exact source bytes; read-only geometry from the installed packet checks where the
// opening's second line starts, a logical offset.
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
    resetStyleField,
    setStyleField,
    styleOrigin,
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
const example = await fs.readFile('examples/first-line.litryn', 'utf8');
const opening = '\\style(opening, first-line-style: smallcaps)';
assert(example.includes(opening));
const directory = temporaryDirectory('litryn-first-line-');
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
        // Where a paragraph's second line starts: the least logical offset on its second line.
        const second = async (index) => {
            let shown;
            await b.wait(async () => {
                const cells = await layout(),
                    targets = [...new Set(cells.map((c) => c.target))];
                if (targets.length < 6) return false;
                const own = cells.filter((c) => c.target === targets[index]),
                    keys = [...new Set(own.map((c) => `${c.page}:${c.line}`))];
                if (keys.length < 2) return false;
                shown = {
                    first: own.reduce((a, c) => (c.start < a.start ? c : a)),
                    break: Math.min(
                        ...own.filter((c) => `${c.page}:${c.line}` === keys[1]).map((c) => c.start),
                    ),
                };
                return true;
            });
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
                    `({action:document.querySelector(${jsHook('properties.action-error')})?.textContent,notice:document.querySelector(${jsHook('status.notice')})?.textContent,style:document.querySelector(${jsHook('edit-style.state')})?.textContent,refusal:[...document.querySelectorAll(${jsHook('edit-style.error')})].map(e=>e.textContent).join('')})`,
                )
                .catch((e) => String(e));
            throw Error(
                `${error.message}; shown ${JSON.stringify(shown)}; page errors ${JSON.stringify(b.errors)}`,
                { cause: error },
            );
        }
        async function journey() {
            stage = 'the First-line styles example opens with its openings set';
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, 'First-line styles');
            await until(example);
            const small = (await second(1)).break;
            assert(small > 0);

            stage = "Edit Style names capital for the opening's first line";
            await openEditStyle(b, 'opening');
            assert.equal(await styleOrigin(b, 'first-line-style'), 'Written on this style');
            const capital = example.replace(opening, '\\style(opening, first-line-style: capital)');
            const step = (await state()).cursor;
            await setStyleField(b, 'first-line-style', 'capital');
            await until(capital);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            // In the text's own widths the first line holds more words than in small capitals.
            const plain = (await second(1)).break;
            assert(plain > small, `${plain} against ${small}`);
            await openEditStyle(b, 'opening');
            await resetStyleField(b, 'first-line-style');
            const inherited = example.replace(opening, '\\style(opening)');
            await until(inherited);
            await openEditStyle(b, 'opening');
            await b.wait(
                async () => (await styleOrigin(b, 'first-line-style')) !== 'Written on this style',
            );
            await closeEditStyle(b);
            await click(hook('edit.undo'));
            await until(capital);
            await click(hook('edit.undo'));
            await until(example);
            assert.equal((await second(1)).break, small);

            stage = 'a word typed at the opening moves its first line';
            const start = (await second(1)).first;
            await b.click(start.at.x, start.at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.key('Home');
            await b.type('So ');
            const typed = example.replace('\\block(opening){When', '\\block(opening){So When');
            await until(typed);
            const moved = (await second(1)).break;
            assert(moved > 0);
            for (let i = 0; i < 3; i++) await b.key('Backspace');
            await until(example);
            assert.equal((await second(1)).break, small);
            assert.deepEqual(b.errors, []);
            console.log(
                'PASS first-line styles draw; First line style names capital, one Undo step, and ' +
                    'inherits; typing at the opening recomposes its first line',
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
