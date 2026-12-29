// Footnotes in the running editor, through visible UI and real input (the Source caret is placed by
// CodeMirror, see sourceCaret). The Footnotes example opens from the gallery with four marks in
// its text and each note at the foot of the page holding its mark. A letter typed at the start of
// the second note is written inside its \footnote, and Backspace removes it. The first note opens
// with a drop cap: a letter typed before it is written inside its \block and is the cap, both
// lines at the first page's foot. The fourth note ends with a paragraph in two lanes: a letter
// typed before "Flood" in its second lane is written inside its \block, the lanes at the second
// page's foot. A word selected just
// after the first mark and deleted goes, the mark kept, one Undo step. Ctrl+A in a note takes that
// note's text alone, in the text all of the text, and a drag from the text into the notes stays in
// the text. The third note,
// too long for the first page's foot, begins there with its mark and ends at the second page's,
// before the fourth. Insert → Footnote writes \footnote{} at the Source caret with the
// caret between its braces; the text typed there is a new note at the foot. Every step checks the
// exact source bytes.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { openSourcePane, clickExample, withEditorBrowser } from './editor_browser_driver.mjs';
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
const footnotes = await fs.readFile('examples/footnotes.litryn', 'utf8');
const second = '\\footnote{The tide comes';
const first = '\\block(initial){The';
const tides = '\\block(tides){Spring tide';
const corn = 'ground corn';
assert(footnotes.includes(second) && footnotes.includes(first) && footnotes.includes(corn));
const directory = temporaryDirectory('litryn-footnotes-');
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
        const undoTo = async (expected) => {
            for (let i = 0; i < 20 && (await source()) !== expected; i++) {
                const before = (await state()).cursor;
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).cursor !== before);
            }
            await until(expected);
        };
        // Read-only oracle over the installed publication's native packet: each text cell's edit
        // target and logical start, with its point on screen. Geometry chooses where to click; it
        // grants nothing.
        const layout = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;const page=n(p+8),left=q(p+48),right=q(p+64);c.push({target:n(p),start:n(p+32),page,at:point(page,left+(right-left)*0.1,(q(p+56)+q(p+72))/2)});}return c;})()`,
            );
        // The edit targets in logical order, each with its first cell. The notes' bodies are the
        // story's last texts, one paragraph each but the fourth's two, its hours in lanes last.
        const targets = async () => {
            const cells = await layout();
            const ids = [...new Set(cells.map((c) => c.target))];
            return ids
                .map((target) =>
                    cells
                        .filter((c) => c.target === target)
                        .reduce((a, c) => (c.start < a.start ? c : a)),
                )
                .sort((x, y) => x.start - y.start);
        };
        // The Source caret at a byte offset. Clicking a position far down the Source does not land
        // reliably in Firefox once it scrolls, so the editor is focused by a click in its
        // visible middle and the caret is placed by CodeMirror, as the arrow keys would place it.
        const sourceCaret = async (offset) => {
            await b.clickElement('.cm-scroller', { x: 40 });
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector('.cm-content').contains(document.activeElement)`,
                ),
            );
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${offset}},scrollIntoView:true});v.focus()})()`,
            );
            await sourceAt(offset);
        };
        const sourceAt = (offset) =>
            b.wait(() =>
                b.evaluate(
                    `(()=>{const s=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return s.empty&&s.head===${offset}})()`,
                ),
            );
        const edit = async (command) => {
            await click(hook('menu.edit'));
            await click({ footnote: hook('menu.footnote') }[command]);
        };

        await b.viewport(1280, 800);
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
                    `({notice:document.querySelector(${jsHook('status.notice')})?.textContent})`,
                )
                .catch((e) => String(e));
            throw Error(
                `${error.message}; shown ${JSON.stringify(shown)}; page errors ${JSON.stringify(b.errors)}`,
                { cause: error },
            );
        }
        async function journey() {
            stage = "the Footnotes example opens with its notes at the pages' feet";
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, 'Footnotes');
            await until(footnotes);
            const opened = await targets();
            const notePages = async (target) =>
                [
                    ...new Set(
                        (await layout()).filter((c) => c.target === target).map((c) => c.page),
                    ),
                ].sort();
            // Notes 1 and 2 at the first page's foot; note 3 begins there, with its mark, and
            // its last lines are carried to the second page's foot, before note 4 and its lanes.
            assert.deepEqual(await notePages(opened[opened.length - 5].target), [0]);
            assert.deepEqual(await notePages(opened[opened.length - 4].target), [0]);
            assert.deepEqual(await notePages(opened[opened.length - 3].target), [0, 1]);
            assert.deepEqual(await notePages(opened[opened.length - 2].target), [1]);
            assert.deepEqual(await notePages(opened[opened.length - 1].target), [1]);

            stage = 'a letter typed at the start of the second note is written inside it';
            const note = opened[opened.length - 4];
            await b.click(note.at.x, note.at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type('X');
            await until(footnotes.replace(second, '\\footnote{XThe tide comes'));
            await b.key('Backspace');
            await until(footnotes);
            assert.equal((await targets()).length, opened.length);

            stage = "a letter typed before the first note's drop cap is written inside it";
            // Its cap stands first in its first line: a click at that cell's left is before it.
            // Read again: the edits above may have scrolled the page since it opened.
            const capped = (await targets()).at(-5);
            await b.click(capped.at.x, capped.at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type('W');
            await until(footnotes.replace(first, '\\block(initial){WThe'));
            // The new first letter is the cap; its two lines stay at the first page's foot.
            assert.deepEqual(await notePages(capped.target), [0]);
            await b.key('Backspace');
            await until(footnotes);

            stage = "a letter typed in the fourth note's second lane is written inside its block";
            // The lanes' paragraph's cell at "Flood", read afresh: its offset from the paragraph's
            // start is its offset in the block's text, which holds no command before it.
            const laned = (await targets()).at(-1);
            const body = footnotes.slice(footnotes.indexOf(tides) + '\\block(tides){'.length);
            const floodCell = async () =>
                (await layout()).find(
                    (c) =>
                        c.target === laned.target &&
                        c.start === laned.start + body.indexOf('Flood'),
                );
            // The second page's foot is below the preview: scrolled to the preview's middle.
            const below = await floodCell();
            assert(below, 'the cell at "Flood"');
            const scrolled = await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.scrollingElement.scrollTop`,
            );
            await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),r=f.getBoundingClientRect();f.contentDocument.scrollingElement.scrollBy(0,Math.round(${below.at.y}-(r.y+r.height/2)));})()`,
            );
            let flood;
            await b.wait(async () => {
                flood = await floodCell();
                return flood.at.y > 0 && flood.at.y < 760;
            });
            const firstLane = Math.min(
                ...(await layout()).filter((c) => c.target === laned.target).map((c) => c.at.x),
            );
            assert(flood.at.x > firstLane, '"Flood" stands in the second lane');
            await b.click(flood.at.x, flood.at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type('X');
            await until(footnotes.replace('one hour.\nFlood:', 'one hour.\nXFlood:'));
            assert.deepEqual(await notePages(laned.target), [1]);
            await b.key('Backspace');
            await until(footnotes);
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.scrollingElement.scrollTop=${scrolled}`,
            );

            stage = 'a word deleted just after the first mark goes, the mark kept, one Undo step';
            // The text after note 1's mark, " with no other power…", is the first target after the
            // heading's and the text's before the mark that has a second cell (the mark, an object,
            // is a target of one cell). A click on that second cell puts the caret before "with",
            // inside that text, and "with " is selected from there.
            const cells = await layout();
            const after = opened
                .slice(2)
                .map((t) => cells.find((c) => c.target === t.target && c.start === t.start + 1))
                .find(Boolean);
            assert(after, 'the text after the first mark');
            await b.click(after.at.x, after.at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            for (let i = 0; i < 'with '.length; i++) await b.key('ArrowRight', ['Shift']);
            const deleting = (await state()).cursor;
            await b.key('Delete');
            await until(footnotes.replace('1793.}} with no', '1793.}} no'));
            assert.equal((await state()).cursor, deleting + 1, 'one history step');
            await undoTo(footnotes);

            // Where the text after the first note's mark begins, read again after each change.
            const inText = async () =>
                (await layout()).find((c) => c.target === after.target && c.start === after.start)
                    .at;
            const clickAt = async (at) => {
                await b.click(at.x, at.y);
                await b.wait(() =>
                    preview(`?.selectionState()`).then(
                        (s) => s?.nativeSelection?.collapsed === true,
                    ),
                );
            };
            stage = 'Ctrl+A in a note takes its text alone, and in the text all of it';
            await clickAt((await targets()).at(-4).at);
            await b.key('a', ['Control']);
            await b.type('N');
            await until(footnotes.replace(/\\footnote\{The tide comes[^}]*\}/, '\\footnote{N}'));
            await undoTo(footnotes);
            await clickAt(await inText());
            await b.key('a', ['Control']);
            await b.key('Delete');
            await until(`${footnotes.slice(0, footnotes.indexOf('The tide mill'))}}\n}\n`);
            await undoTo(footnotes);

            stage = 'a drag from the text into the notes selects text alone';
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.scrollingElement.scrollTop=${scrolled}`,
            );
            const pressed = await inText();
            await clickAt(pressed);
            await b.clicks(pressed.x, pressed.y, { to: (await targets()).at(-4).at });
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === false),
            );
            await b.key('Delete');
            await b.wait(async () => (await source()) !== footnotes);
            await ready();
            const kept = await source();
            const from = footnotes.indexOf('with no other');
            const to = footnotes.length - (kept.length - from);
            assert.equal(kept, footnotes.slice(0, from) + footnotes.slice(to));
            // Past the second note's mark, on the page's last lines, and in no note.
            assert(to > footnotes.indexOf('fortnight the work'), 'to the last lines of the text');
            const mark = footnotes.lastIndexOf('\\footnote{', to);
            assert(footnotes.slice(mark, to).includes('}'), "the drag's end is in no note");
            await undoTo(footnotes);

            stage = 'Insert → Footnote writes \\footnote{} at the Source caret, the caret inside';
            await openSourcePane(b);
            await ready();
            const at = footnotes.indexOf(corn) + corn.length;
            await sourceCaret(at);
            await edit('footnote');
            const empty = footnotes.slice(0, at) + '\\footnote{}' + footnotes.slice(at);
            // The empty note composes at once: its number at the foot before an empty caret line.
            await b.wait(async () => (await source()) === empty);
            await ready();
            await b.wait(async () => (await targets()).length > opened.length);
            await sourceAt(at + '\\footnote{'.length);
            await b.type('Older.');
            const added = footnotes.slice(0, at) + '\\footnote{Older.}' + footnotes.slice(at);
            await until(added);
            // The new note is set at the foot, a text target more, and its mark, an object and a
            // target of its own, splits the text after "corn" into a target of its own.
            await b.wait(async () => (await targets()).length === opened.length + 3);
            await undoTo(footnotes);
            assert.deepEqual(b.errors, []);
            console.log(
                "PASS footnotes: notes at their pages' feet, a long one carried to the next " +
                    'page; a note is typed into where it is set, before its drop cap and in ' +
                    'its lanes too; ' +
                    'Insert footnote writes ' +
                    '\\footnote{} with the caret inside',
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
