// Books in the running editor (LANGUAGE §7, Includes). The "A book in three files" example
// opens from the gallery with its two chapters: the preview shows every file's pages, numbered
// across the files; the main file's own settings are edited from the preview (Document
// identity writes its \document, one Undo step; Pages sets its paginate's numbering, and a
// chapter's refuses with the reason; Properties sets its paginate's margin and Pages its decorations, and
// a chapter's refuse; a figure pasted into it takes its Align from Structure; on a page of its
// own a frame is drawn and a rectangle moved; Pages adds a page to it; Earlier swaps two of its
// pages, and refuses past a chapter's; Fit frame to text writes its frame's height, measured in
// the book; a font added from Dependencies is declared in it);
// File → Dependencies lists each included file, opens one within its book (its own source, the
// chapter's exact bytes, the whole book composed with its numbers; Rename id on its heading
// renames the main file's references with it, one Undo step), keeps its book after a reload (on the Wasm route through a local recovery
// Restore), opens a sibling within the book, and goes back to the book with both files'
// current bytes; a chapter includes a file in turn (twice in the book refuses; once, the book
// composes in reading order); a chapter's \lua helper and Lua command run once the book's
// one grant is given; a frame of the main file that a chapter's story lists is deleted from
// Layers with that list's entry, one Undo step over both files.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    chooseFromMenu,
    clickExample,
    openAdvanced,
    openLayers,
    openSourcePane,
    queriesQuiet,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, hookKey, jsHook, jsRefusal } from './editor_hooks.mjs';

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
const book = await fs.readFile('examples/book/book.litryn', 'utf8');
const chapter = await fs.readFile('examples/book/chapters/one.litryn', 'utf8');
const second = await fs.readFile('examples/book/chapters/two.litryn', 'utf8');
const lua =
    "\\lua{function times() return 'twice' end}\n\\command(tides){ return doc.text(times()) }\n";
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
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
                ),
            );
        // The preview's pages, and the outline of every heading the book composes.
        const pages = () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.document.querySelectorAll('svg.page').length`,
            );
        const outline = () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('outline.entry')})].map((e)=>e.textContent.replace(/\\s+/g,' ').trim())`,
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // The Source caret at an offset, focused by a click in its visible middle (as the endnotes
        // journey does), then typing there.
        const typeAt = async (offset, text) => {
            await openSourcePane(b);
            await b.clickElement('.cm-scroller', { x: 40 });
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector('.cm-content').contains(document.activeElement)`,
                ),
            );
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${offset}},scrollIntoView:true});v.focus()})()`,
            );
            await b.type(text);
        };
        // Source's text from `from` to `to` replaced, as a person does it: selected, then pasted or
        // deleted over. Straight after another file is shown it takes its turn behind the caret's
        // return to where it rested there (EDITOR_APP "The caret").
        const replace = async (from, to, text, userEvent) => {
            await openSourcePane(b);
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({selection:{anchor:${from},head:${to}},userEvent:'select'});v.dispatch({...v.state.replaceSelection(${JSON.stringify(text)}),userEvent:'${userEvent}'})})()`,
            );
        };
        const dependencies = async () => {
            await click(hook('menu.file'));
            await click(hook('file.dependencies'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('dependencies.dialog')}).open&&!!document.querySelector(${jsHook('dependencies.list', ' article')})`,
                ),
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

        stage = 'the book opens with its chapters';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'A book in three files');
        await b.wait(async () => (await source()) === book);
        await ready();
        let now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);

        stage = "every file's pages, numbered across the files";
        await b.wait(async () => (await pages()) === 5);
        // The Outline lists them once its tab is open.
        await click(hook('left.outline'));
        await b.wait(async () => (await outline()).some((e) => /4 The sea wall/.test(e)));
        const headings = await outline();
        for (const label of ['1 The weir', '2 The ford', '3 The tide', '4 The sea wall'])
            assert(
                headings.some((e) => e.includes(label)),
                label + ' in ' + JSON.stringify(headings),
            );

        stage = "the main file's own settings are edited from the book's preview";
        const revision = now.revision;
        await click(hook('file.document-settings'));
        const author = hook('identity.author') + ' input';
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(author)}).getBoundingClientRect().width>0`,
            ),
        );
        await click(author);
        await b.key('a', ['Control']);
        await b.type('Someone');
        await b.key('Enter');
        await b.wait(async () => /author: ?"Someone"/.test(await source()));
        await ready();
        now = await state();
        assert(now.revision > revision);
        assert.equal(now.renderStatus, 0, now.diagnostic);
        await b.wait(async () => (await pages()) === 5);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === book);
        await ready();

        stage = "the main file's page numbering from Pages; a chapter's refuses";
        // The main file's own records are edited from the preview as in one file; another
        // file's refuse with the reason and leave every file unchanged.
        if (
            !(await b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('pages.panel')})).display!=='none'`,
            ))
        )
            await click(hook('pages.toggle'));
        // A page chosen in Pages: Properties shows its numbering, on the page's producer.
        const ownerOf = async (i) => {
            await click(`${hook('pages.list')} li:nth-child(${i}) ${hook('pages.select')}`);
            await b.wait(() =>
                b.evaluate(
                    `!document.querySelector(${jsHook('page-numbering.style', ' .kit-dropdown__trigger')}).disabled&&document.querySelector(${jsHook('properties.page')}).dataset.owner.length>0`,
                ),
            );
            return b.evaluate(`document.querySelector(${jsHook('properties.page')}).dataset.owner`);
        };
        // Choosing a style commits it.
        const roman = () =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('page-numbering.style', ' .kit-dropdown__trigger')});s.value="roman";s.dispatchEvent(new Event("change",{bubbles:true}))})()`,
            );
        assert.match(await ownerOf(1), /opening/);
        await roman();
        await b.wait(async () => /numbering: ?roman/.test(await source()));
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === book);
        await ready();
        let river = 0;
        for (let i = 2; i <= 5 && !river; ++i) if (/river/.test(await ownerOf(i))) river = i;
        assert(river > 0, 'a page of chapter one');
        const kept = (await state()).revision;
        await roman();
        await b.wait(async () =>
            /changed in the file that holds it: open that file from File › Dependencies/.test(
                await b.evaluate(
                    `document.querySelector(${jsHook('page-numbering.error')}).textContent`,
                ),
            ),
        );
        assert.equal(await source(), book);
        assert.equal((await state()).revision, kept);

        stage = "the main file's flow, decorations and figure from the preview; a chapter's refuse";
        // An artwork and a figure pasted into the main file (one Undo step), then three more of
        // its records edited from the preview, each one Undo step on its own line of Source; the
        // same edits of chapter one's paginate refuse with the reason, every file unchanged.
        const mark = '\\artwork(mark){\\rectangle(width: 0.6in, height: 0.3in, fill: black)}\n';
        const figure = '\\figure(mark){\\mark(alt: "A mark")\\caption{A mark.}}\n\n';
        const opening = book.indexOf('\\paginate(opening)');
        const contents = book.indexOf('\\contents(depth');
        assert(opening > 0 && contents > opening);
        const pasted =
            book.slice(0, opening) +
            mark +
            book.slice(opening, contents) +
            figure +
            book.slice(contents);
        await openSourcePane(b);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:[{from:${opening},insert:${JSON.stringify(mark)}},{from:${contents},insert:${JSON.stringify(figure)}}],userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()) === pasted);
        await ready();
        now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);
        // Only the opening paginate's own options changed.
        const onOpening = (text) =>
            text !== pasted &&
            text.replace(/\\paginate\(opening[^{]*\{/, '\\paginate(opening){') === pasted;
        const back = async () => {
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === pasted);
            await ready();
        };
        // A refusal in the line its control writes (`line`, a hook's selector).
        const refused = async (line = hook('properties.action-error')) => {
            await b.wait(async () =>
                /changed in the file that holds it: open that file from File › Dependencies/.test(
                    await b.evaluate(`document.querySelector(${JSON.stringify(line)}).textContent`),
                ),
            );
            assert.equal(await source(), pasted);
        };
        const set = (selector, value, event) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.value=${JSON.stringify(value)};e.dispatchEvent(new Event(${JSON.stringify(event)},{bubbles:true}))})()`,
            );
        // A page's paginate in Properties: its left margin, then a decoration added to it.
        const flowAndDecoration = async (page, own) => {
            assert.equal(await ownerOf(page), own ? 'opening' : 'river');
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('properties.paginate')}).hidden`),
            );
            const before = (await state()).revision;
            await set(hookKey('paginate.length', 'margin.left') + ' input', '0.5in', 'change');
            if (own) {
                await b.wait(async () => onOpening(await source()));
                assert.match(await source(), /\\paginate\(opening,[^{]*left: ?0\.5in/);
                await ready();
                await back();
            } else {
                await refused(hook('paginate.error'));
                assert.equal((await state()).revision, before);
            }
            // The page's Decorations: a page a paginate makes paints that paginate's.
            assert.equal(await ownerOf(page), own ? 'opening' : 'river');
            await chooseFromMenu(b, fieldControl('decoration.artwork'), 'mark');
            await click(hook('decoration.add'));
            if (own) {
                await b.wait(async () => onOpening(await source()));
                assert.match(
                    await source(),
                    // One decoration stands alone; the book's footer is none of them.
                    /\\paginate\(opening,[^{]*decorations: ?mark[,)]/,
                );
                await ready();
                await back();
            } else {
                await refused(hook('decoration.error'));
                assert.equal((await state()).revision, before);
            }
        };
        await flowAndDecoration(1, true);
        await flowAndDecoration(river, false);
        // The pasted figure, clicked on the page: its Align applies to the main file's \\figure.
        // It is measured again for each try, since a click while the paint settles selects nothing.
        const figured = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),e=f.contentDocument.querySelector('[data-figure] path,[data-figure] rect');if(!e)return null;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
            );
        for (let attempt = 0; ; attempt++) {
            await b.wait(async () => !!(await figured()));
            const at = await figured();
            await b.click(at.x, at.y);
            try {
                await b.wait(
                    () =>
                        b.evaluate(
                            `!document.querySelector(${jsHook('structure.figure-form')}).hidden`,
                        ),
                    80,
                );
                break;
            } catch (error) {
                if (attempt === 3) throw error;
            }
        }
        // What the click chose is read by now: the form it opened stands still under the pointer.
        await queriesQuiet(b);
        await set(hook('figure.align'), 'end', 'change');
        await click(hook('figure.apply'));
        await b.wait(async () => /\\figure\(mark, ?align: ?end\)\{/.test(await source()));
        assert.equal(
            (await source()).replace(/\\figure\(mark, ?align: ?end\)/, '\\figure(mark)'),
            pasted,
        );
        await ready();
        await back();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === book);
        await ready();
        await click(hook('pages.toggle'));

        stage = "a frame drawn and a shape moved on the main file's own page";
        // A page of the main file's own, pasted before the opening (one Undo step): Draw text
        // frame writes a frame with a story of its own on it, and Select objects moves its
        // rectangle, each one Undo step of the main file. (A chapter's page refuses both; the
        // engine's books test shows it.)
        const plate =
            '\\page(plate, size: a6){\\rectangle(x: 0.5in, y: 0.5in, width: 1in, height: 0.5in, fill: black)}\n';
        const paged = book.slice(0, opening) + plate + book.slice(opening);
        await openSourcePane(b);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${opening},insert:${JSON.stringify(plate)}},userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()) === paged);
        await ready();
        await b.wait(async () => (await pages()) === 6);
        const pagePoint = (page, x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[${page}],at=()=>{const p=s.createSVGPoint();p.x=${x};p.y=${y};return p.matrixTransform(s.getScreenCTM());};let q=at();const h=f.clientHeight,w=f.clientWidth;if(q.y<40||q.y>h-40||q.x<20||q.x>w-20){f.contentWindow.scrollBy(q.x<20||q.x>w-20?q.x-w/2:0,q.y-h/2);q=at();}const r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};})()`,
            );
        await click(hook('tool.frame'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector("[data-publishing-draw]")`,
            ),
        );
        await queriesQuiet(b);
        await pagePoint(0, 2.25, 2.5);
        await b.drag(await pagePoint(0, 1.5, 2), await pagePoint(0, 3, 3));
        await b.wait(async () => /\\frame\(\s*frame1,/.test(await source()));
        await ready();
        const drawn = await source();
        assert.match(drawn, /\\page\(plate, size: a6\)\{[^]*\\frame\(\s*frame1,[^]*\}\n\\paginate/);
        assert.match(drawn, /\\story\(story1, through: frame1\)\{\}/);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === paged);
        await ready();
        await click(hook('tool.select'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object][aria-label^="rectangle"]')`,
            ),
        );
        await queriesQuiet(b);
        const gesture = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),g=f.contentDocument.querySelector('[data-publishing-object][aria-label^="rectangle"]'),e=g.querySelector('rect'),svg=g.ownerSVGElement;e.scrollIntoView({block:'center'});const x=Number(e.getAttribute('x'))+.15,y=Number(e.getAttribute('y'))+.15,m=svg.getScreenCTM(),r=f.getBoundingClientRect(),p=svg.createSVGPoint();p.x=x;p.y=y;const q=p.matrixTransform(m);return{start:{x:r.x+q.x,y:r.y+q.y},inch:m.a};})()`,
        );
        await b.dragBy(gesture.start, gesture.inch / 4, gesture.inch / 4);
        const moved = /\\rectangle\(x: 0\.75in, y: 0\.75in/;
        await b.wait(async () => moved.test(await source()));
        assert.equal((await source()).replace(moved, '\\rectangle(x: 0.5in, y: 0.5in'), paged);
        await ready();
        await click(hook('tool.select'));
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === paged);
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === book);
        await ready();
        await b.wait(async () => (await pages()) === 5);

        stage = "Layers ungroups and renames on the main file's own page";
        // A page of the main file's own with a group and a frame its own story lists, pasted
        // before the opening (one Undo step): from Layers, Ungroup writes the rectangle where
        // the group placed it and Rename renames the frame with its `through:` entry, each one
        // Undo step of the main file; the chapters are not touched. (The engine's books test
        // renames a frame, an artwork and an outline whose references stand in another file.)
        const slipPage =
            '\\page(slip-page, size: a6){\\group(x: 0.5in, y: 0.5in){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.5in, fill: black)}\n' +
            '\\frame(slip, x: 10mm, y: 60mm, width: 40mm, height: 10mm)}\n' +
            '\\story(slips, through: [slip]){Slip.}\n';
        const layered = book.slice(0, opening) + slipPage + book.slice(opening);
        await openSourcePane(b);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${opening},insert:${JSON.stringify(slipPage)}},userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()) === layered);
        await ready();
        await b.wait(async () => (await pages()) === 6);
        if (
            !(await b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('pages.panel')})).display!=='none'`,
            ))
        )
            await click(hook('pages.toggle'));
        // A row of the list of the revision before refuses its click: the pasted page is listed.
        await b.wait(() =>
            b.evaluate(`document.querySelectorAll(${jsHook('pages.list', ' > li')}).length===6`),
        );
        await openLayers(b);
        await click(`${hook('pages.list')} li:nth-child(1) ${hook('pages.select')}`);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('layers.list', ' li[data-kind=group]')})&&!!document.querySelector(${jsHook('layers.list', ' li[data-layer=slip]')})`,
            ),
        );
        await click(`${hook('layers.list')} li[data-kind=group] ${hook('layers.select')}`);
        await click(hook('object.ungroup'));
        const ungrouped =
            /\\page\(slip-page, size: a6\)\{\\rectangle\(x: 0\.5in, y: 0\.5in, width: 1in/;
        await b.wait(async () => ungrouped.test(await source()));
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === layered);
        await ready();
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('layers.list', ' li[data-layer=slip]')})`,
            ),
        );
        await click(`${hook('layers.list')} li[data-layer=slip] ${hook('layers.select')}`);
        // Rename… from the row's menu (Shift+F10) shows the Name form.
        await b.evaluate(
            `document.querySelector(${JSON.stringify(`${hook('layers.list')} li[data-layer=slip] ${hook('layers.select')}`)}).focus()`,
        );
        await b.key('F10', ['Shift']);
        await click(hook('layers.menu-rename'));
        await b.evaluate(
            `(()=>{const n=document.querySelector(${jsHook('object.name')});n.value='note';n.dispatchEvent(new Event('input',{bubbles:true}))})()`,
        );
        await click(hook('object.rename'));
        await b.wait(async () =>
            (await source()).includes('\\story(slips, through: [note]){Slip.}'),
        );
        assert.equal(
            (await source())
                .replace('\\frame(note,', '\\frame(slip,')
                .replace('through: [note]', 'through: [slip]'),
            layered,
        );
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === layered);
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === book);
        await ready();
        await b.wait(async () => (await pages()) === 5);

        stage = "a page added from Pages is the main file's";
        // On a chapter's paper, the new \page follows the main file's last declaration (its
        // last \include, so the book ends with it), one Undo step; the chapters are unchanged.
        // That paper is the document's a6, so the page writes none.
        if (
            !(await b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('pages.panel')})).display!=='none'`,
            ))
        )
            await click(hook('pages.toggle'));
        await click(`${hook('pages.list')} li:nth-child(${river}) ${hook('pages.select')}`);
        await click(hook('pages.add'));
        await b.wait(async () => (await source()) !== book);
        const added = await source();
        const page = /\n\\page(?=\n|$)/;
        assert.equal(added.replace(page, ''), book);
        assert(
            added.search(page) > book.lastIndexOf('\\include('),
            'after the last \\include: the book ends with it',
        );
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === book);
        await ready();

        stage = "Pages → Earlier moves the main file's own pages; past a chapter's it refuses";
        // Two pages pasted after the last \include (one Undo step): Earlier on the second swaps
        // their declarations in the main file; Earlier again would pass chapter two's paginate,
        // which is that file's: refused, nothing changed. Undo restores the book.
        const ends = '\\page(endpaper, size: a6){}\n\\page(colophon, size: a6){}\n';
        const ended = book + ends;
        await openSourcePane(b);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${book.length},insert:${JSON.stringify(ends)}},userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()) === ended);
        await ready();
        const openProperties = async () => {
            if (!(await b.evaluate(`document.querySelector(${jsHook('properties.panel')}).hidden`)))
                await click(hook('properties.toggle'));
            await click(hook('properties.toggle'));
            await openAdvanced(b);
        };
        // The page chosen in Pages, from the last: Page › Move Page Earlier moves it.
        const earlier = async (id) => {
            const count = await b.evaluate(
                `document.querySelectorAll(${jsHook('pages.list', ' li')}).length`,
            );
            let at = count;
            while (at > 0 && (await ownerOf(at)) !== id) at--;
            assert(at > 0, `page ${id} listed`);
            await click(hook('menu.page'));
            await click(hook('page-menu.earlier'));
        };
        await openProperties();
        await earlier('colophon');
        const reordered = book + '\\page(colophon, size: a6){}\n\\page(endpaper, size: a6){}\n';
        await b.wait(async () => (await source()) === reordered);
        await click(hook('properties.toggle'));
        await ready();
        await openProperties();
        await earlier('colophon');
        // The engine's own refusal (included), not a stale-panel error.
        await b.wait(() =>
            b.evaluate(`${jsRefusal}.includes('This is changed in the file that holds it')`),
        );
        assert.equal(await source(), reordered);
        await click(hook('properties.toggle'));
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === ended);
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === book);
        await ready();

        stage = "Fit frame to text on the main file's own frame, measured in the book";
        // A page with a frame too short for its story, pasted after the last \include (one Undo
        // step): Fit writes that frame's height in the main file alone; Undo restores it.
        const slip =
            '\\page(slip, size: a6){\\frame(note, x: 12mm, y: 14mm, width: 60mm, height: 5mm)}\n' +
            '\\story(notes, through: [note]){The weir, the reach, the tide and the sea, walked over three summers from the first lock to the bar.}\n';
        const slipped = book + slip;
        await openSourcePane(b);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${book.length},insert:${JSON.stringify(slip)}},userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()) === slipped);
        await ready();
        await openProperties();
        // Review lists the overset story among the problems; Select Frame chooses the frame it
        // runs out of, where Properties' Story section offers Fit frame to text.
        const pressed = (hooked) =>
            b.evaluate(
                `[...document.querySelectorAll(${JSON.stringify(hooked)})].some(e=>e.getAttribute('aria-pressed')==='true'||e.getAttribute('aria-checked')==='true'||e.checked)`,
            );
        const workspace = (await pressed(hook('view.workspace-design')))
            ? hook('view.workspace-design')
            : hook('view.workspace-write');
        await click(hook('view.workspace-review'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(hook('problems.capacity') + ' [data-test-key="notes"]')})?.textContent.includes('overset')`,
            ),
        );
        await ready();
        await click(
            `${hook('problems.capacity')} [data-test-key="notes"] ${hook('problems.capacity-show')}`,
        );
        await b.wait(() =>
            b.evaluate(
                `[...document.querySelectorAll(${JSON.stringify(hookKey('properties.object', 'note'))})].some(e=>!e.hidden)`,
            ),
        );
        await click(hook('story.fit-frame'));
        const fitted = /height: 5mm\)/;
        await b.wait(async () => {
            const text = await source();
            return text !== slipped && !fitted.test(text);
        });
        assert.equal(
            (await source()).replace(/(\\frame\(note, [^)]*height: )[^)]*\)/, '$15mm)'),
            slipped,
        );
        await click(hook('properties.toggle'));
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === slipped);
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === book);
        await ready();
        await click(workspace);

        stage = 'a font added from Dependencies is declared in the main file';
        // The file joins the project and one \\font follows the main file's last declaration,
        // one Undo step; the chapters are unchanged. (One face alone leaves the bold headings
        // without theirs, so the book refuses until Undo.)
        await dependencies();
        await b.files(hook('dependencies.font-file'), [
            path.resolve('dependencies/fonts/tinos/Tinos-Regular.ttf'),
        ]);
        const declared = '\n\\font("Tinos", file: "fonts/Tinos-Regular.ttf")';
        await b.wait(async () => (await source()).includes(declared));
        assert.equal((await source()).replace(declared, ''), book);
        // Declaring the face refreshes Dependencies after the source changes. The book
        // cannot render with just the regular face, so wait for the import's own result.
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('dependencies.message')}).textContent.includes('Declared one face of Tinos.')`,
            ),
        );
        await click(hook('dependencies.close'));
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === book);
        await ready();

        stage = 'Dependencies lists the included files';
        await dependencies();
        const listed = await b.evaluate(
            `[...document.querySelectorAll(${jsHook('dependencies.list', ' [data-included]')})].map(e=>[e.dataset.included,e.textContent])`,
        );
        assert.deepEqual(
            listed.map(([p]) => p),
            ['chapters/one.litryn', 'chapters/two.litryn'],
        );
        assert(listed.every(([, t]) => /edited in its own session/.test(t)));

        stage = 'an included file opens within its book';
        await click(`${hook('dependencies.list')} [data-included="chapters/one.litryn"] button`);
        await b.wait(async () => (await source()) === chapter);
        await ready();
        now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);
        // The whole book, its numbers the book's: the main file's style numbers this heading.
        await b.wait(async () => {
            const within = await outline();
            return (
                within.some((e) => e.includes('1 The weir')) &&
                within.some((e) => /The tide/.test(e))
            );
        });
        await b.wait(async () => (await pages()) === 5);

        stage = "a label renamed in the chapter's session renames the book's references";
        // Rename id on the chapter's heading: its \\heading and the main file's two \\ref change in
        // one transaction, one Undo step (LANGUAGE §7). Dependencies downloads the main file's
        // bytes as this session now holds them, and Back to book carries them.
        const mainBytes = async () => {
            await dependencies();
            await b.evaluate(
                `(()=>{window.journeyBlob=null;const make=URL.createObjectURL,click=HTMLAnchorElement.prototype.click;URL.createObjectURL=(blob)=>{window.journeyBlob=blob;return '#'};HTMLAnchorElement.prototype.click=function(){URL.createObjectURL=make;HTMLAnchorElement.prototype.click=click}})()`,
            );
            await click(`${hook('dependencies.list')} [data-included="book.litryn"] button`);
            await b.wait(() => b.evaluate('!!window.journeyBlob'));
            const text = await b.evaluate('window.journeyBlob.text()');
            await click(hook('dependencies.close'));
            return text;
        };
        // Let the outline reveal finish before moving focus to the label. Exercise
        // the actual field, including the keyboard and the commit on Rename.
        const rename = async (label) => {
            await ready();
            await click(hook('structure.label'));
            await b.key('a', ['Control']);
            await b.type(label);
            assert.equal(
                await b.evaluate(`document.querySelector(${jsHook('structure.label')}).value`),
                label,
            );
            await click(hook('structure.label-rename'));
        };
        const entry = (label) =>
            b.evaluate(
                `(()=>{const e=[...document.querySelectorAll(${jsHook('outline.entry')})].find((x)=>x.textContent.includes(${JSON.stringify(label)}));if(!e)return null;e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2};})()`,
            );
        await openSourcePane(b);
        // Its rows are on the left panel's Outline tab.
        await click(hook('left.outline'));
        await b.wait(async () => !!(await entry('The weir')));
        await queriesQuiet(b);
        const weir = await entry('The weir');
        await b.click(weir.x, weir.y);
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${jsHook('structure.label-form')}).hidden&&document.querySelector(${jsHook('structure.label')}).value==='weir'`,
            ),
        );
        await rename('old-weir');
        const renamedChapter = chapter.replace('\\heading(weir)', '\\heading(old-weir)');
        await b.wait(async () => (await source()) === renamedChapter);
        await ready();
        const renamedBook = book.replaceAll('\\ref(weir', '\\ref(old-weir');
        assert.equal(await mainBytes(), renamedBook);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === chapter);
        await ready();
        assert.equal(await mainBytes(), book);
        await click(hook('edit.redo'));
        await b.wait(async () => (await source()) === renamedChapter);
        await ready();
        // Back to book carries both files as this session holds them; the chapter, opened within
        // the book again, renames it back the same way.
        await dependencies();
        await click(`${hook('dependencies.list')} [data-book] button`);
        await b.wait(async () => (await source()) === renamedBook);
        await ready();
        await dependencies();
        await click(`${hook('dependencies.list')} [data-included="chapters/one.litryn"] button`);
        await b.wait(async () => (await source()) === renamedChapter);
        await ready();
        await openSourcePane(b);
        // Its rows are on the left panel's Outline tab.
        await click(hook('left.outline'));
        await b.wait(async () => !!(await entry('The weir')));
        await queriesQuiet(b);
        const again = await entry('The weir');
        await b.click(again.x, again.y);
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${jsHook('structure.label-form')}).hidden&&document.querySelector(${jsHook('structure.label')}).value==='old-weir'`,
            ),
        );
        await rename('weir');
        await b.wait(async () => (await source()) === chapter);
        await ready();
        assert.equal(await mainBytes(), book);

        stage = "the chapter's own Source edits it";
        const heading = chapter.indexOf('The weir}') + 'The weir'.length;
        await typeAt(heading, ' again');
        const edited = chapter.slice(0, heading) + ' again' + chapter.slice(heading);
        await b.wait(async () => (await source()) === edited);
        await ready();

        stage = 'a reloaded chapter session keeps its book';
        // The tab forgets where it came from; the session names its book, so Back to book still
        // opens the book with this file's bytes. The edit is unsaved, so the page asks first.
        // The browser-owned route's session ends with its page: a local recovery copy of the
        // chapter, with its files and its book, is restored after the reload instead.
        let recordId = null;
        if (route === 'wasm') {
            await click(hook('recovery.item'));
            await click(hook('recovery.enabled'));
            await b.wait(
                () =>
                    b.evaluate(
                        `[...document.querySelectorAll('[data-recovery-id]')].some(e=>e.textContent.startsWith('one.litryn — checkpoint with files'))`,
                    ),
                1200,
            );
            recordId = await b.evaluate(
                `[...document.querySelectorAll('[data-recovery-id]')].find(e=>e.textContent.startsWith('one.litryn — checkpoint with files')).dataset.recoveryId`,
            );
            await click(hook('recovery.item'));
        }
        await b.navigate(route === 'wasm' ? await b.evaluate('location.href') : app.url, {
            acceptBeforeUnload: true,
        });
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
        if (recordId) {
            await ready();
            await click(hook('recovery.item'));
            await b.wait(() =>
                b.evaluate(`!!document.querySelector('[data-recovery-id="${recordId}"] button')`),
            );
            await click(`[data-recovery-id="${recordId}"] button`);
            await b.wait(async () => (await source()) === edited);
            await click(hook('recovery.item'));
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
        }
        await b.wait(async () => (await source()) === edited);
        await ready();
        assert.deepEqual((await state()).book, {
            main: 'book.litryn',
            path: 'chapters/one.litryn',
        });
        await b.wait(async () => (await pages()) === 5);

        stage = "a sibling opens from the chapter's session";
        // Chapter two, from chapter one's session: within the same book, chapter one's new bytes
        // carried as one of the book's files.
        await dependencies();
        await click(`${hook('dependencies.list')} [data-included="chapters/two.litryn"] button`);
        await b.wait(async () => (await source()) === second);
        await ready();
        assert.deepEqual((await state()).book, {
            main: 'book.litryn',
            path: 'chapters/two.litryn',
        });
        await b.wait(async () => (await pages()) === 5);
        await b.wait(async () => (await outline()).some((e) => e.includes('1 The weir again')));

        stage = 'back to the book, with the chapter as it now is';
        await dependencies();
        await click(`${hook('dependencies.list')} [data-book] button`);
        await b.wait(async () => (await source()) === book);
        await ready();
        await b.wait(async () => (await pages()) === 5);
        await b.wait(async () => (await outline()).some((e) => e.includes('1 The weir again')));
        assert((await outline()).some((e) => e.includes('3 The tide')));

        stage = "a chapter's Lua runs under the book's grant";
        // Chapter two, opened within its book: a \\lua helper and the Lua command using it are
        // written in its Source and called in its text (one paste). Evaluation waits for the
        // grant, which names this file; granted, the book composes. Undo restores the chapter.
        await dependencies();
        await click(`${hook('dependencies.list')} [data-included="chapters/two.litryn"] button`);
        await b.wait(async () => (await source()) === second);
        await ready();
        const said = 'Twice a day';
        const at3 = second.indexOf(said);
        assert(at3 > 0);
        await openSourcePane(b);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:[{from:${at3},to:${at3 + said.length},insert:${JSON.stringify('\\tides a day')}},{from:${second.length},insert:${JSON.stringify(lua)}}],userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()).endsWith(lua));
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('scripts.trust')}).hidden`),
        );
        assert.equal((await state()).trusted, false);
        await dependencies();
        // The prompt names the file holding Lua once the dialog has read the session's state.
        await b.wait(async () =>
            /^Lua in .*two\.litryn.* has not run: /.test(
                await b.evaluate(
                    `document.querySelector(${jsHook('dependencies.trust')}).textContent.trim()`,
                ),
            ),
        );
        await click(hook('dependencies.close'));
        await click(hook('scripts.trust'));
        await b.wait(async () => (await state()).trusted);
        await ready();
        now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);
        await b.wait(async () => (await pages()) === 5);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === second);
        await ready();
        await dependencies();
        await click(`${hook('dependencies.list')} [data-book] button`);
        await b.wait(async () => (await source()) === book);
        await ready();
        await b.wait(async () => (await pages()) === 5);

        stage = "the book's Source orders its files";
        // Both \\include lines replaced at once in Source, as a paste writes them: the tide first.
        const lines = '\\include("chapters/one.litryn")\n\\include("chapters/two.litryn")\n';
        const from = book.indexOf(lines);
        assert(from > 0);
        await openSourcePane(b);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${from},to:${from + lines.length},insert:${JSON.stringify(
                '\\include("chapters/two.litryn")\n\\include("chapters/one.litryn")\n',
            )}},userEvent:'input.paste'})})()`,
        );
        await b.wait(async () =>
            (await source()).includes('two.litryn")\n\\include("chapters/one'),
        );
        await ready();
        await b.wait(async () => (await outline()).some((e) => e.includes('1 The tide')));
        assert((await outline()).some((e) => e.includes('3 The weir again')));
        now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);

        stage = 'a chapter includes a file in turn';
        const swapped = await source();
        await dependencies();
        await click(`${hook('dependencies.list')} [data-included="chapters/one.litryn"] button`);
        await b.wait(async () => (await source()).startsWith(chapter.slice(0, 40)));
        await ready();
        const own = await source();
        await openSourcePane(b);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${own.length},insert:${JSON.stringify(
                '\\include("chapters/two.litryn")\n',
            )}},userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()).endsWith('two.litryn")\n'));
        // Twice in the book (the main file includes it too): refused, located.
        await b.wait(async () => (await state()).renderStatus !== 0);
        await dependencies();
        await click(`${hook('dependencies.list')} [data-book] button`);
        await b.wait(async () => (await source()) === swapped);
        const listed2 = '\\include("chapters/two.litryn")\n';
        const at2 = swapped.indexOf(listed2);
        assert(at2 > 0);
        await replace(at2, at2 + listed2.length, '', 'delete');
        await b.wait(async () => !(await source()).includes(listed2));
        await ready();
        now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);
        await b.wait(async () => (await outline()).some((e) => e.includes('3 The tide')));
        assert((await outline()).some((e) => e.includes('1 The weir again')));
        await b.wait(async () => (await pages()) === 5);

        stage = "a frame a chapter's story lists is deleted with that list's entry";
        // A story of chapter one running through a frame of the main file's page: written first
        // in the chapter's session within the book (refused there until the frame exists), then
        // the page in the main file. Delete in Layers removes the frame and the story's
        // `through:` entry in the chapter, one edit over both files; one Undo restores both
        // (LANGUAGE §7).
        const glossPage =
            '\\page(gloss-page, size: a6){\\frame(gloss, x: 12mm, y: 20mm, width: 60mm, height: 10mm)}\n';
        const glossStory = '\\story(glosses, through: [gloss]){A gloss.}\n';
        const before = await source();
        await dependencies();
        await click(`${hook('dependencies.list')} [data-included="chapters/one.litryn"] button`);
        await b.wait(async () => (await source()).startsWith(chapter.slice(0, 40)));
        await ready();
        const ownBefore = await source();
        await openSourcePane(b);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${ownBefore.length},insert:${JSON.stringify(glossStory)}},userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()) === ownBefore + glossStory);
        // No frame gloss in the book yet: a located problem, the story standing in.
        await b.wait(() =>
            b.evaluate(
                `/no frame has this id/i.test(document.querySelector(${jsHook('problems.list')})?.textContent??'')`,
            ),
        );
        await dependencies();
        await click(`${hook('dependencies.list')} [data-book] button`);
        await b.wait(async () => (await source()) === before);
        await replace(before.length, before.length, glossPage, 'input.paste');
        const withPage = before + glossPage;
        await b.wait(async () => (await source()) === withPage);
        await ready();
        now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);
        // Chapter one's bytes as the main file's session holds them (its Download).
        const chapterBytes = async () => {
            await dependencies();
            // The list may still show the chapter's own session for a moment after Back to book:
            // wait for the main file's row of chapter one and its Download.
            await b.wait(() =>
                b.evaluate(
                    `[...document.querySelectorAll(${jsHook('dependencies.list', ' [data-included="chapters/one.litryn"] button')})].some((e)=>e.textContent==='Download')`,
                ),
            );
            await b.evaluate(
                `(()=>{window.journeyBlob=null;const make=URL.createObjectURL,click=HTMLAnchorElement.prototype.click;URL.createObjectURL=(blob)=>{window.journeyBlob=blob;return '#'};HTMLAnchorElement.prototype.click=function(){URL.createObjectURL=make;HTMLAnchorElement.prototype.click=click}})()`,
            );
            await b.evaluate(
                `[...document.querySelectorAll(${jsHook('dependencies.list', ' [data-included="chapters/one.litryn"] button')})].find((e)=>e.textContent==='Download').click()`,
            );
            await b.wait(() => b.evaluate('!!window.journeyBlob'));
            const text = await b.evaluate('window.journeyBlob.text()');
            await click(hook('dependencies.close'));
            return text;
        };
        assert.equal(await chapterBytes(), ownBefore + glossStory);
        if (
            !(await b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('pages.panel')})).display!=='none'`,
            ))
        )
            await click(hook('pages.toggle'));
        await click(`${hook('pages.list')} li:last-child ${hook('pages.select')}`);
        // This page was loaded again since Layers last showed (a reloaded chapter session).
        await click(hook('left.layers'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('layers.list', ' li[data-layer=gloss]')})`,
            ),
        );
        await click(`${hook('layers.list')} li[data-layer=gloss] ${hook('layers.select')}`);
        await click(hook('object.delete'));
        await b.wait(async () => (await source()) === before + '\\page(gloss-page, size: a6){}\n');
        await ready();
        assert.equal(await chapterBytes(), ownBefore + glossStory.replace('[gloss]', '[]'));
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === withPage);
        await ready();
        assert.equal(await chapterBytes(), ownBefore + glossStory);
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS include: the book opens with its chapters, numbered across the files; the main ' +
                "file's settings are edited from the preview; a chapter opens within its book, " +
                'includes a file in turn; a chapter opens in its own session and the book ' +
                'opens again with its bytes',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
