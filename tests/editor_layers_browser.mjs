// The Layers panel in the running editor: reorder, group, rename, move, delete and reveal are
// source through the checked action, with exact Undo, and the page repaints from native output.
// Hide, isolate and lock are this workspace's: they change no source and no standalone output.
// argv: worker, browser, route (native or wasm), litryn CLI (optional: the saved source compiles).
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    withEditorBrowser,
    awaitShownPage,
    openLayers,
    queriesQuiet,
    selectObject,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, browser = 'google-chrome', route = 'native', cli] = process.argv.slice(2);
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
// A drawn shape has no id (LANGUAGE §3): each rectangle here carries a label in a comment,
// which `labels` below reads back from the source.
const rect = (label, r) =>
    `\\rectangle(-- [${label}]\nx:1in,y:1in,width:1in,height:1in,fill:(r:${r},g:0,b:0))`;
const document_ = [
    '-- the head comment stays',
    '\\story(s,through:[t]){Words on the page.}',
    '\\page(p,width:6in,height:9in){',
    `  ${rect('a', 10)}`,
    `  ${rect('b', 20)}`,
    '  \\frame(t,x:1in,y:1in,width:2in,height:2in,fill:(r:0,g:0,b:90))',
    `  ${rect('c', 30)}`,
    '}',
    '',
].join('\n');
const directory = temporaryDirectory('litryn-layers-');
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                ),
            );
        // A control is revealed once it exists: a page row, say, comes with the document's pages,
        // and its tab opens only then.
        const click = async (selector) => {
            await b.wait(() => b.evaluate(`!!document.querySelector(${JSON.stringify(selector)})`));
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // A row is keyed by an id, or by `#N`, node N of this revision: the Nth node of a body in
        // source order, a decoration's use counting where its list is written (as the worker's
        // graph numbers this test's documents). A labelled rectangle's `#N` reads as its label.
        const labels = async () => {
            const names = {};
            let n = 0;
            for (const m of (await source()).matchAll(
                /\\(frame|rectangle|ellipse|line|image|group)\b(?:\(-- \[([^\]]*)\]\n)?|decorations:\[([^\]]*)\]/g,
            )) {
                if (m[3] !== undefined) {
                    n += m[3].split(',').filter((name) => name.trim()).length;
                    continue;
                }
                if (m[2] !== undefined) names[`#${n}`] = m[2];
                ++n;
            }
            return names;
        };
        const key = async (name) => {
            const names = await labels();
            return Object.keys(names).find((k) => names[k] === name) ?? name;
        };
        const row = (key) => `${hook('layers.list')} [data-layer=${JSON.stringify(key)}]`;
        const pick = async (name) => click(`${row(await key(name))} ${hook('layers.select')}`);
        // A verb of a row's context menu, opened by Shift+F10 on the row.
        const rowMenu = async (layer, item) => {
            const at = `${row(layer)} ${hook('layers.select')}`;
            await b.reveal(at);
            await b.evaluate(`document.querySelector(${JSON.stringify(at)}).focus()`);
            await b.key('F10', ['Shift']);
            await click(item);
        };
        // Rows read front first, as the panel shows them.
        const rows = async () => {
            const names = await labels();
            return (
                await b.evaluate(
                    `[...document.querySelectorAll(${jsHook('layers.list', ' li')})].map(e=>e.dataset.layer)`,
                )
            ).map((k) => names[k] ?? k);
        };
        const hasRows = async (...expected) => {
            try {
                await b.wait(async () => JSON.stringify(await rows()) === JSON.stringify(expected));
            } catch (error) {
                const said = await b.evaluate(
                    `[document.querySelector(${jsHook('canvas.error')}).textContent,document.querySelector(${jsHook('layers.status')}).textContent]`,
                );
                throw Error(
                    `${error.message}: rows ${JSON.stringify(await rows())}, expected ${JSON.stringify(expected)}, said ${JSON.stringify(said)}`,
                );
            }
        };
        // The page's own paint: shapes in document order, read from the installed native page.
        const painted = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path[data-graphic]')].filter(e=>e.style.visibility!=='hidden').map(e=>e.getAttribute('fill'))`,
            );
        const glyphs = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).length})()`,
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
        };
        const open = async (bytes) => {
            const at = path.join(directory, 'layers.litryn');
            await fs.writeFile(at, bytes);
            await b.files(hook('file.open-input'), [at]);
            await b.wait(async () => (await source()) === bytes);
            await ready();
        };
        const undo = async (expected) => {
            const before = (await state()).cursor;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).cursor !== before);
            await until(expected);
        };
        const message = (expected) =>
            b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('canvas.error')}).textContent.includes(${JSON.stringify(expected)})`,
                ),
            );

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('file.new')})`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        // The first document installs before state is read: the browser-owned route's own
        // service worker answers `state` only once its engine is up.
        await awaitShownPage(b);
        await open(document_);
        await b.evaluate(`document.querySelector(${jsHook('pages.panel')}).hidden=false`);
        await openLayers(b);
        await click(`${hook('pages.list')} button`);

        stage = 'rows are the tree, front first';
        await hasRows('c', 't', 'b', 'a');
        const paint = await painted();
        assert.equal(paint.length, 4, "three rectangles and the frame's fill paint");

        stage = 'forward is one source move and one Undo step';
        const original = await source();
        await pick('a');
        const steps = (await state()).cursor;
        await click(hook('arrange.forward'));
        await hasRows('c', 't', 'a', 'b');
        await ready();
        assert.equal((await state()).cursor, steps + 1, 'one Undo step');
        const moved = await source();
        assert(moved.indexOf('-- [b]') < moved.indexOf('-- [a]'));
        assert(moved.startsWith('-- the head comment stays\n'));
        assert.deepEqual(
            await painted(),
            [paint[1], paint[0], paint[2], paint[3]],
            'the page restacked',
        );
        await undo(original);
        await hasRows('c', 't', 'b', 'a');
        assert.deepEqual(await painted(), paint);

        // Keep the keyboard in Layers when the controls are rebuilt for a new selection.
        const layerKey = async (name, letter, shift = false) => {
            const button = row(await key(name)) + ' ' + hook('layers.select');
            await b.evaluate(`document.querySelector(${JSON.stringify(button)}).focus()`);
            await b.key(letter, shift ? ['Control', 'Shift'] : ['Control']);
        };
        for (const [name, letter, shift, expected] of [
            ['a', ']', false, ['c', 't', 'a', 'b']],
            ['a', ']', true, ['a', 'c', 't', 'b']],
            ['c', '[', false, ['t', 'c', 'b', 'a']],
            ['c', '[', true, ['t', 'b', 'a', 'c']],
        ]) {
            stage = 'order with ' + (shift ? 'Ctrl+Shift+' : 'Ctrl+') + letter;
            await pick(name);
            await layerKey(name, letter, shift);
            await hasRows(...expected);
            await ready();
            await undo(original);
            await hasRows('c', 't', 'b', 'a');
        }
        stage = 'Ctrl+D duplicates a selected shape once';
        await pick('a');
        await layerKey('a', 'd');
        await b.wait(async () => (await rows()).length === 5);
        await ready();
        assert.equal(((await source()).match(/\\rectangle\b/g) ?? []).length, 4);
        await undo(original);
        await hasRows('c', 't', 'b', 'a');
        stage = 'Ctrl+G groups two rows, Ctrl+Shift+G restores both';
        await pick('a');
        await b.evaluate(
            `document.querySelector(${JSON.stringify(row(await key('b')) + ' ' + hook('layers.select'))}).dispatchEvent(new MouseEvent('click',{bubbles:true,ctrlKey:true}))`,
        );
        await layerKey('b', 'g');
        await hasRows('c', 't', '#0', 'b', 'a');
        await ready();
        await pick('#0');
        await layerKey('#0', 'g', true);
        await until(original);
        await hasRows('c', 't', 'b', 'a');

        stage = 'Delete applies to the whole selection and Undo restores all its bytes';
        await pick('a');
        await b.evaluate(
            `document.querySelector(${JSON.stringify(row(await key('c')) + ` ${hook('layers.select')}`)}).dispatchEvent(new MouseEvent('click',{bubbles:true,ctrlKey:true}))`,
        );
        const beforeDelete = (await state()).cursor;
        await click(hook('object.delete'));
        await hasRows('t', 'b');
        await ready();
        assert.equal((await state()).cursor, beforeDelete + 1, 'one step for both rows');
        await undo(original);
        await hasRows('c', 't', 'b', 'a');
        stage = 'Delete on the selected row uses the same command';
        await pick('a');
        await b.evaluate(
            `document.querySelector(${JSON.stringify(row(await key('a')) + ' ' + hook('layers.select'))}).focus()`,
        );
        await b.key('Delete');
        await hasRows('c', 't', 'b');
        await ready();
        await undo(original);
        await hasRows('c', 't', 'b', 'a');

        stage = 'noncontiguous Group refuses and changes nothing';
        await pick('a');
        await b.evaluate(
            `document.querySelector(${JSON.stringify(row(await key('c')) + ` ${hook('layers.select')}`)}).dispatchEvent(new MouseEvent('click',{bubbles:true,ctrlKey:true}))`,
        );
        await click(hook('object.group'));
        await message('Something paints between');
        assert.equal(await source(), original);

        stage = 'contiguous Group keeps leaf paint; Ungroup restores the bytes';
        await pick('a');
        await b.evaluate(
            `document.querySelector(${JSON.stringify(row(await key('b')) + ` ${hook('layers.select')}`)}).dispatchEvent(new MouseEvent('click',{bubbles:true,ctrlKey:true}))`,
        );
        await click(hook('object.group'));
        // The new group has no id: it is `#0`, the first node of this revision.
        await hasRows('c', 't', '#0', 'b', 'a');
        await ready();
        assert.deepEqual(await painted(), paint, 'grouping does not repaint leaves in a new order');
        assert((await source()).includes('\\group{'));
        // Move Into Group keeps its choice and its list, open or not, through a change elsewhere:
        // another row hidden and shown again.
        await rowMenu(await key('c'), hook('layers.menu-into'));
        const into = jsHook('object.reparent-target');
        await b.wait(() =>
            b.evaluate(`[...document.querySelector(${into}).options].some((o)=>o.value==='#0')`),
        );
        await b.evaluate(
            `(()=>{const s=document.querySelector(${into});s.value='#0';s.dispatchEvent(new Event('change',{bubbles:true}));s.selectedOptions[0].litrynKept=true})()`,
        );
        for (const shown of [false, true]) {
            await click(`${row(await key('a'))} ${hook('layers.visibility')}`);
            await b.wait(async () => (await painted()).length === paint.length - (shown ? 0 : 1));
        }
        assert.equal(
            await b.evaluate(
                `(()=>{const s=document.querySelector(${into});return s.value+' '+!!s.selectedOptions[0]?.litrynKept})()`,
            ),
            '#0 true',
            'Into keeps the group chosen, and the options it offered',
        );
        await pick('#0');
        // It has no name for Rename to change.
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('object.rename')}).disabled`),
        );
        await click(hook('object.ungroup'));
        await until(original);
        await hasRows('c', 't', 'b', 'a');

        stage = 'rename keeps paint';
        // A drawn shape has no name to change; a frame has.
        await pick('c');
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('object.rename')}).disabled`),
        );
        await pick('t');
        await rowMenu(await key('t'), hook('layers.menu-rename'));
        await b.evaluate(
            `(()=>{const n=document.querySelector(${jsHook('object.name')});n.value='top';n.dispatchEvent(new Event('input',{bubbles:true}))})()`,
        );
        await click(hook('object.rename'));
        await hasRows('c', 'top', 'b', 'a');
        await ready();
        assert((await source()).includes('\\story(s,through:[top])'));
        assert.deepEqual(await painted(), paint);
        await undo(original);

        stage = 'move translates by one exact delta';
        await pick('a');
        await rowMenu(await key('a'), hook('layers.menu-move'));
        await b.evaluate(`document.querySelector(${jsHook('object.move-x')}).value='1/2'`);
        await click(hook('object.move'));
        await b.wait(async () => (await source()).includes('\\rectangle(-- [a]\nx:1.5in'));
        await ready();
        // A graphic may leave the page; a frame stays nonnegative, so this moves nothing.
        await pick('t');
        await rowMenu(await key('t'), hook('layers.menu-move'));
        await b.evaluate(`document.querySelector(${jsHook('object.move-x')}).value='-2'`);
        await click(hook('object.move'));
        await message('off its page');
        await undo(original);
        await b.evaluate(`document.querySelector(${jsHook('object.move-x')}).value='0'`);

        stage = 'delete a frame keeps its story';
        await pick('t');
        await click(hook('object.delete'));
        await b.wait(async () => !(await source()).includes('\\frame('));
        assert((await source()).includes('\\story(s,through:[]){Words on the page.}'));
        await ready();
        await undo(original);
        await hasRows('c', 't', 'b', 'a');

        stage = 'reveal selects the declaration in source';
        await pick('b');
        await rowMenu(await key('b'), hook('layers.menu-reveal'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('.cm-content')?.ownerDocument.getSelection()?.toString().includes('-- [b]')`,
            ),
        );

        stage = 'hide, isolate and lock change no source or publication';
        const publication = () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.publication`,
            );
        const proof = await publication();
        assert(proof);
        const cursor = (await state()).cursor;
        const glyphCount = await glyphs();
        assert(glyphCount > 0);
        // Hide takes a frame's own paint with its text: its fill goes too.
        await click(`${row('t')} ${hook('layers.visibility')}`);
        await b.wait(async () => (await glyphs()) === 0);
        await b.wait(
            async () =>
                JSON.stringify(await painted()) === JSON.stringify([paint[0], paint[1], paint[3]]),
        );
        assert.equal(await source(), original);
        await click(`${row('t')} ${hook('layers.visibility')}`);
        await b.wait(async () => (await glyphs()) === glyphCount);
        await b.wait(async () => (await painted()).length === 4);
        await click(`${row(await key('b'))} ${hook('layers.visibility')}`);
        await b.wait(async () => (await painted()).length === 3);
        await click(`${row(await key('b'))} ${hook('layers.visibility')}`);
        await pick('c');
        await click(hook('object.isolate'));
        await b.wait(async () => (await painted()).length === 1 && (await glyphs()) === 0);
        await click(hook('object.isolate'));
        await b.wait(async () => (await painted()).length === 4 && (await glyphs()) === glyphCount);
        const locked = await key('a');
        await click(`${row(locked)} ${hook('layers.lock')}`);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(row(locked) + ` ${hook('layers.lock')}`)}).getAttribute('aria-pressed')==='true'`,
            ),
        );
        await pick('a');
        await click(hook('object.delete'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('layers.status')}).textContent.includes('locked')`,
            ),
        );
        await click(`${row(locked)} ${hook('layers.lock')}`);
        assert.equal(await source(), original, 'workspace state wrote nothing');
        assert.equal(await publication(), proof, 'nor recomposed');
        assert.equal((await state()).cursor, cursor, 'nor took an Undo step');

        stage = 'a hidden current target is safely retired';
        await b.evaluate(
            `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;return p.focusStory(p.publication,'s')})()`,
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().story==='s'`,
            ),
        );
        await click(`${row('t')} ${hook('layers.visibility')}`);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection===null`,
            ),
        );
        await click(`${row('t')} ${hook('layers.visibility')}`);
        assert.equal(await source(), original);

        stage = "a row chosen takes the selection from the page's text, whose caret goes";
        // What Properties shows, and whether the page's text holds a caret.
        const chosen = () =>
            b.evaluate(
                `[document.querySelector(${jsHook('properties.title')}).textContent,!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection]`,
            );
        const chooses = (title, caret) =>
            b.wait(async () => JSON.stringify(await chosen()) === JSON.stringify([title, caret]));
        // A press on one of the text's last letters, which no shape covers, places the caret at it;
        // two presses on one letter in a row would be a double click.
        const pressText = async (fromEnd) => {
            const at = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter((g)=>g.ink).at(-${fromEnd}),p=new w.DOMPoint((g.ink[0]+g.ink[2])/2,(g.ink[1]+g.ink[3])/2).matrixTransform(w.document.querySelectorAll('svg.page')[g.page].getScreenCTM()),o=f.getBoundingClientRect();return{x:o.x+p.x,y:o.y+p.y}})()`,
            );
            await b.click(at.x, at.y);
            await chooses('Text', true);
        };
        // The row pressed stays chosen when all that was on its way has landed.
        const staysChosen = async (landed) => {
            await b.wait(landed);
            await ready();
            await queriesQuiet(b);
            assert.deepEqual(await chosen(), ['Rectangle', false], stage);
        };
        await click(hook('tool.text'));
        await pressText(2);
        await pick('a');
        await staysChosen(async () => true);
        stage = 'a row chosen while letters land, which all do';
        await pressText(3);
        await b.type('xy');
        await pick('b');
        await staysChosen(async () => (await source()).length === original.length + 2);
        assert.equal((await source()).replace('xy', ''), original);
        stage = 'a row chosen while an Undo lands, whose caret stands in the text again';
        await pressText(1);
        await click(hook('edit.undo'));
        await pick('a');
        await staysChosen(async () => (await source()) === original);
        stage = 'an Undo given after the choice shows the text it brings back';
        await pressText(2);
        await b.type('z');
        await b.wait(async () => (await source()).length === original.length + 1);
        await ready();
        await pick('a');
        await staysChosen(async () => true);
        await undo(original);
        await chooses('Text', true);

        stage = 'restacking text repaints it, with reuse on';
        const frames = [
            '\\story(left,through:[l]){Left words.}',
            '\\story(right,through:[r]){Right words.}',
            '\\page(p,width:6in,height:9in){',
            '  \\frame(l,x:1in,y:1in,width:2in,height:1in)',
            '  \\frame(r,x:3in,y:1in,width:2in,height:1in)',
            '}',
            '',
        ].join('\n');
        await open(frames);
        await click(`${hook('pages.list')} button`);
        const firstGlyph = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication)[0].matrix[4]})()`,
            );
        assert((await firstGlyph()) < 3, 'l paints first');
        await hasRows('r', 'l');
        await pick('l');
        // Object › Bring to Front acts as the panel's own button does.
        await click(hook('menu.object'));
        await click(hook('object-menu.front'));
        await hasRows('l', 'r');
        await ready();
        await b.wait(async () => (await firstGlyph()) >= 3);
        await undo(frames);
        await b.wait(async () => (await firstGlyph()) < 3);

        stage = 'the canvas selection replaces the Layers choice for every arrange command';
        await pick('r');
        await selectObject(b, 'l');
        await click(hook('arrange.front'));
        await hasRows('l', 'r');
        await ready();
        assert((await firstGlyph()) >= 3);
        await undo(frames);
        await selectObject(b, 'r');
        await click(hook('object.backward'));
        await hasRows('l', 'r');
        await ready();
        await undo(frames);
        await click(hook('tool.text'));

        stage = "hide takes an artwork frame's box with its text";
        // A frame inside an artwork paints its box among the artwork's leaves: hiding its text
        // row hides that box too, and neither the other frame's box nor the artwork's shape.
        const carded = [
            '\\artwork(card){',
            `  ${rect('mark', 60)}`,
            '  \\frame(t,x:0in,y:0.5in,width:2in,height:1in,fill:(r:0,g:0,b:90)){Card words}',
            '  \\frame(u,x:0in,y:2in,width:2in,height:1in,fill:(r:0,g:90,b:0)){Other words}',
            '}',
            '\\page(p,width:6in,height:9in){',
            '  \\card(x:1in,y:1in)',
            '}',
            '',
        ].join('\n');
        await open(carded);
        await click(`${hook('pages.list')} button`);
        const cardPaint = ['#3c0000', '#00005a', '#005a00'];
        await b.wait(async () => JSON.stringify(await painted()) === JSON.stringify(cardPaint));
        const cardGlyphs = await glyphs();
        await click(`${row('@item:t')} ${hook('layers.visibility')}`);
        await b.wait(
            async () =>
                JSON.stringify(await painted()) === JSON.stringify([cardPaint[0], cardPaint[2]]),
        );
        const left = await glyphs();
        assert(left > 0 && left < cardGlyphs, "only t's text is hidden");
        await click(`${row('@item:t')} ${hook('layers.visibility')}`);
        await b.wait(async () => JSON.stringify(await painted()) === JSON.stringify(cardPaint));
        await b.wait(async () => (await glyphs()) === cardGlyphs);
        assert.equal(await source(), carded, 'Hide wrote nothing');

        stage = 'an unknown field stays open, byte-exact, with its located hint';
        const refused = `\\page(p,width:6in,height:9in){\n  ${rect('a', 10).slice(0, -1)},nonsense:1)\n}\n`;
        await b.files(hook('file.open-input'), [
            await (async () => {
                const at = path.join(directory, 'refused.litryn');
                await fs.writeFile(at, refused);
                return at;
            })(),
        ]);
        await b.wait(async () => (await source()) === refused);
        await b.wait(async () =>
            (await state()).problems?.some(
                (problem) =>
                    problem.code === 3018 && problem.from === refused.indexOf('nonsense:1'),
            ),
        );

        stage = 'derived rows read as read-only, a decoration among them';
        const shared = [
            '\\artwork(wash){',
            `  ${rect('wash-band', 40)}`,
            '}',
            '\\paginate(f,decorations:[wash]){Text.',
            '',
            '\\page(w){',
            `  ${rect('pin', 50)}`,
            '}',
            '}',
            '',
        ].join('\n');
        await open(shared);
        // The page written in the text paints the paginate's decoration under its own body.
        await click(`${hook('pages.list')} li:nth-child(2) ${hook('pages.select')}`);
        await hasRows('pin', '@decoration:wash');
        await pick('pin');
        await click(hook('arrange.backward'));
        await ready();
        assert.equal(await source(), shared, 'pin is first in its page: no edit');
        // A decoration is its flow's list entry: no tree action takes its row.
        await pick('@decoration:wash');
        await rowMenu('@decoration:wash', hook('layers.menu-move'));
        await b.evaluate(`document.querySelector(${jsHook('object.move-x')}).value='1/2'`);
        await click(hook('object.move'));
        await ready();
        assert.equal(await source(), shared, 'a decoration does not move as an object');
        // Local into a shared group is not a thing a row can do: the panel offers its own body.
        await pick('pin');
        await b.wait(() =>
            b.evaluate(
                `[...document.querySelector(${jsHook('object.reparent-target')}).options].length===1`,
            ),
        );
        if (cli) {
            const at = path.join(directory, 'saved.litryn');
            await fs.writeFile(at, await source());
            const done = spawnSync(
                cli,
                ['compile', at, '--check', '--font-dir', 'dependencies/fonts/tinos'],
                { encoding: 'utf8' },
            );
            assert.equal(done.status, 0, done.stderr);
        }

        stage = 'hiding one of two coincident frames hides exactly its own text';
        // Independent oracle: the same frame alone on the page paints these draws.
        const ink = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return [...w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).map(g=>g.outline+' '+g.matrix.join(' ')),...[...w.document.querySelectorAll('svg.page path[data-rule]')].filter(e=>e.style.visibility!=='hidden').map(e=>e.getAttribute('d'))].sort()})()`,
            );
        const pageWith = (...frames) =>
            [
                `\\story(under,through:[${frames.includes('u') ? 'u' : ''}]){Under \\strike{struck} words.}`,
                `\\story(over,through:[${frames.includes('o') ? 'o' : ''}]){Over \\strike{other} text goes here.}`,
                '\\page(p,width:6in,height:9in){',
                ...frames.map((id) =>
                    id === 'blank'
                        ? `  ${rect('blank', 70)}`
                        : `  \\frame(${id},x:1in,y:1in,width:3in,height:1in)`,
                ),
                '}',
                '',
            ].join('\n');
        const alone = async (id) => {
            await open(pageWith(id));
            return ink();
        };
        // The story left without a frame is unplaced, which changes none of its neighbour's draws.
        const underAlone = await alone('u');
        const overAlone = await alone('o');
        assert(underAlone.length > 0 && overAlone.length > 0);
        assert.notDeepEqual(underAlone, overAlone);
        const overlapping = pageWith('u', 'o');
        await open(overlapping);
        await click(`${hook('pages.list')} button`);
        await hasRows('o', 'u');
        const both = await ink();
        assert.equal(both.length, underAlone.length + overAlone.length);
        await click(`${row('u')} ${hook('layers.visibility')}`);
        await b.wait(async () => (await ink()).length === overAlone.length);
        assert.deepEqual(await ink(), overAlone, 'the other frame keeps every draw and rule');
        // A click in the overlap never reaches the hidden frame's story. The visible frame keeps
        // its own clicks there, unless the native hit refuses the ambiguous overlap.
        const visibleGlyph = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).find(g=>g.ink),svg=w.document.querySelectorAll('svg.page')[g.page],p=svg.createSVGPoint();p.x=(g.ink[0]+g.ink[2])/2;p.y=(g.ink[1]+g.ink[3])/2;const s=p.matrixTransform(svg.getScreenCTM()),q=f.getBoundingClientRect();return{x:q.x+s.x,y:q.y+s.y}})()`,
        );
        await b.click(visibleGlyph.x, visibleGlyph.y);
        await new Promise((resolve) => setTimeout(resolve, 300));
        assert.notEqual(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().story`,
            ),
            'under',
        );
        await click(`${row('u')} ${hook('layers.visibility')}`);
        await b.wait(async () => (await ink()).length === both.length);
        await click(`${row('o')} ${hook('layers.visibility')}`);
        await b.wait(async () => (await ink()).length === underAlone.length);
        assert.deepEqual(await ink(), underAlone);

        stage = 'the hide follows its frame through a restack';
        await pick('o');
        await rowMenu('o', hook('layers.menu-back'));
        await hasRows('u', 'o');
        await ready();
        await b.wait(async () => (await ink()).length === underAlone.length);
        assert.deepEqual(await ink(), underAlone, 'o stayed hidden after it moved behind u');
        await undo(overlapping);
        await hasRows('o', 'u');
        await b.wait(async () => (await ink()).length === underAlone.length);
        assert.deepEqual(await ink(), underAlone);
        await click(`${row('o')} ${hook('layers.visibility')}`);
        await b.wait(async () => (await ink()).length === both.length);

        stage = 'restacking around retained paint still reaches the right frame';
        // The graphic moves past both frames, renumbering their positions on a repainted page,
        // then Hide must read the runs of the publication now installed, not older bytes.
        const shapeFirst = pageWith('blank', 'u', 'o');
        await open(shapeFirst);
        await click(`${hook('pages.list')} button`);
        await pick('blank');
        await click(hook('object-menu.front'));
        await hasRows('blank', 'o', 'u');
        await ready();
        await click(`${row('o')} ${hook('layers.visibility')}`);
        await b.wait(async () => (await ink()).length === underAlone.length);
        assert.deepEqual(await ink(), underAlone);
        await click(`${row('o')} ${hook('layers.visibility')}`);
        await undo(shapeFirst);
        await b.wait(async () => (await ink()).length === both.length);
        assert.equal(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page [style*="visibility: hidden"]')`,
            ),
            null,
            'showing everything again leaves no hidden element',
        );
    });
    console.log('PASS Layers panel: source actions, exact Undo, workspace-only state');
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
