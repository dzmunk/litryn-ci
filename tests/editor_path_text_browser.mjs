// Text on a path in the running editor, through visible UI and real input only (LANGUAGE §5,
// LANGUAGE "Text on a path"). The Text on a path example opens from the gallery and its page paints
// turned glyphs (glyph-run records carrying their axes, installed with turned matrices). Selected
// with the frame tool, the greeting's frame inspector shows Shape Along harbour-arc, Path side
// Top and Path align Descender; Path side Bottom writes `path-side: bottom` after its path in one
// Undo step and turns its glyphs over; Path align Ascender and Center replace its `path-align` and
// Baseline removes it, each one Undo step moving its glyphs; Shape Along quay-line sets it along
// the other path in one Undo step. The quay's Path effect reads Skew, its glyphs painted sheared;
// Ribbon replaces it (still sheared) and Rainbow removes it (none sheared), each one Undo step;
// Shape Rectangle takes it off its path, its box written and its path-effect removed in one Undo
// step. A click on the berth, a frame under the basin's path frame, takes a caret there. With the
// text tool a click on the greeting's first glyph places a caret before it, turned with it (square
// to its baseline); typing writes there, Backspace takes it back, Shift+Right selects three letters along the path
// (three turned highlights) and typing replaces them, and Undo restores the source. With the
// publication graph's reply held, so the page typing brings stays unplaced, a Backspace and two
// Deletes pressed at once wait in pending input and are applied once it lands. Every step checks
// the exact source bytes.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    answerAsks,
    chooseFromMenu,
    clickExample,
    closeSourcePane,
    found,
    openSourcePane,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, jsFieldControl, jsHook, jsRefusal } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const example = await fs.readFile('examples/text-on-a-path.litryn', 'utf8');
