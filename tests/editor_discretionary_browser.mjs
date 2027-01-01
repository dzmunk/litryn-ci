// Discretionary hyphens in the running editor, through visible UI and real input only: a word
// broken at `\-` renders with its hyphen, Backspace after the soft hyphen in Pages removes the
// `\-` whole and the word no longer breaks, Undo restores it; `--` typed at a paragraph's start is
// written `\--` and typed mid-line stays as typed; Insert → Discretionary Hyphen writes `\-`
// at the Source caret and refuses before a hyphen. The Hyphenation rules example's careful style
// takes a hyphenation rule, center-justify and full-justify from Styles → Edit style, and its
// fully justified winter note justify, one Undo step each. Every step checks the source bytes.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    clickSourceCaret,
    closeEditStyle,
    openEditStyle,
    openSourcePane,
    setStyleField,
    styleField,
    styleOrigin,
    styleReady,
    withEditorBrowser,
} from './editor_browser_driver.mjs';

// Edit Style's Alignment choices by the name the source writes.
const ALIGN = { justify: '1', 'center-justify': '4', 'full-justify': '5' };
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';
import { caretMoves } from './editor_page_caret.mjs';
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
// A 1.6in frame takes "Long words: incompre" and the hyphen, so the word breaks at its mark.
// The paragraph does not hyphenate, so without the mark the word stays whole on one line.
const head = [
    '\\style(basic,font-family:"Tinos",font-size:12pt,hyphenate:false,align:start)',
    '\\document(style: basic)',
    '\\page(p,width:3in,height:3in,bleed:0in){',
    '  \\frame(f,x:0.5in,y:0.5in,width:1.6in,height:2in,inset:0in,gutter:0in,columns:1)',
    '}',
    '\\story(s,through:[f]){Long words: incompre',
].join('\n');
const story = (word, second) => `${head}${word}\n\n${second}\n}\n`;
const document_ = story('\\-hensibilities', 'Second');
const directory = temporaryDirectory('litryn-discretionary-');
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
        // Current pages for the current revision and a drained queue: the inspection packet was
        // admitted and installed, and the canvas takes input.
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
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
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
        // Read-only oracle over the installed publication's native packet: each text cell's
        // line and logical range, with its point on screen, and the generated marks (a taken
        // discretionary hyphen shows one). Geometry chooses where to click; it grants nothing.
        const layout = (fraction = 0.1) =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,regions=136+n(64)*64+(n(128)?n(72)*56:0),cells=regions+n(96)*104+n(104)*8;let marks=0;for(let i=0;i<n(96);i++){const p=regions+i*104;if(n(p+72)===1&&(n(p+80)&2))marks++;}const r=f.getBoundingClientRect(),point=(page,x,y)=>{const s=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(s.getScreenCTM());return{x:r.x+p.x,y:r.y+p.y};},c=[];for(let i=0;i<n(120);i++){const p=cells+i*96,page=n(p+8),left=q(p+48),right=q(p+64);c.push({target:n(p),page,line:n(p+16),start:n(p+32),end:n(p+32)+n(p+40),at:point(page,left+(right-left)*${fraction},(q(p+56)+q(p+72))/2)});}return{marks,cells:c};})()`,
            );
        // The first paragraph's cell that begins at a logical offset.
        const cellAt = (shown, logical) => {
            const target = shown.cells[0].target;
            const cell = shown.cells.find((c) => c.target === target && c.start === logical);
            assert(cell, `no cell at ${logical}: ${JSON.stringify(shown.cells.slice(0, 40))}`);
            return cell;
        };
        // "Long words: " is 12 bytes; the soft hyphen, U+00AD, two more after "incompre".
        const broken = async () => {
            const shown = await layout();
            assert.equal(shown.marks, 1, 'the taken break shows one hyphen');
            assert.equal(cellAt(shown, 22).line, cellAt(shown, 12).line + 1, 'breaks at \\-');
            return shown;
        };
        // What Edit Style's field for an option shows.
        const fieldValue = (name) =>
            b.evaluate(`document.querySelector(${JSON.stringify(styleField(name))}).value`);
        const insertDiscretionary = async () => {
            await click(hook('menu.edit'));
            await click(hook('menu.discretionary-hyphen'));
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

        stage = 'a word broken at \\- renders';
        const at = path.join(directory, 'discretionary.litryn');
        await fs.writeFile(at, document_);
        await b.files(hook('file.open-input'), [at]);
        await until(document_);
        const opened = await broken();

        stage = 'Backspace after the soft hyphen removes \\- whole';
        await b.click(cellAt(opened, 22).at.x, cellAt(opened, 22).at.y);
        await b.wait(() =>
            preview(`?.selectionState()`).then(
                (s) => s?.story === 's' && s.nativeSelection?.collapsed === true,
            ),
        );
        await b.key('Backspace');
        await until(story('hensibilities', 'Second'));
        const whole = await layout();
        assert.equal(whole.marks, 0, 'no hyphen shows');
        assert.equal(cellAt(whole, 20).line, cellAt(whole, 12).line, 'the word stays whole');

        stage = 'Undo restores \\-';
        await click(hook('edit.undo'));
        await until(document_);
        await broken();

        stage = 'A hard break before the mark leaves both stops on the new line';
        const { caret } = caretMoves(b, () => stage);
        const lastLetter = cellAt(await layout(0.9), 19);
        await b.click(lastLetter.at.x, lastLetter.at.y);
        await b.wait(() => preview('?.selectionState()?.places?.[1]?.logical === 20'));
        const before = await caret('before the soft hyphen');
        await b.key('Enter', ['Shift']);
        await until(story('\\newline\\-hensibilities', 'Second'));
        const after = await caret('before the mark on the next line');
        assert(after.y > before.y + before.h / 2 && after.x < before.x, stage);
        await b.key('Delete');
        await until(story('\\newline()hensibilities', 'Second'));
        await undoTo(document_);
        const restored = await broken();

        stage = '-- typed at a paragraph start takes a backslash once a space follows';
        // The last line on screen, and its leftmost cell.
        const start = restored.cells.reduce((a, c) =>
            c.at.y > a.at.y + 1 || (Math.abs(c.at.y - a.at.y) <= 1 && c.at.x < a.at.x) ? c : a,
        );
        await b.click(start.at.x, start.at.y);
        await b.wait(() => preview(`?.selectionState().story==='s'`));
        await b.type('-');
        await until(story('\\-hensibilities', '-Second'));
        await b.type('-');
        await until(story('\\-hensibilities', '--Second'));
        await b.type(' x');
        await until(story('\\-hensibilities', '\\-- xSecond'));

        stage = '-- typed mid-line stays as typed';
        // Pages has no Home or End: past "Second" a letter at a time.
        for (let i = 0; i < 'Second'.length; i++) await b.key('ArrowRight');
        await b.type(' a--b');
        const typed = story('\\-hensibilities', '\\-- xSecond a--b');
        await until(typed);

        stage = 'Insert discretionary hyphen is refused before a hyphen';
        await openSourcePane(b);
        await ready();
        await click(hook('menu.view'));
        await click(hook('view.wrap-source'));
        await b.wait(() =>
            b.evaluate("!document.querySelector('.cm-content').cmTile.root.view.lineWrapping"),
        );
        // The last horizontal scroll is on screen but its notification has yet to reach
        // CodeMirror. Give the earlier one two frames, then hold the new one until mouseup.
        // Taking focus during the real press must leave the same character under the mouse.
        const delayed = await b.evaluate(`new Promise(done=>{
            const s=document.querySelector('.cm-scroller');
            if(s.scrollWidth-s.clientWidth<64||s.scrollTop!==0||
                document.activeElement===s.querySelector('.cm-content'))return done(false);
            s.scrollLeft=64;
            requestAnimationFrame(()=>requestAnimationFrame(()=>{
                const held=new AbortController();
                window.addEventListener('scroll',event=>{
                    if(event.target===s)event.stopImmediatePropagation();
                },{capture:true,signal:held.signal});
                window.addEventListener('mouseup',()=>held.abort(),{capture:true,once:true});
                s.scrollLeft=48;
                done(true);
            }));
        })`);
        assert.equal(delayed, true, 'Source can scroll horizontally before taking focus');
        await clickSourceCaret(b, typed, 'a--b', 1);
        await insertDiscretionary();
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('status.notice')}).textContent.includes('already breaks at this hyphen')`,
            ),
        );
        assert.equal(await source(), typed);

        stage = 'Insert discretionary hyphen writes \\- at the Source caret';
        await clickSourceCaret(b, typed, 'Second', 3);
        await insertDiscretionary();
        await until(story('\\-hensibilities', '\\-- xSec\\-ond a--b'));

        stage = 'Undo returns the opened bytes';
        await undoTo(document_);
        await broken();

        stage = 'Edit style writes a hyphenation rule';
        const rules = path.join(directory, 'hyphenation-rules.litryn');
        const example = await fs.readFile('examples/hyphenation-rules.litryn', 'utf8');
        await fs.writeFile(rules, example);
        await b.files(hook('file.open-input'), [rules]);
        await until(example);
        const step = (await state()).cursor;
        await openEditStyle(b, 'careful');
        assert.equal(await styleOrigin(b, 'hyphenate-min-after'), 'Written on this style');
        assert.equal(await fieldValue('hyphenate-min-after'), '5');
        await setStyleField(b, 'hyphenate-min-after', '2');
        await until(example.replace('hyphenate-min-after: 5,', 'hyphenate-min-after: 2,'));
        assert.equal((await state()).cursor, step + 1, 'one history step');
        await closeEditStyle(b);
        await click(hook('edit.undo'));
        await until(example);

        stage = 'Edit style writes a hyphenate limit in the document style';
        await openEditStyle(b, '#document');
        await setStyleField(b, 'hyphenate-limit', '1');
        try {
            await b.wait(async () =>
                /\\document\([^)]*hyphenate-limit: ?1[,)]/.test(await source()),
            );
        } catch (error) {
            throw Error(`${error.message}: have ${JSON.stringify(await source())}`);
        }
        await ready();
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        // Any count (LANGUAGE "Limits"): forty is written as entered.
        await styleReady(b, '#document');
        await setStyleField(b, 'hyphenate-limit', '40');
        await b.wait(async () => /\\document\([^)]*hyphenate-limit: ?40[,)]/.test(await source()));
        await ready();
        assert.equal((await state()).renderStatus, 0);
        await closeEditStyle(b);
        await click(hook('edit.undo'));
        await b.wait(async () => /\\document\([^)]*hyphenate-limit: ?1[,)]/.test(await source()));
        await ready();
        await click(hook('edit.undo'));
        await until(example);

        stage = 'Edit style writes a hyphenation zone';
        await openEditStyle(b, 'closing');
        await setStyleField(b, 'hyphenate-zone', '36pt');
        try {
            await b.wait(async () =>
                /\\style\(closing, [^)]*hyphenate-zone: ?36pt[,)]/.test(await source()),
            );
        } catch (error) {
            throw Error(`${error.message}: have ${JSON.stringify(await source())}`);
        }
        await ready();
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        await closeEditStyle(b);
        await click(hook('edit.undo'));
        await until(example);

        stage = "Document Settings writes a language's hyphenation exceptions";
        {
            const fill = async (selector, value) => {
                await click(selector);
                await b.key('a', ['Control']);
                await b.type(value);
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
                    ),
                );
                await b.key('Enter');
            };
            const words = (language) => hookKey('exceptions.words', language) + ' input';
            // Document Settings, again after each Undo (which shows what it changed).
            const settings = async () => {
                await click(hook('menu.file'));
                await click(hook('file.document-settings'));
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${JSON.stringify(words('en-us'))})?.value==='harbour-master, lighthouse'`,
                    ),
                );
            };
            await settings();
            const listed = '(en-us: ["harbour-master", "lighthouse"])';
            await fill(words('en-us'), 'harbour-master');
            await until(example.replace(listed, '(en-us: ["harbour-master"])'));
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await click(hook('edit.undo'));
            await until(example);
            await settings();
            // Another language: Add language gives it a field, its words written after en-us's.
            await fill(hook('exceptions.language') + ' input', 'de');
            await b.wait(() =>
                b.evaluate(
                    `document.activeElement===document.querySelector(${JSON.stringify(words('de'))})`,
                ),
            );
            await b.type('Schiff-fahrt');
            await b.key('Enter');
            await until(
                example.replace(
                    listed,
                    '(en-us: ["harbour-master", "lighthouse"], de: ["Schiff-fahrt"])',
                ),
            );
            await click(hook('edit.undo'));
            await until(example);
            await settings();
            // A word the graph refuses (3260) changes nothing and says why under the field.
            await fill(words('en-us'), '-tide');
            const said = () =>
                b.evaluate(`document.querySelector(${jsHook('exceptions.error')}).textContent`);
            try {
                await b.wait(async () =>
                    /^Exceptions in en-us -tide: Hyphenate-exceptions is a record of languages/.test(
                        await said(),
                    ),
                );
            } catch (error) {
                throw Error(`${error.message}: says ${JSON.stringify(await said())}`);
            }
            assert.equal(await source(), example, 'the refused list writes nothing');
            await fill(words('en-us'), 'harbour-master, lighthouse');
            await ready();
            assert.equal(await source(), example, 'the written list again is no edit');
        }

        stage = 'Edit style justifies with the last line centred';
        await openEditStyle(b, 'careful');
        await setStyleField(b, 'align', ALIGN['center-justify']);
        try {
            await b.wait(async () =>
                /\\style\(careful, ?align: ?center-justify, ?hyphenate-min-before: 3,/.test(
                    await source(),
                ),
            );
        } catch (error) {
            throw Error(`${error.message}: have ${JSON.stringify(await source())}`);
        }
        await ready();
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        await closeEditStyle(b);
        await click(hook('edit.undo'));
        await until(example);
        stage = 'Edit style sets the fully justified note to justify';
        await openEditStyle(b, 'winter');
        assert.equal(
            await fieldValue('align'),
            ALIGN['full-justify'],
            'Edit style shows full-justify',
        );
        await setStyleField(b, 'align', ALIGN.justify);
        try {
            await b.wait(async () => /\\style\(winter, ?align: ?justify\)/.test(await source()));
        } catch (error) {
            throw Error(`${error.message}: have ${JSON.stringify(await source())}`);
        }
        await ready();
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        await closeEditStyle(b);
        await click(hook('edit.undo'));
        await until(example);
        stage = 'Edit style justifies every line';
        await openEditStyle(b, 'careful');
        await setStyleField(b, 'align', ALIGN['full-justify']);
        try {
            await b.wait(async () =>
                /\\style\(careful, ?align: ?full-justify, ?hyphenate-min-before: 3,/.test(
                    await source(),
                ),
            );
        } catch (error) {
            throw Error(`${error.message}: have ${JSON.stringify(await source())}`);
        }
        await ready();
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        await closeEditStyle(b);
        await click(hook('edit.undo'));
        await until(example);
        stage = "Edit style's Writing direction";
        await openEditStyle(b, 'careful');
        await setStyleField(b, 'direction', '2');
        try {
            await b.wait(async () => /\\style\(careful, ?direction: ?rtl,/.test(await source()));
        } catch (error) {
            throw Error(`${error.message}: have ${JSON.stringify(await source())}`);
        }
        await ready();
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        await closeEditStyle(b);
        await click(hook('edit.undo'));
        await until(example);
        stage = 'Edit style writes keep-together and keep-with-next lines';
        const keepsFile = path.join(directory, 'keeps.litryn');
        const keeps = await fs.readFile('examples/keeps.litryn', 'utf8');
        await fs.writeFile(keepsFile, keeps);
        await b.files(hook('file.open-input'), [keepsFile]);
        await until(keeps);
        const keepsOpened = (await state()).cursor;
        await openEditStyle(b, 'notice');
        await setStyleField(b, 'keep-together', 'false');
        await until(keeps.replace('keep-together: true,', 'keep-together: false,'));
        await ready();
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await state()).cursor, keepsOpened + 1, 'one history step');
        await setStyleField(b, 'keep-with-next', '3');
        try {
            await b.wait(
                async () =>
                    /\\style\(notice,[^)]*keep-with-next: ?3/.test(await source()) &&
                    /\\style\(notice,[^)]*keep-together: ?false/.test(await source()),
            );
        } catch (error) {
            throw Error(`${error.message}: have ${JSON.stringify(await source())}`);
        }
        await ready();
        assert.equal((await state()).cursor, keepsOpened + 2, 'one history step each');
        // A relative leading (LANGUAGE §6) is shown as written in Source.
        await openEditStyle(b, '#document');
        assert.equal(await styleOrigin(b, 'leading'), 'Written on this style');
        assert.equal(await fieldValue('leading'), '1.3em');
        await closeEditStyle(b);
        await click(hook('edit.undo'));
        await click(hook('edit.undo'));
        await until(keeps);

        console.log(
            'PASS \\- breaks a word with a hyphen; Backspace removes it whole and Undo restores it; ' +
                'a typed line-start -- is written \\-- before a space; Insert discretionary hyphen ' +
                'writes \\-; ' +
                'Edit style writes a hyphenation rule, center-justify and keeps; Document Settings ' +
                "writes a language's hyphenation exceptions",
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
