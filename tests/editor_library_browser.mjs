// The House style journey through visible controls: an example opens with its library, the
// Dependencies panel shows its identity, a library edit recomposes the page while the
// document's source and Undo stay untouched, and the panel's own Undo restores the bytes. Open in
// Source edits the library in its own session, its Undo its own, the preview the document
// composed with it, and Back to document carries it back.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    closeEditStyle,
    examplesShown,
    openEditStyle,
    openSourcePane,
    closeSourcePane,
    setStyleField,
    sourceTextPoint,
    styleField,
    styleOrigin,
    styleReady,
    styleRow,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';
import { hook, jsFieldControl, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const shots = process.env.LITRYN_AUTHORING_SCREENSHOTS || '';
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.navigate(app.url);
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                ),
            );
        // As a person does: a menu's item is pressed in its open menu, which is brought up to date as
        // it opens.
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // The composed pages: line counts and glyph runs, which recomposition changes.
        // The pages as painted, without the caret and selection the page draws over them and what
        // the canvas does, once it has read the objects.
        const paint = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('section[data-page]')].map((e)=>{const c=e.cloneNode(true);c.querySelectorAll('[data-native-edit],[data-canvas]').forEach((n)=>n.remove());return e.dataset.page+':'+c.innerHTML}).join('|')`,
            );
        stage = 'examples';
        await ready();
        await b.evaluate('window.confirm=()=>true');
        await click(hook('file.examples'));
        await examplesShown(b);
        await b.evaluate(
            `[...document.querySelectorAll(${jsHook('examples.list', ' button')})].find(e=>e.textContent==='House style: report').click()`,
        );
        await b.wait(async () => (await state()).name === 'House report.litryn');
        await ready();
        const opened = await state();
        assert.equal(opened.authorized, true, 'the bundled example opens trusted');

        stage = "a library's gradient colours text from its style and its Lua";
        // `house.banner`'s `color: tide` and `\\house.flag`'s doc.color({color = 'tide'}): one
        // gradient, sea to rust across the frame, on "From sea to rust:" and "flag".
        const shades = await b.evaluate(
            `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.gradient&&g.ink).map(g=>JSON.stringify(g.gradient))})()`,
        );
        assert.equal(shades.length, 18, shades[0]);
        assert(
            shades.every((g) => g === shades[0]),
            shades.join('|'),
        );
        assert.equal(JSON.parse(shades[0]).stops.length, 2, shades[0]);
        // `\\house.outline`'s doc.format({text_stroke = 'pen'}): the library's line strokes the
        // word's glyphs, as a text-stroke written in source does.
        // "outline": seven glyphs, each pen 0.4pt on the page.
        const outlined = await b.evaluate(
            `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.stroke&&g.ink).map(g=>g.stroke)})()`,
        );
        assert.equal(outlined.length, 7, JSON.stringify(outlined));
        assert(
            outlined.every((s) => Math.abs(s.width - 0.4 / 72) < 1e-9),
            JSON.stringify(outlined[0]),
        );

        stage = "a library's artwork decorates the page, its visual command drawing its rule";
        // The report's decoration is the library's artwork `\\house.page-mark`, read in the
        // library's names: its `\\rule-mark`, a `returns: visual` command whose Lua is a
        // doc.rectangle 4.25in wide, is the library's: one painted shape that wide.
        await b.wait(() =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page');if(!s)return false;const w=s.getBoundingClientRect().width/s.viewBox.baseVal.width;return[...s.querySelectorAll('path,rect')].some((e)=>Math.abs(e.getBoundingClientRect().width/w-4.25)<0.01)})()`,
            ),
        );

        stage = "a library's visual command places the library's artwork";
        // The page mark's `\\stamp`, whose Lua is doc.place{'emblem', …, tint = 'sea'}: the
        // library's own `emblem`, an ellipse 2mm wide in the library's sea its `tint` input is
        // given, painted at the seal's centre.
        // Each painted path's width in inches and its fill, on the first page: its own geometry
        // (Firefox rounds client rectangles to device pixels).
        const paths = () =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page');if(!s)return[];const k=s.getScreenCTM().a;return[...s.querySelectorAll('path,ellipse')].map((e)=>[(e.getBBox().width*e.getScreenCTM().a)/k,getComputedStyle(e).fill])})()`,
            );
        const emblem = (all) =>
            all.some(
                ([width, fill]) =>
                    /^rgb\(46, 207, 230/.test(fill) && Math.abs(width - 2 / 25.4) < 0.002,
            );
        try {
            await b.wait(async () => emblem(await paths()));
        } catch (error) {
            throw Error(`${error.message}: ${JSON.stringify(await paths())}`);
        }

        stage = "a library's list dashes a line";
        // `dash: house.beat`, the library's `[2pt, 1.5pt]`: the sea underline under "the line
        // under these words" is drawn as rules 2pt long.
        const dashes = () =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page');if(!s)return[];const k=s.getScreenCTM().a;return[...s.querySelectorAll('path[data-rule]')].filter((e)=>/^rgb\\(46, 207, 230/.test(getComputedStyle(e).fill)).map((e)=>(e.getBBox().width*e.getScreenCTM().a)/k)})()`,
            );
        const beats = await dashes();
        assert(beats.length >= 5, JSON.stringify(beats));
        assert(
            beats.slice(0, -1).every((width) => Math.abs(width - 2 / 72) < 0.002),
            JSON.stringify(beats),
        );

        stage = "a library line's field dashes a line";
        // `dash: house.stitch.dash`, the `[1pt, 1pt]` of the library's line `stitch`: the rust
        // underline under "this one" is drawn as rules 1pt long.
        const rules = () =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page');if(!s)return[];const k=s.getScreenCTM().a;return[...s.querySelectorAll('path[data-rule]')].filter((e)=>!/^rgb\\(46, 207, 230/.test(getComputedStyle(e).fill)).map((e)=>(e.getBBox().width*e.getScreenCTM().a)/k)})()`,
            );
        const stitches = (await rules()).filter((width) => Math.abs(width - 1 / 72) < 0.002);
        assert(stitches.length >= 5, JSON.stringify(await rules()));

        stage = "a library's style boxes a paragraph";
        // `\\block(house.callout){…}`: the library's style's paragraph box, read in the library's
        // names: its fill `\\tint(sea, amount: 15%)` (#ddf7fb in the preview) across the A4
        // column (1in to 7.2677in) and its left edge the library's line `pen`, rust 0.4pt.
        const boxed = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path[data-graphic]')].map(e=>[e.getAttribute('fill'),e.getAttribute('stroke'),e.getAttribute('d')])`,
            );
        const callout = await boxed();
        assert(
            callout.some(
                ([fill, , d]) => fill === '#ddf7fb' && /^M 1\.0\d* [\d.]+ L 7\.267/.test(d),
            ),
            JSON.stringify(callout.map(([fill, stroke, d]) => [fill, stroke, d.slice(0, 40)])),
        );
        assert(
            callout.some(
                ([fill, stroke, d]) =>
                    fill === 'none' && stroke === '#e65c2e' && /^M 1\.0\d* [\d.]+ L 1\.0/.test(d),
            ),
        );

        stage = "a library's object style paints a frame, and a group's shadow";
        // The `page-mark` artwork's frame `tab`, `style: tab`: the library's fill (#ddf7fb), its
        // line `pen` (rust) as the stroke and its 1mm corner, which starts the outline 1mm in.
        // Its group, `style: lift`, takes the library's hard shadow: a copy of the tab's outline
        // in the library's `sea` (#2ecfe6).
        for (const painted of [
            ([fill, , d]) => fill === '#ddf7fb' && /^M 0\.7893\d* 0\.3\d* L 2\.0106/.test(d),
            ([, stroke, d]) => stroke === '#e65c2e' && /^M 0\.7893\d* 0\.3\d* L 2\.0106/.test(d),
            ([fill, , d]) => fill === '#2ecfe6' && /^M 0\.7893\d* 0\.3\d* L 2\.0106/.test(d),
        ]) {
            assert(
                callout.some(painted),
                JSON.stringify(callout.map(([fill, stroke, d]) => [fill, stroke, d.slice(0, 40)])),
            );
        }

        stage = "the library's style before its edit";
        await openEditStyle(b, 'house.body');
        const tracking = await styleOrigin(b, 'tracking');
        assert.match(tracking, /^Default/);
        await closeEditStyle(b);

        stage = 'panel';
        await click(hook('file.dependencies'));
        const panel = () =>
            b.evaluate(`document.querySelector(${jsHook('dependencies.list')}).textContent`);
        await b.wait(async () => /styles\/house\.litryn/.test(await panel()));
        const text = await panel();
        assert.match(text, /Ready/);
        assert.match(text, /Writable project source/);
        assert.match(text, /house\.body/);
        assert.match(text, /8 declared command/);
        if (shots) await b.screenshot(path.join(shots, 'dependencies.png'));

        stage = 'edit';
        const before = await paint();
        const button = (label) =>
            `[...document.querySelectorAll(${jsHook('dependencies.list', ' button')})].find(e=>e.textContent===${JSON.stringify(label)})`;
        await b.evaluate(`${button('Edit')}.click()`);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('dependencies.text')}).value.includes('font-size: 11pt')`,
            ),
        );
        await b.evaluate(
            `(()=>{const t=document.querySelector(${jsHook('dependencies.text')});t.value=t.value.replace('font-size: 11pt','font-size: 16pt, tracking: 0.03em');document.querySelector(${jsHook('dependencies.editor')}).requestSubmit();})()`,
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('dependencies.message')}).textContent.startsWith('Applied')`,
            ),
        );
        await ready();
        const edited = await state();
        assert.equal(edited.source, opened.source, 'the document source is unchanged');
        assert.equal(edited.revision, opened.revision, 'no document revision');
        assert.equal(edited.highWater, opened.highWater, 'no document history entry');
        assert((await paint()) !== before, 'the page recomposed from the new library bytes');
        assert(edited.libraryGeneration > opened.libraryGeneration);
        stage = 'the new supplier at the same document revision';
        await click(hook('dependencies.close'));
        await openEditStyle(b, 'house.body');
        assert.equal(await styleOrigin(b, 'tracking'), 'Written on this style');
        await closeEditStyle(b);
        await click(hook('file.dependencies'));

        stage = 'undo';
        await b.wait(() => b.evaluate(`!!${button('Undo library change')}`));
        await b.evaluate(`${button('Undo library change')}.click()`);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('dependencies.message')}).textContent.startsWith('Restored')`,
            ),
        );
        await ready();
        // Exact equality is proved on canonical facts natively; markup also carries the
        // publication identity, so here the restored page is compared by size alone.
        assert.equal(await paint(), before, 'restoring the bytes restores the page');
        await click(hook('dependencies.close'));
        await openEditStyle(b, 'house.body');
        assert.equal(await styleOrigin(b, 'tracking'), tracking, 'the library undo removed it');
        await closeEditStyle(b);
        await click(hook('file.dependencies'));
        await b.wait(() => b.evaluate(`!!${button('Edit')}`));

        // The library's values are the document's: its string shows as the kicker's text, and
        // its colour and line paint the kicker and heading (LANGUAGE "Project-local libraries").
        stage = 'values';
        await b.evaluate(`${button('Edit')}.click()`);
        // The box opens on the restored bytes, not the text it held before (Edit reads the file).
        await b.wait(() =>
            b.evaluate(
                `(()=>{const t=document.querySelector(${jsHook('dependencies.text')}).value;return !document.querySelector(${jsHook('dependencies.editor')}).hidden&&t.includes('font-size: 11pt')&&t.includes('"Autumn edition"');})()`,
            ),
        );
        await b.evaluate(
            `(()=>{const t=document.querySelector(${jsHook('dependencies.text')});t.value=t.value.replace('"Autumn edition"','"Winter issue"').replace('m: 60%','m: 30%');document.querySelector(${jsHook('dependencies.editor')}).requestSubmit();})()`,
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('dependencies.message')}).textContent.startsWith('Applied')`,
            ),
        );
        await ready();
        assert((await paint()) !== before, "the library's string and colour reached the page");
        assert.equal((await state()).source, opened.source, 'the document source is unchanged');
        await b.wait(() => b.evaluate(`!!${button('Undo library change')}`));
        await b.evaluate(`${button('Undo library change')}.click()`);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('dependencies.message')}).textContent.startsWith('Restored')`,
            ),
        );
        await ready();
        assert.equal(await paint(), before, 'restoring the bytes restores the page');
        await click(hook('dependencies.close'));

        // The stamp's Lua gives the emblem its `tint` input: `tint = 'rust'` in the library reaches
        // its artwork. Lua bytes changed, so the document asks for trust again.
        stage = 'input';
        await click(hook('file.dependencies'));
        await b.wait(async () => /styles\/house\.litryn/.test(await panel()));
        await b.evaluate(`${button('Edit')}.click()`);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const t=document.querySelector(${jsHook('dependencies.text')}).value;return !document.querySelector(${jsHook('dependencies.editor')}).hidden&&t.includes("tint = 'sea'");})()`,
            ),
        );
        await b.evaluate(
            `(()=>{const t=document.querySelector(${jsHook('dependencies.text')});t.value=t.value.replace("tint = 'sea'","tint = 'rust'");document.querySelector(${jsHook('dependencies.editor')}).requestSubmit();})()`,
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('dependencies.message')}).textContent.startsWith('Applied')`,
            ),
        );
        await click(hook('dependencies.close'));
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('scripts.trust')}).hidden`),
        );
        await click(hook('scripts.trust'));
        await b.wait(async () => (await state()).trusted);
        await ready();
        // The 2mm dot is rust now (red high, blue low), no longer sea.
        const rustEmblem = (all) =>
            all.some(([width, fill]) => {
                const rgb = /^rgb\((\d+), (\d+), (\d+)/.exec(fill);
                return rgb && +rgb[1] > 200 && +rgb[3] < 90 && Math.abs(width - 2 / 25.4) < 0.002;
            });
        try {
            await b.wait(async () => {
                const all = await paths();
                return rustEmblem(all) && !emblem(all);
            });
        } catch (error) {
            throw Error(`${error.message}: ${JSON.stringify(await paths())}`);
        }
        assert.equal((await state()).source, opened.source, 'the document source is unchanged');

        // A library's style is applied from the Styles dock but edited in its library's own
        // source: its row is marked read-only, and Edit Style shows it with every field disabled.
        stage = "a library's styles are read-only in Styles";
        const houseBody = await styleRow(b, 'house.body');
        assert.match(
            await b.evaluate(`document.querySelector(${JSON.stringify(houseBody)}).textContent`),
            /house library, read-only/,
        );
        await openEditStyle(b, 'house.body');
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('edit-style.state')}).textContent.includes('library house')&&document.querySelector(${JSON.stringify(styleField('font-size'))}).disabled&&document.querySelector(${JSON.stringify(styleField('leading'))}).disabled`,
            ),
        );
        await closeEditStyle(b);

        // What it says there: a style of the document's own, made from a paragraph with the
        // library's, is based on it and is changed here.
        stage = "a library's style changed in this document alone";
        await b.viewport(1440, 900); // Properties, whose style bar makes it, stands beside the page.
        const written = async () => Buffer.from((await state()).source, 'base64').toString();
        const report = await written();
        await openSourcePane(b);
        await b.clickAt(sourceTextPoint('callout boxes', 3));
        await b.reveal(hook('style-bar.new-from-selection'));
        await b.clickElement(hook('style-bar.new-from-selection'));
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('new-style.dialog')})?.open===true`),
        );
        await b.evaluate(
            `(()=>{const e=document.querySelector(${jsFieldControl('new-style.name')});e.value='Note';e.dispatchEvent(new Event('input',{bubbles:true}))})()`,
        );
        await b.clickElement(hook('new-style.create'));
        await styleReady(b, 'Note');
        assert.match(await written(), /\\style\(\s*Note,\s*base:\s*house\.callout\s*\)/);
        assert((await written()).includes('\\block(Note){The library'), 'the paragraph takes it');
        assert.equal(await styleOrigin(b, 'font-size'), 'From the style house.body');
        assert.equal(await styleOrigin(b, 'leading'), 'From the style house.body');
        assert.equal(
            await b.evaluate(
                `document.querySelector(${JSON.stringify(styleField('font-size'))}).placeholder`,
            ),
            'house.body',
            'the supplier stands in for a value written in another file',
        );
        await setStyleField(b, 'font-size', '12pt');
        await b.wait(async () =>
            /\\style\(\s*Note,\s*font-size:\s*12pt,\s*base:\s*house\.callout\s*\)/.test(
                await written(),
            ),
        );
        await styleReady(b, 'Note');
        assert.equal(await styleOrigin(b, 'font-size'), 'Written on this style');
        await closeEditStyle(b);
        await closeSourcePane(b);
        for (let k = 0; k < 2; k++) {
            const before = await written();
            await click(hook('edit.undo'));
            await b.wait(async () => (await written()) !== before);
            await ready();
        }
        assert.equal(await written(), report);

        // Open in Source opens the library in its own session: its Source and Undo are the
        // library's, and the preview is the document composed with its bytes. Back to document
        // reopens the document with the library as it now is.
        // A page painted whole or patched in place differs only in its grouping.
        const bare = (painted) => painted.replace(/<\/?g>/g, '');
        // Each page's glyphs, a count that moves with its lines: from the preview's paint once
        // an installation drew it (glyphs or a canvas), and from the glyph runs a fresh load
        // places. A page's line count is in the publication packet alone, which the preview
        // reads but does not expose.
        const pageLines = async () => {
            let counts = null;
            await b.wait(
                async () =>
                    (counts = await b.evaluate(
                        `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication),n=[];if(g?.length)for(const x of g)n[x.page]=(n[x.page]||0)+1;else for(const s of w.document.querySelectorAll('section[data-page]'))n[Number(s.dataset.page)]=[...s.querySelectorAll('g[data-glyphs]')].reduce((c,r)=>c+r.getAttribute('data-glyphs').split('|').reduce((k,l)=>k+(l?l.split(';').length:0),0),0);return n.some((c)=>c)?[...n].map((c)=>c||0).join('|'):null})()`,
                    )) !== null,
            );
            return counts;
        };
        stage = 'a library opens in its own session';
        const house = await state();
        const reportPaint = bare(await paint());
        const reportLines = await pageLines();
        await click(hook('file.dependencies'));
        await b.wait(() => b.evaluate(`!!${button('Open in Source')}`));
        await b.evaluate(`${button('Open in Source')}.click()`);
        // The host's state is read as it stands, mid-request too: the library's session names
        // its book once Open has joined it, a step after the document changes.
        await b.wait(async () => {
            const now = await state();
            return now.document !== house.document && now.book !== null;
        });
        const own = await state();
        assert.deepEqual(own.book, { main: 'main.litryn', path: 'styles/house.litryn' });
        assert.match(Buffer.from(own.source, 'base64').toString(), /font-size: 11pt/);
        if (!(await state()).authorized) await click(hook('scripts.trust'));
        await b.wait(async () => (await state()).authorized);
        await ready();
        assert.equal(bare(await paint()), reportPaint, "the preview is the document's own pages");
        const sourceText = async () => Buffer.from((await state()).source, 'base64').toString();
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();const at=v.state.doc.toString().indexOf('font-size: 11pt');v.dispatch({changes:{from:at+11,to:at+13,insert:'16'},userEvent:'input.type'})})()`,
        );
        await b.wait(async () => (await sourceText()).includes('font-size: 16pt'));
        await ready();
        const largerPaint = bare(await paint());
        const largerLines = await pageLines();
        assert.notEqual(largerLines, reportLines, 'the larger text sets fewer lines a page');
        assert.notEqual(largerPaint, reportPaint, 'the page recomposed from the edited library');

        stage = "Undo in the library's session is the library's own";
        await click(hook('edit.undo'));
        await b.wait(async () => (await sourceText()).includes('font-size: 11pt'));
        await ready();
        assert.equal(bare(await paint()), reportPaint, 'Undo restores the page');
        await click(hook('edit.redo'));
        await b.wait(async () => (await sourceText()).includes('font-size: 16pt'));
        await ready();

        // A reload keeps the library's session: the session names its context, so the page
        // still shows the document composed with the edited library and offers the way back.
        stage = 'a reloaded library session keeps its document';
        await b.navigate(app.url, { acceptBeforeUnload: true });
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        assert.deepEqual((await state()).book, own.book);
        assert.match(await sourceText(), /font-size: 16pt/);
        if (!(await state()).authorized) await click(hook('scripts.trust'));
        await b.wait(async () => (await state()).authorized);
        await ready();
        assert.equal(
            await pageLines(),
            largerLines,
            'the reloaded preview is the composed document',
        );

        stage = 'Back to document carries the library as it now is';
        await click(hook('file.dependencies'));
        await b.wait(() => b.evaluate(`!!${button('Back to document')}`));
        await b.evaluate(`${button('Back to document')}.click()`);
        await b.wait(async () => (await state()).document !== own.document);
        const back = await state();
        assert.equal(back.source, house.source, "the document's own bytes are unchanged");
        assert.equal(back.book ?? null, null);
        if (!back.authorized) await click(hook('scripts.trust'));
        await b.wait(async () => (await state()).authorized);
        await ready();
        assert.equal(
            await pageLines(),
            largerLines,
            'the document composes with the edited library',
        );
        await click(hook('file.dependencies'));
        await b.wait(() => b.evaluate(`!!${button('Edit')}`));
        await b.evaluate(`${button('Edit')}.click()`);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('dependencies.text')}).value.includes('font-size: 16pt')`,
            ),
        );
        await click(hook('dependencies.cancel'));
        await click(hook('dependencies.close'));

        // A bare file opens with its library missing and a located problem; Supply resolves it,
        // and text forwarded through a library command is typed into in the document itself.
        stage = 'supply';
        const directory = temporaryDirectory('litryn-library-browser-');
        const library = path.join(directory, 'lib.litryn');
        const documentFile = path.join(directory, 'forward.litryn');
        await fs.copyFile('examples/house-style/styles/house.litryn', library);
        const line = 'Forwarded words that run most of the way across the first line of this page';
        const doc = storySource('\\use(house, file: "lib.litryn")\n\n', `\\house.note{${line}}`);
        await fs.writeFile(documentFile, doc);
        const previous = (await state()).document;
        await b.files(hook('file.open-input'), [documentFile]);
        await b.wait(async () => (await state()).document !== previous);
        await click(hook('file.dependencies'));
        await b.wait(async () => /Missing file/.test(await panel()));
        await b.evaluate(
            `(()=>{document.querySelector(${jsHook('dependencies.file')}).click=()=>{};${button('Supply file…')}.click()})()`,
        );
        await b.files(hook('dependencies.file'), [library]);
        await b.wait(async () => /Ready/.test(await panel()));
        assert.match(await panel(), /Contains Lua/);
        await click(hook('dependencies.close'));
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('scripts.trust')}).hidden`),
        );
        await click(hook('scripts.trust'));
        await b.wait(async () => (await state()).trusted);
        await ready();

        stage = 'forward';
        const box = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=3;p.y=1.15;const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};})()`,
        );
        await b.click(box.x, box.y);
        await b.type('Z');
        await b.wait(async () =>
            /\\house\.note\{[^}]*Z[^}]*\}/.test(
                Buffer.from((await state()).source, 'base64').toString(),
            ),
        );
        await ready();
        await fs.rm(directory, { recursive: true, force: true });
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
