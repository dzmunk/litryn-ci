// Books in the running editor (LANGUAGE_12 §7, Includes). The "A book in three files" example
// opens from the gallery with its two chapters: the preview shows every file's pages, numbered
// across the files; the main file's own settings are edited from the preview (Document
// identity writes its \document, one Undo step; Pages sets its paginate's numbering, and a
// chapter's refuses with the reason; Edit pages sets its paginate's margin and decorations, and
// a chapter's refuse; a figure pasted into it takes its Align from Structure; on a page of its
// own a frame is drawn and a rectangle moved; Pages adds a page to it; a font added from Dependencies is declared in it);
// File → Dependencies lists each included file, opens one within its book (its own source, the
// chapter's exact bytes, the whole book composed with its numbers; Rename id on its heading
// renames the main file's references with it, one Undo step), keeps its book after a reload (on the Wasm route through a local recovery
// Restore), opens a sibling within the book, and goes back to the book with both files'
// current bytes; a chapter includes a file in turn (twice in the book refuses; once, the book
// composes in reading order); a chapter's \lua helper and Lua command run once the book's
// one grant is given.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { clickExample, queriesQuiet, withEditorBrowser } from './editor_browser_driver.mjs';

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
                  path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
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
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector('#diagnostics').textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
                ),
            );
        // The preview's pages, and the outline of every heading the book composes.
        const pages = () =>
            b.evaluate(
                `document.querySelector('#native-frame').contentWindow.document.querySelectorAll('svg.page').length`,
            );
        const outline = () =>
            b.evaluate(
                `[...document.querySelectorAll('#outline-list button:not(.outline-ref)')].map((e)=>e.textContent.replace(/\\s+/g,' ').trim())`,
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
            await click('[data-mode=split]');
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
        const dependencies = async () => {
            await click('details.app-menu:first-of-type summary');
            await click('[data-command=dependencies]');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector('#dependencies-dialog').open&&!!document.querySelector('#dependency-list article')`,
                ),
            );
        };
        await b.viewport(1280, 800);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector('[data-command=new]')&&!!document.querySelector('#native-frame')?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await b.wait(() => b.evaluate(`!!document.querySelector('#diagnostics')?.textContent`));
        await ready();

        stage = 'the book opens with its chapters';
        await click('details.app-menu:first-of-type summary');
        await click('[data-command=examples]');
        await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
        await clickExample(b, 'A book in three files');
        await b.wait(async () => (await source()) === book);
        await ready();
        let now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);

        stage = "every file's pages, numbered across the files";
        await b.wait(async () => (await pages()) === 5);
        await b.wait(async () => (await outline()).some((e) => /4 The sea wall/.test(e)));
        const headings = await outline();
        for (const label of ['1 The weir', '2 The ford', '3 The tide', '4 The sea wall'])
            assert(
                headings.some((e) => e.includes(label)),
                label + ' in ' + JSON.stringify(headings),
            );

        stage = "the main file's own settings are edited from the book's preview";
        const revision = now.revision;
        await click('#export-open');
        await b.wait(() => b.evaluate(`document.querySelector('#export-dialog').open`));
        await b.evaluate(
            `(()=>{const e=document.querySelector('#document-author');e.value='Someone';e.dispatchEvent(new Event('input',{bubbles:true}))})()`,
        );
        await click('#document-identity-apply');
        await b.wait(async () => /author: ?"Someone"/.test(await source()));
        await ready();
        now = await state();
        assert(now.revision > revision);
        assert.equal(now.renderStatus, 0, now.diagnostic);
        await b.wait(async () => (await pages()) === 5);
        await click('#export-close');
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === book);
        await ready();

        stage = "the main file's page numbering from Pages; a chapter's refuses";
        // The main file's own records are edited from the preview as in one file; another
        // file's refuse with the reason and leave every file unchanged.
        if (
            !(await b.evaluate(
                `getComputedStyle(document.querySelector('#pages-panel')).display!=='none'`,
            ))
        )
            await click('#pages-toggle');
        const ownerOf = async (i) => {
            await click(`#page-list li:nth-child(${i}) button`);
            await b.wait(() =>
                b.evaluate(
                    "!document.querySelector('#page-numbering-controls').disabled&&document.querySelector('#page-numbering-owner').textContent.length>0",
                ),
            );
            return b.evaluate(`document.querySelector('#page-numbering-owner').textContent`);
        };
        const roman = async () => {
            await b.evaluate(
                '(()=>{const s=document.querySelector("#page-numbering-style");s.value="roman";s.dispatchEvent(new Event("change",{bubbles:true}))})()',
            );
            await click('#page-numbering-apply');
        };
        assert.match(await ownerOf(1), /opening/);
        await roman();
        await b.wait(async () => /numbering: ?roman/.test(await source()));
        await ready();
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === book);
        await ready();
        let river = 0;
        for (let i = 2; i <= 5 && !river; ++i) if (/river/.test(await ownerOf(i))) river = i;
        assert(river > 0, 'a page of chapter one');
        const kept = (await state()).revision;
        await roman();
        await b.wait(async () =>
            /In a book/.test(
                await b.evaluate(`document.querySelector('#page-numbering-error').textContent`),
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
        await click('[data-mode=split]');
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
            await click('[data-command=undo]');
            await b.wait(async () => (await source()) === pasted);
            await ready();
        };
        const refused = async () => {
            await b.wait(async () =>
                /In a book/.test(
                    await b.evaluate(
                        `document.querySelector('#publishing-action-error').textContent`,
                    ),
                ),
            );
            assert.equal(await source(), pasted);
        };
        const set = (selector, value, event) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.value=${JSON.stringify(value)};e.dispatchEvent(new Event(${JSON.stringify(event)},{bubbles:true}))})()`,
            );
        // Edit pages of a page's paginate: its left margin, then a decoration added to it.
        const flowAndDecoration = async (page, own) => {
            await click(`#page-list li:nth-child(${page}) .page-flow-edit`);
            await b.wait(() =>
                b.evaluate(`!document.querySelector('#publishing-flow-controls').disabled`),
            );
            assert.equal(
                await b.evaluate(`document.querySelector('#publishing-flow-choice').value`),
                own ? 'opening' : 'river',
            );
            await set('#publishing-flow-field', 'margin.left', 'change');
            await set('#publishing-flow-length', '0.5', 'input');
            const before = (await state()).revision;
            await click('#publishing-flow-apply');
            if (own) {
                await b.wait(async () => onOpening(await source()));
                assert.match(await source(), /\\paginate\(opening,[^{]*left: ?0\.5in/);
                await ready();
                await back();
            } else {
                await refused();
                assert.equal((await state()).revision, before);
            }
            await click(`#page-list li:nth-child(${page}) button`);
            await b.wait(async () =>
                [
                    ...(await b.evaluate(
                        `[...document.querySelector('#publishing-decorations-owner').selectedOptions].map(o=>o.value)`,
                    )),
                ].includes(own ? 'opening' : 'river'),
            );
            await set('#publishing-decorations-artwork', 'mark', 'change');
            await click('#publishing-decorations-add');
            if (own) {
                await b.wait(async () => onOpening(await source()));
                assert.match(
                    await source(),
                    /\\paginate\(opening,[^{]*decorations: ?\[[^\]]*mark\]/,
                );
                await ready();
                await back();
            } else {
                await refused();
                assert.equal((await state()).revision, before);
            }
        };
        await flowAndDecoration(1, true);
        await flowAndDecoration(river, false);
        // The pasted figure, clicked on the page: its Align applies to the main file's \\figure.
        // It is measured again for each try, since a click while the paint settles selects nothing.
        const figured = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),e=f.contentDocument.querySelector('[data-figure] path,[data-figure] rect');if(!e)return null;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
            );
        for (let attempt = 0; ; attempt++) {
            await b.wait(async () => !!(await figured()));
            const at = await figured();
            await b.click(at.x, at.y);
            try {
                await b.wait(
                    () => b.evaluate(`!document.querySelector('#semantic-figure-form').hidden`),
                    80,
                );
                break;
            } catch (error) {
                if (attempt === 3) throw error;
            }
        }
        await set('#figure-align', 'end', 'change');
        await click('#figure-apply');
        await b.wait(async () => /\\figure\(mark, ?align: ?end\)\{/.test(await source()));
        assert.equal(
            (await source()).replace(/\\figure\(mark, ?align: ?end\)/, '\\figure(mark)'),
            pasted,
        );
        await ready();
        await back();
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === book);
        await ready();
        await click('#pages-close');

        stage = "a frame drawn and a shape moved on the main file's own page";
        // A page of the main file's own, pasted before the opening (one Undo step): Draw text
        // frame writes a frame with a story of its own on it, and Select objects moves its
        // rectangle, each one Undo step of the main file. (A chapter's page refuses both; the
        // engine's books test shows it.)
        const plate =
            '\\page(plate, size: a6){\\rectangle(x: 0.5in, y: 0.5in, width: 1in, height: 0.5in, fill: black)}\n';
        const paged = book.slice(0, opening) + plate + book.slice(opening);
        await click('[data-mode=split]');
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${opening},insert:${JSON.stringify(plate)}},userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()) === paged);
        await ready();
        await b.wait(async () => (await pages()) === 6);
        const pagePoint = (page, x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),s=f.contentDocument.querySelectorAll('svg.page')[${page}],at=()=>{const p=s.createSVGPoint();p.x=${x};p.y=${y};return p.matrixTransform(s.getScreenCTM());};let q=at();const h=f.clientHeight,w=f.clientWidth;if(q.y<40||q.y>h-40||q.x<20||q.x>w-20){f.contentWindow.scrollBy(q.x<20||q.x>w-20?q.x-w/2:0,q.y-h/2);q=at();}const r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};})()`,
            );
        await click('#tool-frame');
        await b.wait(() =>
            b.evaluate(
                '!!document.querySelector("#native-frame").contentDocument.querySelector("[data-publishing-draw]")',
            ),
        );
        await queriesQuiet(b);
        await pagePoint(0, 2.25, 2.5);
        await b.drag(await pagePoint(0, 1.5, 2), await pagePoint(0, 3, 3));
        await b.wait(async () => /\\frame\(\s*frame1,/.test(await source()));
        await ready();
        const drawn = await source();
        assert.match(drawn, /\\page\(plate, size: a6\)\{[^]*\\frame\(\s*frame1,[^]*\}\n\\paginate/);
        assert.match(drawn, /\\story\(story1, through: \[frame1\]\)\{\}/);
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === paged);
        await ready();
        await click('#publishing-frame-tool');
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-object][aria-label^="rectangle"]')`,
            ),
        );
        await queriesQuiet(b);
        const gesture = await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame'),g=f.contentDocument.querySelector('[data-publishing-object][aria-label^="rectangle"]'),e=g.querySelector('rect'),svg=g.ownerSVGElement;e.scrollIntoView({block:'center'});const x=Number(e.getAttribute('x'))+.15,y=Number(e.getAttribute('y'))+.15,m=svg.getScreenCTM(),r=f.getBoundingClientRect(),point=(x,y)=>{const p=svg.createSVGPoint();p.x=x;p.y=y;const q=p.matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y};};return{start:point(x,y),end:point(x+.25,y+.25)};})()`,
        );
        await b.drag(gesture.start, gesture.end);
        const moved = /\\rectangle\(x: ?0\.75in, ?y: ?0\.75in/;
        await b.wait(async () => moved.test(await source()));
        assert.equal((await source()).replace(moved, '\\rectangle(x: 0.5in, y: 0.5in'), paged);
        await ready();
        await click('#publishing-frame-tool');
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === paged);
        await ready();
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === book);
        await ready();
        await b.wait(async () => (await pages()) === 5);

        stage = "a page added from Pages is the main file's";
        // On a chapter's paper, the new \page follows the main file's last declaration (its
        // last \include, so the book ends with it), one Undo step; the chapters are unchanged.
        if (
            !(await b.evaluate(
                `getComputedStyle(document.querySelector('#pages-panel')).display!=='none'`,
            ))
        )
            await click('#pages-toggle');
        await click(`#page-list li:nth-child(${river}) button`);
        await click('#pages-add');
        await b.wait(async () => (await source()) !== book);
        const added = await source();
        const page = /\n\\page\(width: [^\n]*\)/;
        assert.equal(added.replace(page, ''), book);
        assert(
            added.search(page) > book.lastIndexOf('\\include('),
            'after the last \\include: the book ends with it',
        );
        await ready();
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === book);
        await ready();

        stage = 'a font added from Dependencies is declared in the main file';
        // The file joins the project and one \\font follows the main file's last declaration,
        // one Undo step; the chapters are unchanged. (One face alone leaves the bold headings
        // without theirs, so the book refuses until Undo.)
        await dependencies();
        await set('#dependency-font-family', 'Tinos', 'input');
        await b.files('#dependency-font-file', [
            path.resolve('tests/fonts/tinos/Tinos-Regular.ttf'),
        ]);
        const declared = '\n\\font("Tinos", file: "fonts/Tinos-Regular.ttf")';
        await b.wait(async () => (await source()).includes(declared));
        assert.equal((await source()).replace(declared, ''), book);
        await click('#dependencies-close');
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === book);
        await ready();

        stage = 'Dependencies lists the included files';
        await dependencies();
        const listed = await b.evaluate(
            `[...document.querySelectorAll('#dependency-list [data-included]')].map(e=>[e.dataset.included,e.textContent])`,
        );
        assert.deepEqual(
            listed.map(([p]) => p),
            ['chapters/one.litryn', 'chapters/two.litryn'],
        );
        assert(listed.every(([, t]) => /edited in its own session/.test(t)));

        stage = 'an included file opens within its book';
        await click('#dependency-list [data-included="chapters/one.litryn"] button');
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
        // one transaction, one Undo step (LANGUAGE_12 §7). Dependencies downloads the main file's
        // bytes as this session now holds them, and Back to book carries them.
        const mainBytes = async () => {
            await dependencies();
            await b.evaluate(
                `(()=>{window.journeyBlob=null;const make=URL.createObjectURL,click=HTMLAnchorElement.prototype.click;URL.createObjectURL=(blob)=>{window.journeyBlob=blob;return '#'};HTMLAnchorElement.prototype.click=function(){URL.createObjectURL=make;HTMLAnchorElement.prototype.click=click}})()`,
            );
            await click('#dependency-list [data-included="book.litryn"] button');
            await b.wait(() => b.evaluate('!!window.journeyBlob'));
            const text = await b.evaluate('window.journeyBlob.text()');
            await click('#dependencies-close');
            return text;
        };
        const entry = (label) =>
            b.evaluate(
                `(()=>{const e=[...document.querySelectorAll('#outline-list button:not(.outline-ref)')].find((x)=>x.textContent.includes(${JSON.stringify(label)}));if(!e)return null;e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2};})()`,
            );
        await click('[data-mode=split]');
        await b.wait(async () => !!(await entry('The weir')));
        const weir = await entry('The weir');
        await b.click(weir.x, weir.y);
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector('#semantic-label-form').hidden&&document.querySelector('#semantic-label').value==='weir'`,
            ),
        );
        await set('#semantic-label', 'old-weir', 'input');
        await click('#semantic-label-rename');
        const renamedChapter = chapter.replace('\\heading(weir,', '\\heading(old-weir,');
        await b.wait(async () => (await source()) === renamedChapter);
        await ready();
        const renamedBook = book.replaceAll('\\ref(weir', '\\ref(old-weir');
        assert.equal(await mainBytes(), renamedBook);
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === chapter);
        await ready();
        assert.equal(await mainBytes(), book);
        await click('[data-command=redo]');
        await b.wait(async () => (await source()) === renamedChapter);
        await ready();
        // Back to book carries both files as this session holds them; the chapter, opened within
        // the book again, renames it back the same way.
        await dependencies();
        await click('#dependency-list [data-book] button');
        await b.wait(async () => (await source()) === renamedBook);
        await ready();
        await dependencies();
        await click('#dependency-list [data-included="chapters/one.litryn"] button');
        await b.wait(async () => (await source()) === renamedChapter);
        await ready();
        await click('[data-mode=split]');
        await b.wait(async () => !!(await entry('The weir')));
        const again = await entry('The weir');
        await b.click(again.x, again.y);
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector('#semantic-label-form').hidden&&document.querySelector('#semantic-label').value==='old-weir'`,
            ),
        );
        await set('#semantic-label', 'weir', 'input');
        await click('#semantic-label-rename');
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
            await click('#local-recovery summary');
            await click('#recovery-enabled');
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
            await click('#local-recovery summary');
        }
        await b.navigate(route === 'wasm' ? await b.evaluate('location.href') : app.url, {
            acceptBeforeUnload: true,
        });
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector('#native-frame')?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        if (recordId) {
            await ready();
            await click('#local-recovery summary');
            await b.wait(() =>
                b.evaluate(`!!document.querySelector('[data-recovery-id="${recordId}"] button')`),
            );
            await click(`[data-recovery-id="${recordId}"] button`);
            await b.wait(async () => (await source()) === edited);
            await click('#local-recovery summary');
            if (!(await state()).authorized) await click('[data-command=trust]');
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
        await click('#dependency-list [data-included="chapters/two.litryn"] button');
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
        await click('#dependency-list [data-book] button');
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
        await click('#dependency-list [data-included="chapters/two.litryn"] button');
        await b.wait(async () => (await source()) === second);
        await ready();
        const said = 'Twice a day';
        const at3 = second.indexOf(said);
        assert(at3 > 0);
        await click('[data-mode=split]');
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:[{from:${at3},to:${at3 + said.length},insert:${JSON.stringify('\\tides{} a day')}},{from:${second.length},insert:${JSON.stringify(lua)}}],userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()).endsWith(lua));
        await b.wait(() => b.evaluate(`!document.querySelector('[data-command=trust]').hidden`));
        assert.equal((await state()).trusted, false);
        await dependencies();
        // The prompt names the file holding Lua once the dialog has read the session's state.
        await b.wait(async () =>
            /^Lua in .*one grant covers it, every file of its book/.test(
                await b.evaluate(`document.querySelector('#dependencies-trust').textContent`),
            ),
        );
        await click('#dependencies-close');
        await click('[data-command=trust]');
        await b.wait(async () => (await state()).trusted);
        await ready();
        now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);
        await b.wait(async () => (await pages()) === 5);
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === second);
        await ready();
        await dependencies();
        await click('#dependency-list [data-book] button');
        await b.wait(async () => (await source()) === book);
        await ready();
        await b.wait(async () => (await pages()) === 5);

        stage = "the book's Source orders its files";
        // Both \\include lines replaced at once in Source, as a paste writes them: the tide first.
        const lines = '\\include("chapters/one.litryn")\n\\include("chapters/two.litryn")\n';
        const from = book.indexOf(lines);
        assert(from > 0);
        await click('[data-mode=split]');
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
        await click('#dependency-list [data-included="chapters/one.litryn"] button');
        await b.wait(async () => (await source()).startsWith(chapter.slice(0, 40)));
        await ready();
        const own = await source();
        await click('[data-mode=split]');
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${own.length},insert:${JSON.stringify(
                '\\include("chapters/two.litryn")\n',
            )}},userEvent:'input.paste'})})()`,
        );
        await b.wait(async () => (await source()).endsWith('two.litryn")\n'));
        // Twice in the book (the main file includes it too): refused, located.
        await b.wait(async () => (await state()).renderStatus !== 0);
        await dependencies();
        await click('#dependency-list [data-book] button');
        await b.wait(async () => (await source()) === swapped);
        const listed2 = '\\include("chapters/two.litryn")\n';
        const at2 = swapped.indexOf(listed2);
        assert(at2 > 0);
        await click('[data-mode=split]');
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${at2},to:${at2 + listed2.length},insert:''},userEvent:'delete'})})()`,
        );
        await b.wait(async () => !(await source()).includes(listed2));
        await ready();
        now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);
        await b.wait(async () => (await outline()).some((e) => e.includes('3 The tide')));
        assert((await outline()).some((e) => e.includes('1 The weir again')));
        await b.wait(async () => (await pages()) === 5);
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
