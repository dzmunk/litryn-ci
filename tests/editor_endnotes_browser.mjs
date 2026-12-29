// Endnotes in the running editor, through visible UI and real input (the Source caret is placed by
// CodeMirror, see sourceCaret). The Endnotes example
// opens from the gallery with three marks in its text and its notes set under Notes. A letter
// typed at the start of the second note is written inside its \endnote, where the note was
// written, and Backspace removes it. Insert → Endnote writes \endnote{} at the Source caret
// with the caret between its braces; the text typed there is a new note, set under Notes with the
// others. With \endnotes gone the notes are set nowhere; Insert → Endnotes on the empty line
// collects them again. Every step checks the exact source bytes.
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
const endnotes = await fs.readFile('examples/endnotes.litryn', 'utf8');
const second = '\\endnote{The tide comes';
const corn = 'ground corn';
assert(endnotes.includes(second) && endnotes.includes(corn) && endnotes.includes('\n\\endnotes\n'));
const directory = temporaryDirectory('litryn-endnotes-');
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
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;const page=n(p+8),left=q(p+48),right=q(p+64);c.push({target:n(p),start:n(p+32),at:point(page,left+(right-left)*0.1,(q(p+56)+q(p+72))/2)});}return c;})()`,
            );
        // The edit targets in logical order, each with its first cell. The notes' bodies are the
        // story's last texts, after the Notes heading: the three notes are four paragraphs.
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
            await click(
                { endnote: hook('menu.endnote'), endnotes: hook('menu.endnotes') }[command],
            );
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
            stage = 'the Endnotes example opens with its notes set under Notes';
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, 'Endnotes');
            await until(endnotes);
            const opened = await targets();

            stage = 'a letter typed at the start of the second note is written inside it';
            const note = opened[opened.length - 3];
            await b.click(note.at.x, note.at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type('X');
            await until(endnotes.replace(second, '\\endnote{XThe tide comes'));
            await b.key('Backspace');
            await until(endnotes);
            assert.equal((await targets()).length, opened.length);

            stage = 'Insert → Endnote writes \\endnote{} at the Source caret, the caret inside';
            await openSourcePane(b);
            await ready();
            const at = endnotes.indexOf(corn) + corn.length;
            await sourceCaret(at);
            await edit('endnote');
            const empty = endnotes.slice(0, at) + '\\endnote{}' + endnotes.slice(at);
            // The empty note composes at once: its number under Notes before an empty caret line.
            await b.wait(async () => (await source()) === empty);
            await ready();
            await b.wait(async () => (await targets()).length > opened.length);
            await sourceAt(at + '\\endnote{'.length);
            await b.type('Older.');
            const added = endnotes.slice(0, at) + '\\endnote{Older.}' + endnotes.slice(at);
            await until(added);
            // The new note is set under Notes, a text target more; its mark is an object of its
            // own, and the text after it a target of its own.
            await b.wait(async () => (await targets()).length === opened.length + 3);
            await undoTo(endnotes);

            stage = 'without \\endnotes the notes are set nowhere until Insert endnotes';
            const lost = endnotes.replace('\n\\endnotes\n', '\n\n');
            const at2 = lost.lastIndexOf('\n\n') + 1;
            await sourceCaret(endnotes.indexOf('\n\\endnotes\n') + 1);
            await b.key('End', ['Shift']);
            await b.key('Backspace');
            await b.wait(async () => (await source()) === lost);
            await ready();
            await b.wait(async () => (await targets()).length === opened.length - 4);
            await sourceCaret(at2);
            await edit('endnotes');
            // They end their text: an empty paragraph follows them, a place to type after them.
            await until(endnotes.replace('\\endnotes\n}', '\\endnotes\n\n\\blankline\n}'));
            await b.wait(async () => (await targets()).length === opened.length + 1);
            assert.deepEqual(b.errors, []);
            console.log(
                'PASS endnotes: a note is typed into where it is set; Insert endnote writes ' +
                    '\\endnote{} with the caret inside; Insert endnotes collects the notes again',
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
