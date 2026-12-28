// Tables in the running editor, through visible UI and real input only. The Tables example opens
// from the gallery with each row's cells side by side: read-only geometry from the installed
// packet shows that a row's cells share their first line's top and stand left to right, and that
// the next row starts below them. Typing in a cell writes into that cell's text, a `|` typed there
// is written `\|`, Backspace and Delete delete in the cell, Backspace at its start does nothing,
// and Undo restores each step; Left from a cell's start stands at the end of the cell before and
// Right comes back, a letter typed at each going into that cell, and Ctrl+Left and Ctrl+Right cross
// it by words;
// Bold over a word of a cell writes \strong{…} inside it, Enter there writes \newline, and a
// cell's whole text deleted writes it \cell{}, whose caret takes the next letter. Insert → Table… on an empty Source line writes
// a table of the given columns and rows, whose cells are then typed into in the page. The Outline
// lists each table by its number and caption. Table 7 breaks between its rows across columns and
// onto the last page: there its header row is painted again above the first body row (paint the
// packet has no text for), and a click on it takes no caret. Keys typed rapidly after an edit,
// in a document whose list of tables reads page numbers, land once each and in order. Outline →
// List of tables writes a list of the tables on an empty Source line. Table 5's gauge headings are
// turned cells: a click on one places a caret turned with its text (across the page, its text running
// up), typing writes into that cell and Enter a \newline there, each undone in one step (the
// header row has no min-height: it is as deep as its longest turned line), a key typed at once
// after Enter at its text's end lands on the empty turned line that opens, Backspace there (as on
// the empty line Enter opens at an upright cell's end) takes that break back, a turned cell
// spanning two rows takes a turned caret and typing too, and Delete before the picture in its
// line removes it, Strike over a turned heading writes
// \strike{} there and its line is painted turned with it, a letter typed in the second of Table
// 6's lanes in a cell is written there, and Edit → Turn table cell… with
// the Source caret in one writes its rotation, undone in one step. Ctrl+K over words of two cells is
// refused in words, the selection kept. Every step checks the exact source bytes.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    clickExample,
    withEditorBrowser,
    openSourcePane,
    closeSourcePane,
    answerAsks,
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
const tables = await fs.readFile('examples/tables.litryn', 'utf8');
const cell = '\\row{06:12 | 2.4 m | High water at the outer wall}';
assert(tables.includes(cell));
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
        // A caret can already enable the button. Wait for the range and its format queries.
        const selectionReady = async () => {
            await b.wait(() => preview('.selectionState().nativeSelection?.collapsed===false'));
            await ready();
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
        // Read-only oracle over the installed publication's native packet: per glyph cell, its
        // edit target (one per paragraph, so one per table cell), page, line, logical start and
        // edges in page units. Geometry chooses where to click; it grants nothing.
        const layout = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&1026)continue;const page=n(p+8),left=q(p+48),right=q(p+64),top=q(p+56),bottom=q(p+72);c.push({target:n(p),page,line:n(p+16),start:n(p+32),left,right,top,bottom,at:point(page,left+(right-left)*0.1,(top+bottom)/2)});}return c;})()`,
            );
        // (Upright cells only: a turned cell (flag 1024) keeps its unturned geometry, which stands
        // nowhere on the page.)
        // Each edit target's first glyph cell, in target order.
        const paragraphs = async () => {
            const cells = await layout();
            return [...new Set(cells.map((c) => c.target))].map((target) =>
                cells
                    .filter((c) => c.target === target)
                    .reduce((a, c) => (c.start < a.start ? c : a)),
            );
        };
        // Edit targets (one per Text) whose first glyphs share a top, each on a line of its own,
        // stand side by side (a field in prose, a \ref's label, is a target of its own on its
        // text's line). Table 1's header row and next two rows are the only lines with three:
        // those rows' cells, left to right, each row below the one before.
        const rows = async () => {
            const firsts = await paragraphs();
            const byTop = new Map();
            for (const c of firsts) {
                const key = `${c.page}:${c.top.toFixed(6)}`;
                byTop.set(key, [...(byTop.get(key) ?? []), c]);
            }
            // Table 1 is on the first page; the page in columns after it holds Table 3.
            const first = Math.min(...firsts.map((c) => c.page));
            const triples = [...byTop.values()]
                .filter(
                    (g) =>
                        g.length === 3 &&
                        g[0].page === first &&
                        new Set(g.map((c) => c.line)).size === 3,
                )
                .sort((x, y) => x[0].page - y[0].page || x[0].top - y[0].top);
            assert.equal(triples.length, 3, JSON.stringify(firsts));
            triples.forEach((g, row) => {
                g.sort((x, y) => x.left - y.left);
                assert(g[0].left < g[1].left && g[1].left < g[2].left, 'left to right');
                if (row) assert(g[0].top > triples[row - 1][0].top + 1e-6, 'below');
            });
            return triples.flat();
        };
        // A point on a Source line standing in the pane's view, clear of its gutter: Source renders
        // only the lines near its view, so the first rendered line may lie above it, and the pane
        // may be scrolled sideways to a long line's end.
        const visibleSourceLine = `(first)=>{const s=document.querySelector('.cm-scroller'),v=s.getBoundingClientRect(),g=s.querySelector('.cm-gutters'),left=Math.max(v.left,g?g.getBoundingClientRect().right:v.left)+10;for(const line of document.querySelectorAll('.cm-line')){const r=line.getBoundingClientRect(),x=Math.max(r.left,left);if(r.top>=v.top&&r.bottom<=v.bottom&&r.height>0&&x<Math.min(r.right,v.right))return{x,y:r.y+r.height/2,within:line};}return null}`;
        // The Source caret at the end of the source's last paragraph, by keyboard as a person
        // moves it: a click in Source, Ctrl+End to the empty last line, up past the closing brace
        // and End.
        const sourceCaretAtLastLine = async (offset) => {
            await openSourcePane(b);
            await b.clickAt(visibleSourceLine);
            await b.key('End', ['Control']);
            await b.key('ArrowUp');
            await b.key('ArrowUp');
            await b.key('End');
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const s=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return s.empty&&s.head===${offset}})()`,
                ),
            );
        };
        const typeAt = async (at, text) => {
            await b.click(at.x, at.y);
            await b.wait(() =>
                preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
            );
            await b.type(text);
        };

        await b.viewport(1280, 900);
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
        await b.evaluate(answerAsks('2 x 3'));
        await b.wait(() =>
            b.evaluate(`!!document.querySelector(${jsHook('problems.diagnostics')})?.textContent`),
        );
        await ready();

        stage = 'the Tables example opens with each row side by side';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Tables');
        await until(tables);
        const table = await rows();

        stage = 'the Outline lists each table by its number and caption';
        // Tables is a closed group under the headings: opened, its rows follow it a level down.
        await click(hook('left.outline'));
        await click(`${hook('outline.entry')}[data-test-key="tables"] .kit-tree__disclosure`);
        const listed = () =>
            b.evaluate(
                `(()=>{const rows=[...document.querySelectorAll(${jsHook('outline.entry')})],at=rows.findIndex((r)=>r.dataset.testKey==='tables'),out=[];for(const r of rows.slice(at+1)){if(r.getAttribute('aria-level')!=='2')break;out.push(r.querySelector('.kit-tree__label').textContent);}return out.join('|');})()`,
            );
        try {
            await b.wait(
                async () =>
                    (await listed()) ===
                    'Table 1 Readings at the outer wall.|Table 2 Boats at the quay.|' +
                        'Table 3 The night watches.|Table 4 The crews by boat.|' +
                        "Table 5 Gauges along the wall.|Table 6 The keepers' duties.|" +
                        "Table 7 The day's log at the outer wall.",
            );
        } catch (error) {
            throw Error(`${error.message}: listed ${JSON.stringify(await listed())}`);
        }

        stage = 'typing in a cell writes into its text';
        await typeAt(table[5].at, 'X');
        const typed = tables.replace(cell, cell.replace('| High', '| XHigh'));
        await until(typed);
        await rows();

        stage = 'a | typed in a cell is written \\|';
        await b.type('|');
        const piped = tables.replace(cell, cell.replace('| High', '| X\\|High'));
        await until(piped);
        await rows();

        // Table 1 stands on its own lines after a paragraph; its cells delete as story text does.
        stage = 'Backspace in a cell deletes the | and then the X';
        await b.key('Backspace');
        await until(typed);
        await rows();
        await b.key('Backspace');
        await until(tables);
        await rows();

        stage = 'Delete in a cell deletes the letter after the caret';
        await b.key('Delete');
        const deleted = tables.replace(cell, cell.replace('| High', '| igh'));
        await until(deleted);
        await rows();

        // As in Word, a key at a cell's edge does nothing: no byte changes and nothing refuses.
        stage = "Backspace at a cell's start does nothing";
        await b.key('Backspace');
        await ready();
        assert.equal(await source(), deleted);
        assert.equal(
            await b.evaluate(
                `/table cell/.test(document.querySelector(${jsHook('status.notice')})?.textContent ?? '')`,
            ),
            false,
        );

        // The X and the | typed after it are one typing run's one step (EDITOR_APP "Typing and
        // Undo": punctuation after a letter joins the word's step), and the Backspaces and the
        // Delete after them, each adjoining the last, are one deletion step.
        stage = 'Undo restores each step';
        for (const expected of [piped, tables]) {
            await click(hook('edit.undo'));
            await until(expected);
        }

        // As in Word, a cell's end and the next one's start are two caret places: Left from High's
        // start stands at the cell before's end, and Right comes back to High's start.
        stage = "Left and Right across a cell's edge stop at both of its sides";
        const before = tables.indexOf(cell) + cell.indexOf(' | High');
        await b.click(table[5].at.x, table[5].at.y);
        await b.wait(() =>
            preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
        );
        await b.key('ArrowLeft');
        await b.type('Y');
        await until(tables.slice(0, before) + 'Y' + tables.slice(before));
        await b.key('Backspace');
        await until(tables);
        await b.key('ArrowRight');
        await b.type('Y');
        await until(tables.replace(cell, cell.replace('| High', '| YHigh')));
        await b.key('Backspace');
        await until(tables);

        // By words: Ctrl+Left from High's start stands before the last word of the cell before,
        // "2.4 m"; Ctrl+Right goes to that cell's end and then to High's start.
        stage = "Ctrl+Left and Ctrl+Right go on across a cell's edge by words";
        await b.key('ArrowLeft', ['Control']);
        await b.type('Y');
        await until(tables.slice(0, before - 1) + 'Y' + tables.slice(before - 1));
        await b.key('Backspace');
        await until(tables);
        await b.key('ArrowRight', ['Control']);
        await b.key('ArrowRight', ['Control']);
        await b.type('Y');
        await until(tables.replace(cell, cell.replace('| High', '| YHigh')));
        await b.key('Backspace');
        await until(tables);

        // A cell holds block content (LANGUAGE "Where blocks stand"): the Heron's notice is a
        // block whose paragraph box is painted inside its cell, and its text is typed into there.
        stage = 'a boxed block in a cell is painted in the cell and typed into in place';
        {
            const box = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),r=f.getBoundingClientRect(),e=[...f.contentWindow.document.querySelectorAll('svg.page [fill="#fad6a0"]')][0];if(!e)return null;const q=e.getBoundingClientRect();return{x:r.x+q.x+q.width*0.15,y:r.y+q.y+q.height/2,width:q.width}})()`,
            );
            assert(box && box.width > 0, `the notice's box is painted: ${JSON.stringify(box)}`);
            await typeAt(box, 'x');
            await b.wait(async () => (await source()) !== tables);
            await ready();
            const after = await source();
            const open = tables.indexOf('\\block(notice){') + '\\block(notice){'.length;
            const close = tables.indexOf('}', open);
            let at = 0;
            while (at < tables.length && tables[at] === after[at]) ++at;
            assert(
                after.length === tables.length + 1 &&
                    after[at] === 'x' &&
                    at >= open &&
                    at <= close,
                `x typed at ${at} (notice ${open}..${close})`,
            );
            await click(hook('edit.undo'));
            await until(tables);
        }

        // Table 1 stands on its own lines: Bold over a word of a cell writes its wrapper there.
        stage = 'Bold over a word in a cell writes \\strong{} inside the cell';
        // One drag from "H" to the space after "High", so the selection changes once and the
        // format state Bold reads is that selection's.
        const glyphs = (await layout())
            .filter((c) => c.target === table[5].target)
            .sort((x, y) => x.start - y.start);
        await b.drag(glyphs[0].at, glyphs[4].at);
        await selectionReady();
        await b.wait(() =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${jsHook('format.strong')});return !e.disabled&&e.getAttribute('aria-pressed')==='false'})()`,
            ),
        );
        await b.clickElement(hook('format.strong'));
        await until(tables.replace(cell, cell.replace('| High', '| \\strong{High}')));
        await click(hook('edit.undo'));
        await until(tables);

        stage = 'Enter in a cell writes a line break';
        // Where the cells stand now: the Bold button's click may have scrolled the page.
        const again = await rows();
        await b.click(again[5].at.x, again[5].at.y);
        await b.wait(() =>
            preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
        );
        for (let i = 0; i < 'High'.length; i++) await b.key('ArrowRight');
        await b.key('Enter');
        await new Promise((r) => setTimeout(r, 1500));
        await until(
            tables.replace(cell, cell.replace('High water', 'High\\newline\\space()water')),
        );
        await click(hook('edit.undo'));
        await until(tables);

        stage = "a cell's whole text deleted writes \\cell{}, typed into again";
        await b.click(again[3].at.x, again[3].at.y);
        await b.wait(() =>
            preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
        );
        for (let i = 0; i < '06:12'.length; i++) await b.key('ArrowRight', ['Shift']);
        await b.key('Delete');
        const emptied = tables.replace(cell, cell.replace('{06:12 |', '{\\cell{} |'));
        await until(emptied);
        await b.type('7');
        await until(tables.replace(cell, cell.replace('{06:12 |', '{\\cell{7} |')));
        for (const expected of [emptied, tables]) {
            await click(hook('edit.undo'));
            await until(expected);
        }

        // Enter at a cell's text end opens an empty line holding the caret; Backspace there
        // takes the break back, as Backspace at any line's start does.
        stage = "Backspace on the empty line Enter opens at a cell's end removes the break";
        await b.click(again[3].at.x, again[3].at.y);
        await b.wait(() =>
            preview(`?.selectionState()`).then((s) => s?.nativeSelection?.collapsed === true),
        );
        for (let i = 0; i < '06:12'.length; i++) await b.key('ArrowRight');
        await b.key('Enter');
        const endOpened = tables.replace(cell, cell.replace('{06:12 |', '{06:12\\newline |'));
        await until(endOpened);
        await b.key('Backspace');
        await until(tables);
        for (const expected of [endOpened, tables]) {
            await click(hook('edit.undo'));
            await until(expected);
        }

        // The document's list of tables reads page numbers, so every install after an edit
        // settles in more than one pass; the caret each edit leaves survives it.
        stage = 'keys typed rapidly after an edit land once each, in order';
        await typeAt((await rows())[5].at, 'Q');
        await until(tables.replace(cell, cell.replace('| High', '| QHigh')));
        for (const key of 'RSTU') await b.type(key);
        await until(tables.replace(cell, cell.replace('| High', '| QRSTUHigh')));
        for (let k = 0; k < 8 && (await source()) !== tables; ++k) {
            await click(hook('edit.undo'));
            await ready();
        }
        await until(tables);

        stage =
            'Insert → Table… writes a table on an empty Source line, an empty paragraph after it';
        const end = 'The log closes at nightfall, when the watch takes over.';
        await sourceCaretAtLastLine(tables.indexOf(end) + end.length);
        await b.key('Enter');
        await b.key('Enter');
        const opened = tables.replace(end, `${end}\n\n`);
        await until(opened);
        await click(hook('menu.edit'));
        await click(hook('menu.table'));
        const inserted = tables.replace(
            end,
            // The table ends its text: an empty paragraph follows it, a place to type after it.
            `${end}\n\n\\table(header-rows: 1){\n  \\row{Heading | Heading}\n  \\row{Text | Text}\n  \\row{Text | Text}\n}\n\n\\blankline`,
        );
        await until(inserted);

        stage = 'the inserted table is typed into in the page';
        await openSourcePane(b);
        await ready();
        // The inserted table ends the two-column page, the last, its six cells and the empty
        // paragraph after it the last edit targets: its first cell is scrolled to the middle of the
        // view to be clicked, wherever its page puts it.
        let firsts = await paragraphs();
        for (let tries = 0; tries < 20; ++tries) {
            const y = firsts[firsts.length - 7].at.y;
            if (y > 100 && y < 800) break;
            await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentWindow.document,up=(s)=>{while(s&&s.scrollHeight<=s.clientHeight+1)s=s.parentElement;return s;};const s=up(d.querySelector('svg.page').parentElement)??(d.scrollingElement.scrollHeight>d.scrollingElement.clientHeight+1?d.scrollingElement:null)??up(f.parentElement)??document.scrollingElement;s.scrollBy(0,${Math.round(y - 450)});})()`,
            );
            await new Promise((resolve) => setTimeout(resolve, 100));
            firsts = await paragraphs();
        }
        const heading = firsts[firsts.length - 7];
        await typeAt(heading.at, 'Y');
        await until(inserted.replace('\\row{Heading | Heading}', '\\row{YHeading | Heading}'));
        stage = 'the long table breaks onto the last page, its header row repeated there';
        {
            let cells = await layout();
            const last = Math.max(...cells.map((c) => c.page));
            // The last page's first column scrolled into the middle of the view, to be clicked.
            const firstOnLast = () =>
                cells
                    .filter((c) => c.page === last)
                    .reduce((a, c) =>
                        c.top < a.top || (c.top === a.top && c.left < a.left) ? c : a,
                    );
            for (let tries = 0; tries < 20; ++tries) {
                const y = firstOnLast().at.y;
                if (y > 200 && y < 700) break;
                await b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentWindow.document,up=(s)=>{while(s&&s.scrollHeight<=s.clientHeight+1)s=s.parentElement;return s;};const s=up(d.querySelector('svg.page').parentElement)??(d.scrollingElement.scrollHeight>d.scrollingElement.clientHeight+1?d.scrollingElement:null)??up(f.parentElement)??document.scrollingElement;s.scrollBy(0,${Math.round(y - 450)});})()`,
                );
                await new Promise((resolve) => setTimeout(resolve, 100));
                cells = await layout();
            }
            const pages = await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.document.querySelectorAll('svg.page').length`,
            );
            assert.equal(last, pages - 1, 'the log reaches the last page');
            const here = cells.filter((c) => c.page === last);
            const middle =
                (Math.min(...here.map((c) => c.left)) + Math.max(...here.map((c) => c.right))) / 2;
            const column = here.filter((c) => c.right < middle);
            const top = column.reduce((a, c) => (c.top < a.top ? c : a));
            // Ink above the column's first editable line, a tenth of an inch over its glyphs'
            // top (page units): the header row painted there.
            const over = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,r=f.getBoundingClientRect(),s=w.document.querySelectorAll('svg.page')[${last}],p=new w.DOMPoint(${top.left},${top.top - 0.1}).matrixTransform(s.getScreenCTM());return r.y+p.y;})()`,
            );
            const painted = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),r=f.getBoundingClientRect(),s=f.contentWindow.document.querySelectorAll('svg.page')[${last}];return [...s.querySelectorAll('foreignObject[data-glyphs]')].map((e)=>{const q=e.getBoundingClientRect();return {top:r.y+q.top,bottom:r.y+q.bottom};});})()`,
            );
            assert(
                painted.some((p) => p.top < over),
                `ink above the first body row: ${JSON.stringify(painted)} ${over}`,
            );
            // A click on the repeated header row refuses: it is generated paint, read-only, so it
            // takes no caret (and so nothing typed can edit it).
            const before = await source();
            const band = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,r=f.getBoundingClientRect(),s=w.document.querySelectorAll('svg.page')[${last}],p=new w.DOMPoint(${top.left + 0.02},${top.top - 0.1}).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};})()`,
            );
            assert(band.y > 0 && band.y < 900 && band.x > 0 && band.x < 1280, JSON.stringify(band));
            await b.click(band.x, band.y);
            await new Promise((resolve) => setTimeout(resolve, 300));
            const caret = await preview('?.selectionState()?.nativeSelection');
            assert(!caret, `no caret on the repetition: ${JSON.stringify(caret)}`);
            assert.equal(await source(), before, 'nothing edited from the repetition');
            // The row below it is written text: typed into in place (an edit on a page with
            // repeats), then undone.
            await typeAt(top.at, 'Z');
            await b.wait(async () => (await source()) !== before);
            await ready();
            const after = await source();
            let at = 0;
            while (at < before.length && before[at] === after[at]) ++at;
            const log = before.indexOf('\\table(log-table'),
                footer = before.indexOf('\\row(stroke: (top: hairline');
            assert(
                after.length === before.length + 1 && after[at] === 'Z' && at > log && at < footer,
                `Z typed at ${at} (log ${log}..${footer})`,
            );
            await click(hook('edit.undo'));
            await until(before);

            stage = 'Outline → List of tables writes a list of the tables on an empty Source line';
            // After the empty paragraph that follows the inserted table, the text's last.
            const closing = before.lastIndexOf('\\blankline\n}') + '\\blankline'.length;
            await sourceCaretAtLastLine(closing);
            await b.key('Enter');
            await b.key('Enter');
            await until(`${before.slice(0, closing)}\n\n${before.slice(closing)}`);
            await click(hook('menu.table-contents'));
            const listed = `${before.slice(0, closing)}\n\n\\contents(\\table)${before.slice(closing)}`;
            await until(listed);
            for (let k = 0; k < 4 && (await source()) !== before; ++k) {
                await click(hook('edit.undo'));
                await ready();
            }
            await until(before);

            stage = 'a turned heading takes a turned caret';
            {
                await closeSourcePane(b);
                await ready();
                // Table 5 stands on its own page: its first row of four upright cells is the
                // First row, under the header row whose gauge names are turned.
                const page = 3;
                const firstRow = async () => {
                    const byTop = new Map();
                    for (const c of (await layout()).filter((c) => c.page === page)) {
                        const key = c.top.toFixed(4);
                        byTop.set(key, [...(byTop.get(key) ?? []), c]);
                    }
                    const fours = [...byTop.values()]
                        .map((g) => [...new Map(g.map((c) => [c.target, c])).values()])
                        .filter((g) => g.length === 4)
                        .sort((x, y) => x[0].top - y[0].top);
                    assert(fours.length, 'Table 5 on the fourth page');
                    return fours[0].sort((x, y) => x.left - y.left);
                };
                // Inside the first letter of “North pier” or the fourth of “Inner basin”, read from the
                // painted glyph’s matrix (origin on the baseline, turned a quarter),
                // a little along its baseline and up from it, so the caret stands before it.
                // Scrolled into the middle of the view to be clicked.
                const pier = async (down = false) => {
                    const row = await firstRow();
                    return b.evaluate(
                        `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,p=w.litrynPreview,g=w.litrynPreviewInstallation.glyphs(p.publication).filter(g=>g.page===${page}&&g.matrix[0]===0&&g.matrix[1]*${down ? 1 : -1}>0&&Math.abs(g.matrix[4]-${row[down ? 3 : 1].left})<0.25&&g.matrix[5]<${row[1].top});g.sort((a,b)=>(b.matrix[5]-a.matrix[5])*${down ? -1 : 1});const m=g[${down ? 3 : 0}].matrix,n=Math.hypot(m[0],m[1]),tx=m[0]/n,ty=m[1]/n,x=m[4]+0.02*tx+0.06*ty,y=m[5]+0.02*ty-0.06*tx,r=f.getBoundingClientRect(),s=w.document.querySelectorAll('svg.page')[${page}],q=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+q.x,y:r.y+q.y};})()`,
                    );
                };
                let at = await pier();
                for (let tries = 0; tries < 20 && (at.y < 200 || at.y > 700); ++tries) {
                    await b.evaluate(
                        `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentWindow.document,up=(s)=>{while(s&&s.scrollHeight<=s.clientHeight+1)s=s.parentElement;return s;};const s=up(d.querySelector('svg.page').parentElement)??(d.scrollingElement.scrollHeight>d.scrollingElement.clientHeight+1?d.scrollingElement:null)??up(f.parentElement)??document.scrollingElement;s.scrollBy(0,${Math.round(at.y - 450)});})()`,
                    );
                    await new Promise((resolve) => setTimeout(resolve, 100));
                    at = await pier();
                }
                assert(at.y > 0 && at.y < 900 && at.x > 0 && at.x < 1280, JSON.stringify(at));
                // Its glyphs are painted there, turned (the page's glyph runs).
                const inked = await b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),r=f.getBoundingClientRect(),s=f.contentWindow.document.querySelectorAll('svg.page')[${page}];return [...s.querySelectorAll('foreignObject[data-glyphs]')].some((e)=>{const q=e.getBoundingClientRect();return r.x+q.left<=${at.x}&&${at.x}<=r.x+q.right&&r.y+q.top<=${at.y}&&${at.y}<=r.y+q.bottom;});})()`,
                );
                assert(inked, `ink at the turned heading: ${JSON.stringify(at)}`);
                // The SVG line is invisible. Its painted layer must cover the same segment
                // in either direction, including inside the downward heading “Inner basin”.
                const onLine = () =>
                    b.evaluate(`(()=>{
                        const d=document.querySelector(${jsHook('preview.frame')}).contentDocument;
                        const line=d.querySelector('[data-native-edit=caret]');
                        const layer=d.querySelector('[data-native-edit=caret-layer]')?.getBoundingClientRect();
                        if(!line||!layer||layer.width<=4*layer.height)return false;
                        // Firefox includes the stroke in the bounding rectangle. Use the actual endpoints.
                        const matrix=line.getScreenCTM();
                        const end=n=>new DOMPoint(line['x'+n].baseVal.value,line['y'+n].baseVal.value).matrixTransform(matrix);
                        const a=end(1),b=end(2),y=(layer.top+layer.bottom)/2;
                        return Math.abs(Math.min(a.x,b.x)-layer.left)<0.25&&Math.abs(Math.max(a.x,b.x)-layer.right)<0.25&&
                               Math.abs(a.y-y)<0.25&&Math.abs(b.y-y)<0.25;
                    })()`);
                const inner = await pier(true);
                await b.click(inner.x, inner.y);
                await b.wait(onLine);
                await b.type('Q');
                await until(before.replace('{Inner basin}', '{InnQer basin}'));
                await click(hook('edit.undo'));
                await until(before);
                at = await pier();
                await b.click(at.x, at.y);
                // A quarter turn: the caret lies across the page, as its text runs up it.
                const across = () =>
                    b.evaluate(
                        `(()=>{const l=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-native-edit=caret]');if(!l)return null;const v=['x1','y1','x2','y2'].map(k=>Number(l.getAttribute(k)));return Math.abs(v[2]-v[0])>4*Math.abs(v[3]-v[1])?v:null})()`,
                    );
                try {
                    await b.wait(async () => !!(await across()));
                } catch (error) {
                    throw Error(
                        `a caret across the turned heading: ${error.message}; ${JSON.stringify(await preview('?.selectionState()'))}`,
                    );
                }
                await b.wait(onLine);
                await b.type('X');
                await b.wait(async () => (await source()) !== before);
                const typed = await source();
                const cell = before.indexOf('North pier');
                assert(
                    typed.length === before.length + 1 &&
                        typed.slice(0, cell) === before.slice(0, cell) &&
                        typed.slice(cell + 11) === before.slice(cell + 10) &&
                        typed.slice(cell, cell + 11).replace('X', '') === 'North pier',
                    'typed into the turned heading',
                );
                await until(typed);
                await click(hook('edit.undo'));
                await until(before);
                // Enter there writes a line break, \newline, as in an upright cell; the header
                // row, which has no min-height, stays as deep as its longest turned line.
                stage = 'Enter in a turned heading writes a line break';
                at = await pier();
                await b.click(at.x, at.y);
                try {
                    await b.wait(async () => !!(await across()));
                } catch (error) {
                    throw Error(`a caret across the turned heading again: ${error.message}`);
                }
                await b.key('Enter');
                const broken = before.replace('{North pier}', '{\\newline()North pier}');
                await until(broken);
                await click(hook('edit.undo'));
                await until(before);
                // At the text's end (End), Enter opens an empty turned line that holds the caret,
                // turned as the line before it: a key typed at once lands there.
                stage = "a key typed after Enter at a turned heading's end lands on its new line";
                at = await pier();
                await b.click(at.x, at.y);
                await b.wait(async () => !!(await across()));
                await b.key('End');
                await b.key('Enter');
                await b.type('Y');
                await until(before.replace('{North pier}', '{North pier\\newline()Y}'));
                await b.wait(async () => !!(await across()));
                await click(hook('edit.undo'));
                await until(before.replace('{North pier}', '{North pier\\newline}'));
                await click(hook('edit.undo'));
                await until(before);
                // Backspace on that empty turned line takes the break back.
                stage = "Backspace on the empty line Enter opens at a turned heading's end";
                at = await pier();
                await b.click(at.x, at.y);
                await b.wait(async () => !!(await across()));
                await b.key('End');
                await b.key('Enter');
                const endBroken = before.replace('{North pier}', '{North pier\\newline}');
                await until(endBroken);
                await b.wait(async () => !!(await across()));
                await b.key('Backspace');
                await until(before);
                for (const expected of [endBroken, before]) {
                    await click(hook('edit.undo'));
                    await until(expected);
                }
                // The cell turned a quarter that spans the Middle and Morning rows takes a caret
                // where it stands too, and typing writes into it.
                stage = 'a turned cell spanning rows takes a turned caret';
                const repairs = async () => {
                    const row = await firstRow();
                    return b.evaluate(
                        `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,p=w.litrynPreview,g=w.litrynPreviewInstallation.glyphs(p.publication).filter(g=>g.page===${page}&&g.matrix[0]===0&&g.matrix[1]<0&&Math.abs(g.matrix[4]-${row[2].left})<0.25&&g.matrix[5]>${row[2].bottom});g.sort((a,b)=>b.matrix[5]-a.matrix[5]);const m=g[0].matrix,n=Math.hypot(m[0],m[1]),tx=m[0]/n,ty=m[1]/n,x=m[4]+0.02*tx+0.06*ty,y=m[5]+0.02*ty-0.06*tx,r=f.getBoundingClientRect(),s=w.document.querySelectorAll('svg.page')[${page}],q=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+q.x,y:r.y+q.y};})()`,
                    );
                };
                at = await repairs();
                await b.click(at.x, at.y);
                try {
                    await b.wait(async () => !!(await across()));
                } catch (error) {
                    throw Error(`a caret across the spanning turned cell: ${error.message}`);
                }
                await b.type('X');
                await b.wait(async () => (await source()) !== before);
                const spanned = await source();
                const word = before.indexOf('{repairs ') + 1;
                assert(
                    spanned.length === before.length + 1 &&
                        spanned.slice(0, word) === before.slice(0, word) &&
                        spanned.slice(word + 8) === before.slice(word + 7) &&
                        spanned.slice(word, word + 8).replace('X', '') === 'repairs',
                    'typed into the turned cell spanning rows',
                );
                await until(spanned);
                await click(hook('edit.undo'));
                await until(before);
                // The barrier pictured in that cell's line stands turned with it: from the line's
                // start (Home) past "repairs " the caret stands before it, and Delete there removes
                // its whole command.
                stage = 'Delete before a picture in a turned cell removes it';
                at = await repairs();
                await b.click(at.x, at.y);
                await b.wait(async () => !!(await across()));
                await b.key('Home');
                for (let k = 0; k < 'repairs '.length; ++k) await b.key('ArrowRight');
                await b.key('Delete');
                await b.wait(async () => (await source()) !== before);
                const unpictured = await source();
                assert(
                    !unpictured.includes('\\barrier') && unpictured.includes('{repairs\\space}'),
                    `the turned picture removed: ${JSON.stringify(unpictured.slice(before.indexOf('{repairs') - 20, before.indexOf('{repairs') + 90))}`,
                );
                await until(unpictured);
                await click(hook('edit.undo'));
                await until(before);
                // Strike over a turned heading's whole line writes \strike{} in its cell, and its
                // line is painted turned with it, running up the column (taller than wide).
                stage = 'Strike over a turned heading writes \\strike{} and paints its line turned';
                const upright = () =>
                    b.evaluate(
                        `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')[${page}].querySelectorAll('path[data-rule]')].filter((e)=>{const r=e.getBBox();return r.height>3*r.width}).length`,
                    );
                const struckBefore = await upright();
                at = await pier();
                await b.click(at.x, at.y);
                await b.wait(async () => !!(await across()));
                await b.key('Home');
                await b.key('End', ['Shift']);
                await selectionReady();
                await b.wait(() =>
                    b.evaluate(
                        `(()=>{const e=document.querySelector(${jsHook('format.strike')});return !e.disabled&&e.getAttribute('aria-pressed')==='false'})()`,
                    ),
                );
                await b.clickElement(hook('format.strike'));
                await until(before.replace('{North pier}', '{\\strike{North pier}}'));
                await b.wait(async () => (await upright()) === struckBefore + 1);
                await click(hook('edit.undo'));
                await until(before);
                // Table 6's first duties are split in two lanes of their cell: its first line
                // whose glyphs share their top with another of its lines stands in the second
                // lane, and a letter typed at its start is written there.
                stage = "a letter typed in a cell's second lane is written there";
                const lane = async () => {
                    const cells = (await layout()).filter((c) => c.page === page);
                    for (const target of [...new Set(cells.map((c) => c.target))]) {
                        const own = cells.filter((c) => c.target === target);
                        const starts = [...new Set(own.map((c) => c.line))].map((line) =>
                            own
                                .filter((c) => c.line === line)
                                .reduce((a, c) => (c.start < a.start ? c : a)),
                        );
                        const beside = starts.filter((c) =>
                            starts.some((d) => d !== c && Math.abs(d.top - c.top) < 1e-6),
                        );
                        if (beside.length)
                            return beside.reduce((a, c) => (c.left > a.left ? c : a));
                    }
                    return null;
                };
                let second = await lane();
                assert(second, 'a line in a second lane');
                for (
                    let tries = 0;
                    tries < 20 && (second.at.y < 200 || second.at.y > 700);
                    ++tries
                ) {
                    await b.evaluate(
                        `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentWindow.document,up=(s)=>{while(s&&s.scrollHeight<=s.clientHeight+1)s=s.parentElement;return s;};const s=up(d.querySelector('svg.page').parentElement)??(d.scrollingElement.scrollHeight>d.scrollingElement.clientHeight+1?d.scrollingElement:null)??up(f.parentElement)??document.scrollingElement;s.scrollBy(0,${Math.round(second.at.y - 450)});})()`,
                    );
                    await new Promise((resolve) => setTimeout(resolve, 100));
                    second = await lane();
                }
                await typeAt(second.at, 'Q');
                await until(before.replace('log, and rings', 'log, Qand rings'));
                await click(hook('edit.undo'));
                await until(before);
            }

            stage = 'Edit → Turn table cell… writes the rotation of the cell at the Source caret';
            {
                const turned = '\\cell(rotation: 270deg){Inner basin}';
                const line = before.slice(0, before.indexOf(turned)).split('\n').length;
                await openSourcePane(b);
                await b.clickAt(visibleSourceLine);
                await b.key('Home', ['Control']);
                for (let k = 1; k < line; ++k) await b.key('ArrowDown');
                await b.key('End');
                for (let k = 0; k < 2; ++k) await b.key('ArrowLeft');
                const inside = before.indexOf(turned) + turned.length - 1;
                await b.wait(() =>
                    b.evaluate(
                        `(()=>{const s=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return s.empty&&s.head===${inside}})()`,
                    ),
                );
                await b.evaluate(answerAsks('0'));
                await click(hook('menu.edit'));
                await click(hook('menu.cell-rotation'));
                await until(before.replace(turned, '\\cell{Inner basin}'));
                await click(hook('edit.undo'));
                await until(before);
            }

            // A turned cell is not split (LANGUAGE "Problems and their stand-ins"): its duties
            // are set in one lane, the page stays current and Problems lists the problem (3083).
            stage = "a turned cell's lanes stand in as one, listed";
            {
                const cellAt = '\\row{Outer wall | \\cell';
                const at = before.indexOf(cellAt + '{') + cellAt.length;
                const line = before.slice(0, at).split('\n').length;
                await b.clickAt(visibleSourceLine);
                await b.key('Home', ['Control']);
                for (let k = 1; k < line; ++k) await b.key('ArrowDown');
                await b.key('End');
                for (let k = before.indexOf('\n', at); k > at; --k) await b.key('ArrowLeft');
                await b.wait(() =>
                    b.evaluate(
                        `(()=>{const s=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return s.empty&&s.head===${at}})()`,
                    ),
                );
                await b.type('(rotation: 90deg)');
                const turned = before.replace(cellAt + '{', cellAt + '(rotation: 90deg){');
                await until(turned);
                const count = `Number(/^(\\d+) problem/.exec(document.querySelector(${jsHook('problems.toggle')}).textContent)?.[1]??0)`;
                await b.wait(() => b.evaluate(`${count}===1`));
                for (let step = 0; step < 40 && (await source()) !== before; ++step) {
                    const was = await source();
                    await click(hook('edit.undo'));
                    await b.wait(async () => (await source()) !== was);
                }
                await until(before);
                await b.wait(() => b.evaluate(`${count}===0`));
            }

            stage = 'Type → Merge Table Cells merges the cells a Source selection runs across';
            {
                const row = '\\row{06:12 | 2.4 m | High water at the outer wall}';
                const line = before.slice(0, before.indexOf(row)).split('\n').length;
                await b.clickAt(visibleSourceLine);
                await b.key('Home', ['Control']);
                for (let k = 1; k < line; ++k) await b.key('ArrowDown');
                await b.key('Home');
                const start = before.indexOf(row) + '\\row{'.length;
                while (
                    !(await b.evaluate(
                        `document.querySelector('.cm-content').cmTile.root.view.state.selection.main.head>=${start}`,
                    ))
                )
                    await b.key('ArrowRight');
                for (let k = 0; k < '06:12 | 2.4 m'.length; ++k)
                    await b.key('ArrowRight', ['Shift']);
                await b.wait(() =>
                    b.evaluate(
                        `(()=>{const s=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return s.from===${start}&&s.to===${start + 13}})()`,
                    ),
                );
                await click(hook('menu.edit'));
                await click(hook('menu.merge-cells'));
                await until(
                    before.replace(
                        row,
                        '\\row{\\cell(span: 2){06:12\n\n2.4 m} | High water at the outer wall}',
                    ),
                );
                await click(hook('edit.undo'));
                await until(before);
            }

            stage = 'Merge Table Cells merges the cells a page selection runs across';
            {
                const row = '\\row{06:12 | 2.4 m | High water at the outer wall}';
                // The first page from its top left: the view followed earlier carets, across a
                // page wider than the pane as well as down it.
                await b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.document.querySelector('svg.page').scrollIntoView({block:'start',inline:'start'})`,
                );
                await new Promise((resolve) => setTimeout(resolve, 300));
                const cells = await rows();
                await b.click(cells[3].at.x, cells[3].at.y);
                await b.wait(() =>
                    preview(`?.selectionState()`).then(
                        (s) => s?.nativeSelection?.collapsed === true,
                    ),
                );
                for (let k = 0; k < 8; ++k) await b.key('ArrowRight', ['Shift']);
                // One link round words of both cells would make them one.
                await b.key('k', ['Control']);
                await b.wait(() =>
                    b.evaluate(
                        `/words of one cell/.test(document.querySelector(${jsHook('status.notice')})?.textContent ?? '')`,
                    ),
                );
                assert.equal(await source(), before);
                await click(hook('menu.edit'));
                await click(hook('menu.merge-cells'));
                await until(
                    before.replace(
                        row,
                        '\\row{\\cell(span: 2){06:12\n\n2.4 m} | High water at the outer wall}',
                    ),
                );
                await click(hook('edit.undo'));
                await until(before);
            }
        }

        assert.deepEqual(b.errors, []);
        console.log(
            'PASS a table opens with its rows side by side; typing in a cell writes into it, a | ' +
                'as \\|, Backspace and Delete delete in it, Backspace at its start is refused and ' +
                'located, each undone; Insert table writes a table typed into in the page; a long table ' +
                'breaks onto the last page under its repeated header row, which takes no caret; ' +
                'List of tables writes \\contents(\\table); a turned heading takes a turned caret, ' +
                'Enter there writes \\newline, a key after Enter at its end lands on the new line and ' +
                'Backspace there takes the break back, ' +
                'a turned cell spanning rows takes one too, Delete before its picture removes it, ' +
                'Strike there paints its line ' +
                "turned, a letter typed in a cell's second lane is written there, Turn " +
                "table cell writes its rotation, a turned cell's lanes stand in as one, listed, " +
                'Merge Table Cells joins two cells, and no link is made round words of both',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
