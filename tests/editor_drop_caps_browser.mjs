// Drop caps and Edit Style in the running editor, through visible UI and real input only.
// Edit Style edits a style that sets tab stops, a paragraph field above the eighth, as it edits one
// in a document without them: the document shows current pages and Edit Style edits its styles;
// its Writing direction sets the tabbed costs right to left, and Hebrew tabbed rows compose; a
// right-to-left drop cap is deepened through Edit Style.
// The Drop caps example opens from the gallery with its caps drawn; Type › Edit Style sets the
// opening style's Drop cap to 2, writing `drop-cap: 2`, one Undo step, and Reset in its mark's menu
// removes it; typing before the cap in Pages makes the new letter the cap. Every step checks the
// exact source bytes; read-only geometry from the installed packet checks which lines stand beside
// each cap and that the paragraph after a one-line capped paragraph starts below the cap, and the
// page canvas shows the cap style's colour only while there is a cap.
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
// The control: a style with no tab stops takes the same edit.
const plain = [
    '\\style(basic, font-family: "Tinos", font-size: 11pt)',
    '\\document(style: basic, size: a5, margin: 20mm)',
    '\\style(programme, space-after: 6pt)',
    '',
    '\\paginate(guide){',
    '\\block(programme){9:00 The weir}',
    '}',
    '',
].join('\n');
const tabs = await fs.readFile('examples/tabs.litryn', 'utf8');
const writingDirection = await fs.readFile('examples/writing-direction.litryn', 'utf8');
const caps = await fs.readFile('examples/drop-caps.litryn', 'utf8');
const opening = '\\style(opening, drop-cap: 3, drop-cap-style: capital)';
assert(caps.includes(opening));
const directory = temporaryDirectory('litryn-drop-caps-');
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
        const open = async (name, text) => {
            const at = path.join(directory, name);
            await fs.writeFile(at, text);
            await b.files(hook('file.open-input'), [at]);
            await until(text);
        };
        // One Edit Style field set, then the dialog closed: exactly one history step, and one
        // Undo restores.
        const styled = async (before, after, name, value) => {
            const step = (await state()).cursor;
            await setStyleField(b, name, value);
            await until(after);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await closeEditStyle(b);
            await click(hook('edit.undo'));
            await until(before);
            assert.equal((await state()).cursor, step, 'one Undo step');
        };
        // Read-only oracle over the installed publication's native packet: per paragraph (edit
        // target), its cells' lines, logical offsets (story-wide) and edges, in page units (a cell's
        // top and bottom are its line's). Geometry chooses where to click; it grants nothing.
        const layout = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;const page=n(p+8),left=q(p+48),right=q(p+64),top=q(p+56),bottom=q(p+72);c.push({target:n(p),page,line:n(p+16),start:n(p+32),left,right,top,bottom,at:point(page,left+(right-left)*0.1,(top+bottom)/2)});}return c;})()`,
            );
        // Each paragraph's cap depth: 1 plus its lines after the first that start at or past the
        // right edge of the paragraph's first letter (a cap's lines start after it; others at the
        // edge, left of that letter's right side), and whether that first letter is wide.
        const paragraphs = async () => {
            const cells = await layout(),
                targets = [...new Set(cells.map((c) => c.target))];
            return targets.map((target) => {
                const own = cells.filter((c) => c.target === target),
                    first = own.reduce((a, c) => (c.start < a.start ? c : a)),
                    lines = [...new Set(own.map((c) => `${c.page}:${c.line}`))].map((key) =>
                        Math.min(
                            ...own.filter((c) => `${c.page}:${c.line}` === key).map((c) => c.left),
                        ),
                    ),
                    widths = own.map((c) => c.right - c.left).sort((x, y) => x - y);
                let depth = 1;
                while (depth < lines.length && lines[depth] >= first.right - 1e-6) depth++;
                return {
                    first,
                    depth,
                    lines: lines.length,
                    tops: [...new Set(own.map((c) => c.top))].sort((x, y) => x - y),
                    wide: first.right - first.left > 3 * widths[widths.length >> 1],
                };
            });
        };
        // Heading, opening, plain, chapter, "A short one.", plain: the caps' depths.
        const depths = async (expected) => {
            let shown;
            try {
                await b.wait(async () => {
                    shown = await paragraphs();
                    return JSON.stringify(shown.map((p) => p.depth)) === JSON.stringify(expected);
                });
            } catch (error) {
                throw Error(`${error.message}: depths ${JSON.stringify(shown)}`);
            }
            shown.forEach((p, i) =>
                assert.equal(p.wide, expected[i] > 1 || (i === 4 && expected[1] > 1), `cap ${i}`),
            );
            // "A short one." is one line; the paragraph after it starts below its cap's lines.
            const pitch = shown[1].tops[1] - shown[1].tops[0],
                below = (shown[5].tops[0] - shown[4].tops[0]) / pitch;
            assert(below >= expected[1] - 1e-6 && below < expected[1] + 1, `below ${below}`);
            return shown;
        };
        // The capital style's colour, rgb(150, 40, 30), paints the caps and nothing else: pixels
        // of the page canvas in that colour.
        const red = () =>
            b.evaluate(
                `(()=>{const c=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('canvas'),x=c.getContext('2d'),d=x.getImageData(0,0,c.width,c.height).data;let n=0;for(let i=0;i<d.length;i+=4)if(Math.abs(d[i]-150)<=2&&Math.abs(d[i+1]-40)<=2&&Math.abs(d[i+2]-30)<=2)n++;return n})()`,
            );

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
            // What the person sees: the messages and Edit Style's status and refusals.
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
            stage = 'Edit Style edits a style in a document without tab stops';
            await open('plain.litryn', plain);
            await openEditStyle(b, 'programme');
            await written('orphans', false);
            await styled(
                plain,
                plain.replace('(programme, space-after', '(programme, orphans: 2, space-after'),
                'orphans',
                '2',
            );
            console.log(`PASS ${stage}`);

            stage = 'Edit Style edits a style in a document whose styles set tab stops';
            await open('tabs.litryn', tabs);
            await openEditStyle(b, 'programme');
            await written('orphans', false);
            await styled(
                tabs,
                tabs.replace(
                    '\\style(programme, tab-stops: [18mm, 55mm])',
                    '\\style(programme, orphans: 2, tab-stops: [18mm, 55mm])',
                ),
                'orphans',
                '2',
            );
            console.log(`PASS ${stage}`);

            // Right-to-left tabs (LANGUAGE §4, §6): the costs' stops, a centre and a decimal one,
            // measured from the right edge; then the Writing direction example, whose Hebrew
            // timetable rows (tabs between Hebrew text, refused before) compose.
            stage = "Edit Style's Direction sets tabbed rows right to left";
            await openEditStyle(b, 'costs');
            await styled(
                tabs,
                tabs.replace(
                    '\\style(costs, tab-stops:',
                    '\\style(costs, direction: rtl, tab-stops:',
                ),
                'direction',
                '2',
            );
            await open('writing-direction.litryn', writingDirection);
            console.log(`PASS ${stage}`);

            // Its welcome's drop cap stands at the right edge (LANGUAGE §4): Edit Style deepens
            // it to three lines, one history step, and Undo restores two.
            stage = 'Edit Style deepens a right-to-left drop cap';
            await openEditStyle(b, 'welcome');
            await written('drop-cap', true);
            await styled(
                writingDirection,
                writingDirection.replace(
                    '\\style(welcome, drop-cap: 2)',
                    '\\style(welcome, drop-cap: 3)',
                ),
                'drop-cap',
                '3',
            );
            console.log(`PASS ${stage}`);

            stage = 'the Drop caps example opens with its caps drawn';
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, 'Drop caps');
            await until(caps);
            const drawn = await depths([1, 3, 1, 2, 1, 1]);
            assert((await red()) > 100, 'the cap is in the capital style');
            // The first line holds the cap: its next letter starts after it.
            const line1 = (await layout()).find(
                (c) => c.target === drawn[1].first.target && c.start === drawn[1].first.start + 1,
            );
            assert.equal(line1.line, drawn[1].first.line);
            assert(
                line1.left >= drawn[1].first.right - 1e-6,
                'the first line starts after the cap',
            );

            stage = 'Edit Style shows the declared drop cap and sets it to 2';
            await openEditStyle(b, 'opening');
            await written('drop-cap', true);
            const two = caps.replace(opening, opening.replace('drop-cap: 3', 'drop-cap: 2'));
            const step = (await state()).cursor;
            await setStyleField(b, 'drop-cap', '2');
            await until(two);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await depths([1, 2, 1, 2, 1, 1]);

            stage = 'Reset removes the drop cap';
            await openEditStyle(b, 'opening');
            await written('drop-cap', true);
            await resetStyleField(b, 'drop-cap');
            const none = caps.replace(opening, '\\style(opening, drop-cap-style: capital)');
            await until(none);
            assert.equal((await state()).cursor, step + 2, 'one history step');
            await openEditStyle(b, 'opening');
            await written('drop-cap', false);
            await depths([1, 1, 1, 2, 1, 1]);
            assert.equal(await red(), 0, 'no cap, so nothing in the capital style');

            stage = 'Undo restores each step';
            await closeEditStyle(b);
            await click(hook('edit.undo'));
            await until(two);
            await click(hook('edit.undo'));
            await until(caps);
            assert.equal((await state()).cursor, step);
            const restored = await depths([1, 3, 1, 2, 1, 1]);

            stage = 'a letter typed before the cap becomes the cap';
            const cap = restored[1].first;
            await b.click(cap.at.x, cap.at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type('W');
            const typed = caps.replace('\\block(opening){Once', '\\block(opening){WOnce');
            await until(typed);
            const w = await depths([1, 3, 1, 2, 1, 1]);
            const o = (await layout()).find(
                (c) => c.target === w[1].first.target && c.start === w[1].first.start + 1,
            );
            assert.equal(o.line, w[1].first.line);
            assert(o.left >= w[1].first.right - 1e-6, 'the O joins the first line after the cap');

            stage = 'Backspace makes the O the cap again';
            await b.key('Backspace');
            await until(caps);
            await depths([1, 3, 1, 2, 1, 1]);
            assert.deepEqual(b.errors, []);
            console.log(
                'PASS a style with tab stops edits in Edit Style; drop caps draw, Drop cap sets 2 and ' +
                    'Reset removes it, one Undo step each; a letter typed before the cap ' +
                    'becomes the cap',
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