const greeting = 'along: harbour-arc, path-align: descender, stroke: rust';
assert(example.includes(greeting));
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const shown = (selector) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.closest('[hidden]')&&e.getClientRects().length>0})()`,
            );
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                ),
            );
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                const said = await b.evaluate(
                    `[document.querySelector(${jsHook('properties.action-error')})?.textContent??'',document.querySelector(${jsHook('status.notice')})?.textContent??'',document.activeElement?.getAttribute('aria-label')??document.activeElement?.id]`,
                );
                throw Error(
                    `${error.message}: said ${JSON.stringify(said)}; focus ${JSON.stringify(await focusLog())}; expected ${JSON.stringify(expected)}, have ${JSON.stringify(await source())}`,
                );
            }
            try {
                await ready();
            } catch (error) {
                const said = await b.evaluate(
                    `[document.querySelector(${jsHook('problems.list')})?.textContent,document.querySelector(${jsHook('status.notice')})?.textContent,document.querySelector(${jsHook('properties.action-error')})?.textContent]`,
                );
                throw Error(
                    `${error.message}: ${JSON.stringify(said)}; ${JSON.stringify(b.errors)}`,
                );
            }
        };
        // Keys typed while an edit lands go on through the continuation, which holds until the
        // page its last edit brought is placed; a move or a click on a turned frame meanwhile is
        // refused (EDITOR_APP "One keyboard owner"). Those wait for the page to take them.
        const takesKeys = () =>
            b.wait(() =>
                b.evaluate(
                    `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview;return p.inputReady(p.publication)&&!window.litrynEditorFrame.continuing(w)})()`,
                ),
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() => shown(selector));
            await b.clickElement(selector);
        };
        // A kit dropdown's choice, chosen from its list with the keyboard.
        const choose = (selector, value) => chooseFromMenu(b, selector, value);
        // The text tool chosen, the canvas's last message cleared, so a message read after a click
        // is that click's.
        const textTool = async () => {
            await click(hook('tool.text'));
            await b.wait(async () =>
                b.evaluate(
                    `document.querySelector(${jsHook('tool.text')}).getAttribute('aria-pressed')==='true'`,
                ),
            );
        };
        // A frame's handle in the page, by its id.
        const handle = (id) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.contentDocument.querySelector('[data-publishing-object=${JSON.stringify(id)}] rect');if(!o)return null;o.scrollIntoView({block:'nearest'});const a=f.getBoundingClientRect(),r=o.getBoundingClientRect();return {x:a.x+r.x+r.width/2,y:a.y+r.y+r.height/2}})()`,
            );
        // A click on a frame's handle with the select tool, taken: a press made while the page
        // updates waits (its handle busy) and selects when the page is current, and only then does
        // Properties show that frame.
        const pick = async (id) => {
            const at = await found(b, () => handle(id));
            await b.click(at.x, at.y);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const o=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object=${JSON.stringify(id)}]');return !!o&&!o.hasAttribute('aria-busy')&&o.getAttribute('aria-pressed')==='true'})()`,
                ),
            );
        };
        // The page's painted glyphs as the preview installed them: their matrices, how many are
        // turned (a matrix with an off-diagonal part) and how many sheared (its columns, the
        // glyph's axes, not square: skew and ribbon).
        const runs = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview,out=[];for(let i=0;p;i++){const d=w.litrynPreviewInstallation.diagnostic(p.publication,0,i);if(!d)break;out.push(d.matrix.join(' '))}const m=out.map(t=>t.split(' ').map(Number));return {text:out.join('|'),turned:out.filter(m=>m.split(' ')[1]!=='0').length,sheared:m.filter(v=>Math.abs(v[0]*v[2]+v[1]*v[3])>1e-4*Math.abs(v[0]*v[3]-v[1]*v[2])).length}})()`,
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
        // Each focus change in the editor from here, with the code that made it (a focus the
        // page takes blurs the editor's element first): what a failure reports.
        await b.evaluate(
            `(()=>{const log=[];window.__litrynFocus=log;const name=(t)=>t&&((t.tagName||String(t)).toLowerCase()+(t.id?'#'+t.id:'')+(t.dataset?.test?'['+t.dataset.test+']':''));for(const type of ['focusin','focusout'])window.addEventListener(type,(e)=>{log.push([Math.round(performance.now()),type,name(e.target),name(e.relatedTarget),String(Error().stack).split('\\n').slice(1,9).join(' < ')]);if(log.length>40)log.shift()},true)})()`,
        );
        const focusLog = () => b.evaluate('window.__litrynFocus?.slice(-8)');
        await ready();

        stage = 'the Text on a path example opens from the gallery, its glyphs turned';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Text on a path');
        await until(example);
        await b.wait(async () => (await runs()).turned > 20);
        // The page's CSS pixels an inch.
        const scale = () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page').getScreenCTM().a`,
            );
        const opened = await scale();
        console.log(`PASS ${stage}`);

        stage =
            'the greeting selected shows Along harbour-arc, Path side Top and Path align Descender';
        await click(hook('tool.select'));
        await pick('arch');
        await b.wait(() => shown(fieldControl('frame.shape')));
        const inspected = () =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsFieldControl('frame.shape')}),p=document.querySelector(${jsFieldControl('frame.path-side')}),a=document.querySelector(${jsFieldControl('frame.path-align')});return {frame:document.querySelector(${jsHook('properties.object')})?.dataset.testKey,shape:s.value,options:s.choices.map(o=>o.value),side:p.value,disabled:p.disabled,align:a.value,alignDisabled:a.disabled}})()`,
            );
        try {
            await b.wait(async () => {
                const i = await inspected();
                return (
                    i.shape === 'along:harbour-arc' &&
                    i.side === 'top' &&
                    !i.disabled &&
                    i.align === 'descender' &&
                    !i.alignDisabled
                );
            });
        } catch (error) {
            throw Error(`${error.message}: ${JSON.stringify(await inspected())}`);
        }
        console.log(`PASS ${stage}`);

        stage = 'Path side: Bottom writes path-side and turns the greeting over, one Undo step';
        const painted = (await runs()).text;
        const before = (await state()).cursor;
        await choose(fieldControl('frame.path-side'), 'bottom');
        const flipped = example.replace(
            greeting,
            'along: harbour-arc, path-side: bottom, path-align: descender, stroke: rust',
        );
        await until(flipped);
        assert.equal((await state()).cursor, before + 1, 'one history step');
        await b.wait(async () => (await runs()).text !== painted);
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => (await runs()).text === painted);
        console.log(`PASS ${stage}`);

        stage = 'Path align: Ascender and Center replace it and Baseline removes it, one step each';
        // One option at a time (a select changes at each key), each written before the next, the
        // greeting selected again for each (an edit's new publication clears the selection).
        const select = async (id, selector, value) => {
            await pick(id);
            await b.wait(
                async () =>
                    (await b.evaluate(
                        `document.querySelector(${JSON.stringify(selector)}).value`,
                    )) === value,
            );
        };
        const aligned = (await state()).cursor;
        let last = { text: painted, align: 'descender' };
        for (const [k, [align, written]] of [
            ['ascender', 'along: harbour-arc, path-align: ascender, stroke: rust'],
            ['center', 'along: harbour-arc, path-align: center, stroke: rust'],
            ['baseline', 'along: harbour-arc, stroke: rust'],
        ].entries()) {
            await select('arch', fieldControl('frame.path-align'), k ? last.align : 'descender');
            await choose(fieldControl('frame.path-align'), align);
            await until(example.replace(greeting, written));
            assert.equal((await state()).cursor, aligned + k + 1, 'one history step');
            await b.wait(async () => (await runs()).text !== last.text);
            last = { text: (await runs()).text, align };
        }
        // Undone one step at a time, each step's source before the next.
        for (const written of [
            'along: harbour-arc, path-align: center, stroke: rust',
            'along: harbour-arc, path-align: ascender, stroke: rust',
            greeting,
        ]) {
            await click(hook('edit.undo'));
            await until(example.replace(greeting, written));
        }
        await b.wait(async () => (await runs()).text === painted);
        console.log(`PASS ${stage}`);

        stage = 'Shape: Along quay-line, one Undo step';
        await pick('arch');
        await b.wait(
            async () =>
                (await b.evaluate(
                    `document.querySelector(${jsFieldControl('frame.shape')}).value`,
                )) === 'along:harbour-arc',
        );
        const named = (await state()).cursor;
        await choose(fieldControl('frame.shape'), 'along:quay-line');
        await until(
            example.replace(greeting, 'along: quay-line, path-align: descender, stroke: rust'),
        );
        assert.equal((await state()).cursor, named + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'Path effect: the quay reads Skew; Ribbon replaces it and Rainbow removes it';
        const quay = 'along: quay-line, path-effect: skew, stroke: sea';
        assert(example.includes(quay));
        const skewed = await runs();
        assert(skewed.sheared > 5, `skewed glyphs ${skewed.sheared}`);
        await click(hook('tool.select'));
        for (const [effect, written, sheared] of [
            ['ribbon', 'along: quay-line, path-effect: ribbon, stroke: sea', true],
            ['rainbow', 'along: quay-line, stroke: sea', false],
        ]) {
            await select('quay', fieldControl('frame.path-effect'), 'skew');
            const step = (await state()).cursor;
            await choose(fieldControl('frame.path-effect'), effect);
            await until(example.replace(quay, written));
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await b.wait(async () => {
                const now = await runs();
                return now.text !== skewed.text && now.sheared > 5 === sheared;
            });
            await click(hook('edit.undo'));
            await until(example);
            await b.wait(async () => (await runs()).text === skewed.text);
        }
        console.log(`PASS ${stage}`);

        stage = 'Shape: Rectangle takes the quay off its path with its path-effect, one Undo step';
        await select('quay', fieldControl('frame.shape'), 'along:quay-line');
        const leaving = (await state()).cursor;
        // Its list's first choice, Rectangle, one change.
        await choose(fieldControl('frame.shape'), 'rectangle');
        const boxed = (text) =>
            /\\frame\(quay, x: 18mm, y: 160mm, width: [^,]+, height: [^,]+, stroke: sea\)/.test(
                text,
            );
        try {
            await b.wait(async () => boxed(await source()));
        } catch (error) {
            throw Error(
                `${error.message}: focus ${JSON.stringify(await focusLog())}; ${JSON.stringify(await source())}`,
            );
        }
        await ready();
        assert.equal((await state()).cursor, leaving + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'text under the basin path frame still takes a caret';
        const caretState = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,s=w.litrynPreview.selectionState();return {story:s.story,selection:!!s.nativeSelection,said:${jsRefusal}}})()`,
            );
        // A press on the berth's first line, a little in from its box's top left, puts the caret there.
        const pressBerth = async () => {
            await click(hook('tool.select'));
            await b.wait(async () => (await handle('berth')) !== null);
            const berth = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.contentDocument.querySelector('[data-publishing-object="berth"] rect');const a=f.getBoundingClientRect(),r=o.getBoundingClientRect();return {x:a.x+r.x+r.width/4,y:a.y+r.y+r.height/6}})()`,
            );
            await textTool();
            await takesKeys();
            await b.click(berth.x, berth.y);
            try {
                await b.wait(async () => (await caretState()).story === '@berth');
            } catch (error) {
                throw Error(`${error.message}: ${JSON.stringify(await caretState())}`);
            }
            return berth;
        };
        await pressBerth();
        console.log(`PASS ${stage}`);

        stage = 'a click on the greeting places a caret turned with its glyph';
        // The greeting's first glyph as painted (its matrix: origin on the baseline, turned to
        // its path there): the topmost turned glyphs reading rightwards, left of the arc's top.
        const first = await b.evaluate(
            `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview,g=w.litrynPreviewInstallation.glyphs(p.publication).filter(g=>g.page===0&&g.matrix[1]!==0&&g.matrix[0]>0&&g.ink&&g.ink[1]<2.6);g.sort((a,b)=>a.matrix[4]-b.matrix[4]);return g[0]?g[0].matrix:null})()`,
        );
        assert(first, 'a turned glyph of the greeting');
        // A little along its baseline from its origin and up from it: inside its first cell, nearer
        // its start edge, so the caret stands before it.
        const inside = await b.evaluate(
            `(()=>{const m=${JSON.stringify(first)},n=Math.hypot(m[0],m[1]),tx=m[0]/n,ty=m[1]/n,x=m[4]+0.02*tx+0.06*ty,y=m[5]+0.02*ty-0.06*tx,f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelector('svg.page'),c=s.getScreenCTM(),a=f.getBoundingClientRect();return {x:a.x+c.a*x+c.c*y+c.e,y:a.y+c.b*x+c.d*y+c.f}})()`,
        );
        await textTool();
        await takesKeys();
        await b.click(inside.x, inside.y);
        const caretLine = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,s=w.litrynPreview.selectionState(),l=w.document.querySelector('[data-native-edit=caret]');return {story:s.story,selection:!!s.nativeSelection,line:l?['x1','y1','x2','y2'].map(k=>Number(l.getAttribute(k))):null,said:${jsRefusal}}})()`,
            );
        try {
            await b.wait(async () => (await caretLine()).story === '@arch');
        } catch (error) {
            throw Error(
                `${error.message}: ${JSON.stringify(await caretLine())}; focus ${JSON.stringify(await focusLog())}`,
            );
        }
        const placed = await caretLine();
        assert(placed.selection && placed.line, JSON.stringify(placed));
        // Turned: its ends differ across as well as down, square to the glyph's baseline.
        const [x1, y1, x2, y2] = placed.line;
        const n = Math.hypot(first[0], first[1]);
        assert(Math.abs(x2 - x1) > 0.01, `turned caret ${JSON.stringify(placed.line)}`);
        assert(
            Math.abs(((x2 - x1) * first[0]) / n + ((y2 - y1) * first[1]) / n) < 1e-3,
            'square to its glyph',
        );
        console.log(`PASS ${stage}`);

        stage = "Home and End along the path: its one line's last and first positions";
        // The caret before the greeting's first glyph is its line's start: End moves it to the
        // path's last stop, Shift+Home selects back along the whole turned line (one turned cell
        // a cluster), and Home returns it where the click put it.
        const moved = async (key, modifiers = []) => {
            const was = JSON.stringify((await caretLine()).line);
            await b.key(key, modifiers);
            await b.wait(async () => JSON.stringify((await caretLine()).line) !== was);
            return caretLine();
        };
        const ended = await moved('End');
        assert(ended.story === '@arch' && ended.selection, JSON.stringify(ended));
        await moved('Home', ['Shift']);
        await b.wait(async () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('polygon[data-native-edit=range]').length>=20`,
            ),
        );
        await moved('End');
        const home = await moved('Home');
        assert.deepEqual(
            home.line,
            placed.line,
            'Home is where the click before the first glyph put it',
        );
        console.log(`PASS ${stage}`);

        stage = 'typing, Backspace and a selection along the path';
        const typed = example.replace(
            '{Welcome\nto the old harbour}',
            '{Old Welcome\nto the old harbour}',
        );
        await b.type('Old ');
        await until(typed);
        for (let i = 0; i < 4; i++) await b.key('Backspace');
        await until(example);
        await takesKeys();
        for (let i = 0; i < 3; i++) await b.key('ArrowRight', ['Shift']);
        const ranges = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,s=w.litrynPreview.selectionState();return {polygons:w.document.querySelectorAll('polygon[data-native-edit=range]').length,story:s.story,selection:s.nativeSelection,framesKnown:s.framesKnown,active:w.document.activeElement?.id,said:${jsRefusal},notice:document.querySelector(${jsHook('status.notice')})?.textContent}})()`,
            );
        try {
            await b.wait(async () => (await ranges()).polygons === 3);
        } catch (error) {
            // What the selection holds: the X typed over it, and the greeting's text after.
            const seen = await ranges();
            await b.type('X');
            await b.wait(async () => (await source()) !== example).catch(() => {});
            const after = await source();
            const at = after.indexOf('\\frame(arch');
            throw Error(
                `${error.message}: ${JSON.stringify(seen)}; focus ${JSON.stringify(await focusLog())}; typed over it: ${JSON.stringify(after.slice(at, at + 120))}`,
            );
        }
        await b.type('X');
        await until(
            example.replace('{Welcome\nto the old harbour}', '{Xcome\nto the old harbour}'),
        );
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'Strikethrough on a selection along the path bends its line with the letters';
        // The noon under the arc is underlined; three letters of the greeting selected and struck
        // add one more rule, one outline of more than four points (each letter's part of it turned
        // with the letter), and one Undo step takes it away.
        const rules = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('path[data-rule]')].map(p=>p.getAttribute('d').split(' L ').length)`,
            );
        await b.wait(async () => (await rules()).length === 1);
        await takesKeys();
        await b.click(inside.x, inside.y);
        await b.wait(async () => (await caretLine()).story === '@arch');
        for (let i = 0; i < 3; i++) await b.key('ArrowRight', ['Shift']);
        await b.wait(async () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('polygon[data-native-edit=range]').length===3`,
            ),
        );
        try {
            await b.wait(async () =>
                b.evaluate(`!document.querySelector(${jsHook('format.strike')}).disabled`),
            );
        } catch (error) {
            // Why Strike stays off: its reason, and what the page's selection holds.
            const seen = await b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,s=w.litrynPreview.selectionState(),n=s.nativeSelection;return {strike:document.querySelector(${jsHook('format.strike')}).dataset.tooltip,strong:document.querySelector(${jsHook('format.strong')})?.dataset.tooltip,story:s.story,collapsed:n?.collapsed,selection:n,notice:document.querySelector(${jsHook('status.notice')})?.textContent}})()`,
            );
            throw Error(
                `${error.message}: ${JSON.stringify(seen)}; focus ${JSON.stringify(await focusLog())}`,
            );
        }
        await click(hook('format.strike'));
        await until(
            example.replace(
                '{Welcome\nto the old harbour}',
                '{\\strike{Wel}come\nto the old harbour}',
            ),
        );
        await b.wait(async () => (await rules()).length === 2);
        assert(
            (await rules()).some((points) => points > 4),
            'a bent outline',
        );
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => (await rules()).length === 1);
        console.log(`PASS ${stage}`);

        stage = 'Link on words along the path: set as before, one Undo step';
        // A link on text bent onto a path is a quad a letter in PDF (native_scene_checks.h); the
        // page here paints exactly as without it.
        const unlinked = (await runs()).text;
        await b.evaluate(answerAsks('https://example.org/harbour'));
        const mode = await b.evaluate(
            `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane`,
        );
        await openSourcePane(b);
        await b.evaluate(`document.querySelector('.cm-content').focus()`);
        const ferry = example.indexOf('the ferry');
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${ferry},head:${ferry + 9}},userEvent:'select'});v.focus();})()`,
        );
        await click(hook('insert.link'));
        await until(
            example.replace('the ferry', '\\link("https://example.org/harbour"){the ferry}'),
        );
        await b.wait(async () => (await runs()).text === unlinked);
        console.log(`PASS ${stage}`);

        stage = 'F6 from the page: commands act at the caret in Source';
        const berthAt = await pressBerth();
        const inWords = (await source()).indexOf('{the ferry}') + 5;
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({selection:{anchor:${inWords}},userEvent:'select'});})()`,
        );
        // Straight from Source to the page and back, with no press or key in the window between.
        await b.click(berthAt.x, berthAt.y);
        await b.wait(() =>
            b.evaluate(
                `document.activeElement===document.querySelector(${jsHook('preview.frame')})`,
            ),
        );
        await takesKeys();
        await b.key('F6');
        await b.wait(() =>
            b.evaluate(`document.activeElement===document.querySelector('.cm-content')`),
        );
        await click(hook('menu.insert'));
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('menu.edit-link')}).disabled===false`),
        );
        await b.key('Escape');
        await click(hook('edit.undo'));
        await until(example);
        if (mode === 'closed') await closeSourcePane(b);
        console.log(`PASS ${stage}`);

        stage =
            "the lanterns' paragraph boxes are ribbons round their circles; box-width in Source";
        // Each lantern's text starts in the boxed style `lamp`: its box is one filled outline bent round the
        // circle (many points, its two edges a line's depth apart), and its stroke another. In
        // Source `box-width: text` shrinks each ribbon to its text, and one Undo step restores it.
        const ribbons = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')[1].querySelectorAll('path[data-graphic][fill="#fce8cd"]')].map(p=>{const n=p.getAttribute('d').match(/-?[0-9.]+/g).map(Number),x=n.filter((_,i)=>i%2===0);return {points:n.length/2,width:Math.max(...x)-Math.min(...x)}})`,
            );
        await b.wait(async () => (await ribbons()).length === 2);
        const round = await ribbons();
        assert(
            round.every((r) => r.points > 32),
            `ribbons bent round the lanterns: ${JSON.stringify(round)}`,
        );
        const boxMode = await b.evaluate(
            `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane`,
        );
        await openSourcePane(b);
        await b.evaluate(`document.querySelector('.cm-content').focus()`);
        const insets = 'inset: (top: 0.8mm, bottom: 0.8mm)';
        const insetsAt = example.indexOf(insets) + insets.length;
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({changes:{from:${insetsAt},insert:', box-width: text'}});v.focus();})()`,
        );
        await until(example.replace(insets, `${insets}, box-width: text`));
        await b.wait(async () => {
            const now = await ribbons();
            return now.length === 2 && now.every((r, i) => r.width < round[i].width);
        });
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => {
            const now = await ribbons();
            return now.length === 2 && now.every((r, i) => r.width === round[i].width);
        });
        if (boxMode === 'closed') await closeSourcePane(b);
        console.log(`PASS ${stage}`);

        stage = 'keys pressed before the page is placed are kept';
        // A page with turned frames takes keys needing its stops once the parent has placed its
        // frames from the publication graph. With that graph's reply held, the page that typing
        // brings is current but unplaced: Backspace and Delete pressed then are held in pending
        // input (nothing applied, nothing dropped) and applied at the exact caret once the graph
        // lands. `hold` releases the replies held so far and holds later ones while `on`.
        const hold = (on) =>
            b.evaluate(
                `(()=>{const w=window;if(!w.litrynHeldFetch){const f=w.fetch;w.litrynHeld=[];w.litrynHeldFetch=f;w.fetch=(r,o)=>{const p=f(r,o);return r==='publishing-state'&&w.litrynHolding?new Promise((y,n)=>w.litrynHeld.push(()=>p.then(y,n))):p}}w.litrynHolding=${on};w.litrynHeld.splice(0).forEach((g)=>g());return true})()`,
            );
        const unplaced = () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().framesKnown===false`,
            );
        const held = async (expected) => {
            assert.equal(await source(), expected, 'nothing applied before the page is placed');
            assert(
                await b.evaluate(
                    `window.litrynEditorFrame.continuing(document.querySelector(${jsHook('preview.frame')}).contentWindow)&&document.querySelector(${jsHook('preview.frame')}).contentDocument.activeElement?.id==='litryn-input'`,
                ),
                'the keys wait in the continuation, the page keeping the keyboard',
            );
        };
        // The lanterns reach past their page's edge, which makes its drawing larger: the pages keep
        // the scale they opened at, and the greeting its place.
        assert(
            await b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')[1];return Number(p.getAttribute('height'))>Number(p.getAttribute('data-paper').split(' ')[1])})()`,
            ),
            'a drawing larger than its page',
        );
        assert.equal(await scale(), opened, 'the pages at the scale they opened at');
        await textTool();
        await takesKeys();
        await b.click(inside.x, inside.y);
        await b.wait(async () => (await caretLine()).story === '@arch');
        // One key typed with the reply held (in Firefox, keys typed one by one would each wait
        // behind the held query, as commands do), then Backspace and two Deletes at once.
        const queued = example.replace(
            '{Welcome\nto the old harbour}',
            '{QWelcome\nto the old harbour}',
        );
        await hold(true);
        await b.type('Q');
        await until(queued);
        assert(await unplaced(), 'the typed page waits for its frames');
        await b.key('Backspace');
        await b.key('Delete');
        await b.key('Delete');
        await held(queued);
        await hold(false);
        await until(
            example.replace('{Welcome\nto the old harbour}', '{lcome\nto the old harbour}'),
        );
        await b.type('We');
        await until(example);
        console.log(`PASS ${stage}`);

        stage =
            'the swell, a frame on a path in a turned group: a click places a turned caret, typing';
        // The second page's swell is set along the quay's path inside a group turned 15 degrees,
        // with skew (its glyphs' verticals vertical in the group): a point a little up from one
        // glyph's baseline, in the group's coordinates, mapped through the group's transform
        // (20mm, 30mm, 15 degrees), places the caret in its story, turned, and typing writes there.
        const swellGlyph = await b.evaluate(
            `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview,g=w.litrynPreviewInstallation.glyphs(p.publication).filter(g=>g.page===1&&g.ink&&g.matrix[1]!==0&&g.matrix[2]===0&&g.matrix[0]>0);g.sort((a,b)=>a.matrix[4]-b.matrix[4]);return g.length>8?g[4].matrix:null})()`,
        );
        assert(swellGlyph, 'turned glyphs of the swell');
        await takesKeys();
        const onSwell = await b.evaluate(
            `(()=>{const m=${JSON.stringify(swellGlyph)},n=Math.hypot(m[0],m[1]),tx=m[0]/n,ty=m[1]/n,lx=m[4]+0.02*tx,ly=m[5]-0.06,r=15*Math.PI/180,x=Math.cos(r)*lx+Math.sin(r)*ly+20/25.4,y=-Math.sin(r)*lx+Math.cos(r)*ly+30/25.4,f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[1];s.scrollIntoView({block:'center'});const c=s.getScreenCTM(),a=f.getBoundingClientRect();return {x:a.x+c.a*x+c.c*y+c.e,y:a.y+c.b*x+c.d*y+c.f}})()`,
        );
        await b.click(onSwell.x, onSwell.y);
        try {
            await b.wait(async () => (await caretLine()).story === '@swell');
        } catch (error) {
            throw Error(
                `${error.message}: ${JSON.stringify(await caretLine())}; focus ${JSON.stringify(await focusLog())}`,
            );
        }
        // Vertical in the group (skew), turned with the group on the screen.
        const swellCaret = await b.evaluate(
            `(()=>{const r=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-native-edit=caret]').getBoundingClientRect();return {w:r.width,h:r.height}})()`,
        );
        assert(swellCaret.w > 1 && swellCaret.h > swellCaret.w, JSON.stringify(swellCaret));
        await b.type('X');
        await b.wait(async () => (await source()).length === example.length + 1);
        const swellTyped = await source();
        let changed = 0;
        while (swellTyped[changed] === example[changed]) changed++;
        assert(
            changed > example.indexOf('\\frame(swell') &&
                changed < example.indexOf('\\lantern(x: 24mm'),
            'typed into the swell',
        );
        await click(hook('edit.undo'));
        await until(example);
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS text on a path: turned and sheared glyphs painted, Along, Path side, Path ' +
                'align and Path effect from the frame inspector in one Undo step each, a caret turned with its glyph, typing, ' +
                'Backspace and a selection along the path',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
