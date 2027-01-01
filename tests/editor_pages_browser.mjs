// Continuous pages through visible controls on either engine route: the bundled
// continuation example grows a generated page while typing, Undo restores the exact
// bytes and recomposition restores the page count, a flow edit applies to every
// generated page, and the selected frame offers the one Continuation control. Facing pages
// shows the blank page a side break inserts, and the chapter style's Break before removes it.
// Delete Page, from a page's context menu in Pages and from the Page menu, removes a designed page
// with its frames in one Undo step. A page's thumbnail shows its pictures.
import assert from 'node:assert/strict';
import os from 'node:os';
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    NEAR,
    chooseValue,
    chooseFromMenu,
    clearDownloads,
    clickExample,
    closeEditStyle,
    found,
    openEditStyle,
    queriesQuiet,
    setStyleField,
    styleField,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, hookKey, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
import { pdfText } from './pdf_streams.mjs';
const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const shots = process.env.LITRYN_AUTHORING_SCREENSHOTS || '';
const [width, height] = (process.env.LITRYN_AUTHORING_VIEWPORT || '1280x800')
    .split('x')
    .map(Number);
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
const example = await fs.readFile('examples/continuation.litryn', 'utf8');
const directory = temporaryDirectory('litryn-pages-');
const file = path.join(directory, 'Continuation.litryn');
await fs.writeFile(file, example);
const facing = await fs.readFile('examples/facing-pages.litryn', 'utf8');
const facingFile = path.join(directory, 'Facing pages.litryn');
const spreadExample = await fs.readFile('examples/spread.litryn', 'utf8');
const masterExample = await fs.readFile('examples/master-pages.litryn', 'utf8');
await fs.writeFile(facingFile, facing);
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const shot = async (name) => {
            if (shots)
                await b.screenshot(
                    path.join(
                        shots,
                        `${route}-${b.firefox ? 'firefox' : 'chrome'}-${width}x${height}-${name}.png`,
                    ),
                );
        };
        // Rendered pages and the Pages panel, both derived from the current publication.
        // The Pages panel reads the resolved graph of the current publication after it
        // is shown; wait until the panel lists exactly the rendered pages.
        const listing = () =>
            b.evaluate(
                `({rendered:document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page').length,listed:document.querySelectorAll(${jsHook('pages.list', ' li')}).length,generated:[...document.querySelectorAll(${jsHook('pages.list', ' button[data-generated=true]')})].map(e=>e.querySelector(${jsHook('pages.generated')}).textContent)})`,
            );
        const pages = async () => {
            await b.wait(async () => {
                const now = await listing();
                return now.rendered === now.listed;
            });
            return listing();
        };
        const pagePoint = async (page, x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[${page}];s.scrollIntoView({block:'start'});const p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};})()`,
            );
        const objectPoint = (id) =>
            found(b, () =>
                b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),g=f.contentDocument.querySelector('[data-publishing-object="${id}"] rect');if(!g)return null;g.scrollIntoView({block:'center'});const r=g.getBoundingClientRect(),fr=f.getBoundingClientRect();return{x:fr.x+r.x+r.width/2,y:fr.y+r.y+r.height/2};})()`,
                ),
            );
        // Narrow windows collapse Pages into an overlay opened from Window › Pages.
        const pagesShown = () =>
            b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('pages.panel')})).display!=='none'`,
            );
        const showPages = async () => {
            if (await pagesShown()) return false;
            await click(hook('pages.toggle'));
            await b.wait(pagesShown);
            return true;
        };
        const hidePages = async (opened) => {
            if (opened) await click(hook('pages.toggle'));
        };
        const choose = (selector, value) => chooseValue(b, selector, value);
        const openExample = async (name) => {
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, name);
        };
        // Each listed page's own button: its text and whether it is read-only.
        const pageButtons = () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('pages.list', ' li')})].map(li=>li.querySelector('button')).map(e=>({text:e.textContent,readOnly:e.dataset.generated==='true'}))`,
            );
        const undoTo = async (cursor) => {
            for (let now = (await state()).cursor; now > cursor; now--) {
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).cursor === now - 1);
                // Drain acknowledged history without waiting for every publication.
                // The final current publication must still agree with exact source.
            }
            await ready();
        };
        try {
            await b.viewport(width, height);
            await b.navigate(app.url);
            await b.wait(async () => {
                try {
                    return await b.evaluate(
                        `!!document.querySelector(".cm-content")&&!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview`,
                    );
                } catch {
                    return false;
                }
            });
            await ready();

            stage = 'open-example';
            const start = await state();
            await b.evaluate('window.confirm=()=>true');
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await state()).document !== start.document);
            assert.equal(await source(), example);
            assert(!(await state()).trusted, 'Open never grants evaluation trust');
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            const opened = await state();
            assert.equal(opened.steps, 0);
            const initial = await pages();
            // Cover, the generated body occurrences in order, then the back page.
            assert(initial.generated.length >= 2, JSON.stringify(initial));
            assert.equal(initial.rendered, initial.listed);
            assert.equal(initial.listed, initial.generated.length + 2);
            assert.deepEqual(
                initial.generated,
                initial.generated.map((_, i) => `guide · ${i + 1}`),
            );
            assert.equal(
                await b.evaluate(
                    `[...document.querySelectorAll(${jsHook('pages.list', ' li')})].map(e=>!!e.querySelector('button[data-generated=true]')).join()`,
                ),
                [false, ...initial.generated.map(() => true), false].join(),
            );
            console.log(JSON.stringify({ stage, pages: initial }));
            const overlay = await showPages();
            await shot('pages-generated');
            await hidePages(overlay);

            stage = 'page-arrows';
            // The status bar's arrows scroll the canvas to a page's top, clear of the ruler over the
            // view's, and edit nothing.
            const topAt = (page) =>
                b.evaluate(
                    `(()=>{const foot=document.querySelector(${jsHook('canvas.ruler-top')})?.getBoundingClientRect().bottom,f=document.querySelector(${jsHook('preview.frame')});return Math.abs(f.getBoundingClientRect().top+f.contentDocument.querySelectorAll('svg.page')[${page}].getBoundingClientRect().top-foot)<2})()`,
                );
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('canvas.ruler-top', ':not([hidden])')})`,
                ),
            );
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page').scrollIntoView({block:'start'})`,
            );
            await b.wait(() => topAt(0));
            await click(hook('status.next-page'));
            await b.wait(() => topAt(1));
            await click(hook('status.next-page'));
            await b.wait(() => topAt(2));
            await click(hook('status.previous-page'));
            await b.wait(() => topAt(1));
            assert.equal((await state()).revision, opened.revision, 'the arrows edit nothing');

            stage = 'type-across-page';
            // Type on the last existing generated page, then continue until a new
            // body occurrence is needed. This is real later-page input authority.
            {
                const laterPage = initial.generated.length;
                assert(laterPage > 1);
                const p = await pagePoint(laterPage, 2, 0.95);
                await b.click(p.x, p.y);
            }
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.selectionState().nativeSelection?.collapsed===true`,
                ),
            );
            let grown = initial;
            for (
                let batch = 0;
                batch < 60 && grown.generated.length === initial.generated.length;
                batch++
            ) {
                // A short paragraph per batch, the typed space ending it where it is written.
                await b.type('and one more quiet street to notice on the long way home ');
                await b.key('Enter');
                await b.type('Another walk ');
                // Publications finish between typed characters; wait for the last of them.
                await b.wait(
                    async () =>
                        (await source()).split('Another walk ').length ===
                        example.split('Another walk ').length + batch + 1,
                );
                await ready();
                grown = await pages();
            }
            assert.equal(grown.generated.length, initial.generated.length + 1);
            assert.equal(grown.rendered, grown.listed);
            const typed = await source();
            // The only source change is the typed run; generated pages are never written.
            let prefix = 0;
            while (typed[prefix] === example[prefix]) prefix++;
            let suffix = 0;
            while (
                suffix < example.length - prefix &&
                typed[typed.length - 1 - suffix] === example[example.length - 1 - suffix]
            )
                suffix++;
            assert.match(typed.slice(prefix, typed.length - suffix), /^[A-Za-z \n]+$/);
            assert.equal(example.slice(prefix, example.length - suffix), '');
            assert(!typed.includes('@guide'));
            console.log(
                JSON.stringify({ stage, pages: grown, typed: typed.length - example.length }),
            );
            await shot('pages-grown');

            stage = 'undo-typing';
            await undoTo(opened.cursor);
            assert.equal(await source(), example);
            assert.deepEqual(await pages(), initial);

            stage = 'edit-flow';
            // A generated page chosen in Pages: Properties shows its paginate's page box.
            const narrow = await showPages();
            await click(`${hook('pages.list')} button[data-generated=true]`);
            await hidePages(narrow);
            const paginateShown = () =>
                b.wait(() =>
                    b.evaluate(
                        `(()=>{const s=document.querySelector(${jsHook('properties.paginate')});return !s.hidden&&document.querySelector(${jsHook('properties.page')}).dataset.owner==='guide'})()`,
                    ),
                );
            await paginateShown();
            // A length typed with its unit commits on Enter, one Undo step.
            const length = async (field, value) => {
                await click(hookKey('paginate.length', field) + ' input');
                await b.key('a', ['Control']);
                await b.type(value);
                await b.key('Enter');
            };
            await length('margin.top', '4in');
            // An omitted default becomes one new field; every other byte stays.
            const edited = example.replace(
                '\\paginate(guide, width: 6in,',
                '\\paginate(guide, margin: (top: 4in), width: 6in,',
            );
            assert.notEqual(edited, example);
            await b.wait(async () => (await source()) === edited);
            await ready();
            const taller = await pages();
            assert(taller.generated.length > initial.generated.length, JSON.stringify(taller));
            assert.equal((await state()).cursor, opened.cursor + 1);
            console.log(JSON.stringify({ stage, pages: taller }));
            await shot('flow-edited');
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === example);
            await ready();
            assert.deepEqual(await pages(), initial);

            // The page box in Properties (LANGUAGE §5, §7): one bleed edge of the paginate, then
            // the document's paper colour, which the preview paints under every page; each one
            // Undo step.
            stage = 'page-box';
            await length('bleed.right', '0.125in');
            const bled = example.replace(
                '\\paginate(guide, width: 6in,',
                '\\paginate(guide, bleed: (right: 0.125in), width: 6in,',
            );
            await b.wait(async () => (await source()) === bled);
            await ready();
            await click(hook('identity.paper') + ' input');
            await b.key('a', ['Control']);
            await b.type('black');
            await b.key('Enter');
            const papered = bled.replace(
                '\\document(font-size: 11pt)',
                '\\document(paper-color: black, font-size: 11pt)',
            );
            await b.wait(async () => (await source()) === papered);
            await ready();
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument;const p=[...d.querySelectorAll('rect.paper')];return p.length>0&&p.every((r)=>r.getAttribute('fill')==='#000000');})()`,
                ),
            );
            await b.wait(
                async () =>
                    (await b.evaluate(
                        `document.querySelector(${jsHook('identity.paper', ' input')}).value`,
                    )) === 'black',
            );
            await shot('page-box');
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === bled);
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === example);
            await ready();
            assert.deepEqual(await pages(), initial);
            console.log(JSON.stringify({ stage }));

            // A named paper in Properties (LANGUAGE §7) replaces the `width:` and `height:` the
            // paginate writes with `size:`, in one edit and one Undo step; a width typed before it
            // is written in the unit typed.
            stage = 'named-paper';
            const paper = (value) =>
                b.evaluate(
                    `(()=>{const s=document.querySelector(${jsHook('paginate.size', ' .kit-dropdown__trigger')});s.value=${JSON.stringify(value)};s.dispatchEvent(new Event("change",{bubbles:true}))})()`,
                );
            const written = '\\paginate(guide, width: 6in, height: 9in, footer: {\\page-number})';
            await length('width', '6.5in');
            const wide = example.replace(
                written,
                '\\paginate(guide, width: 6.5in, height: 9in, footer: {\\page-number})',
            );
            await b.wait(async () => (await source()) === wide);
            await ready();
            await paper('3');
            await b.wait(
                async () =>
                    (await source()) ===
                    example.replace(
                        written,
                        '\\paginate(guide, size: a5, footer: {\\page-number})',
                    ),
            );
            await ready();
            assert.equal(
                await b.evaluate(`document.querySelector(${jsHook('paginate.error')}).textContent`),
                '',
            );
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === wide);
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === example);
            await ready();
            assert.deepEqual(await pages(), initial);
            console.log(JSON.stringify({ stage }));

            // A generated page holds only its paginate's text and decorations (LANGUAGE §4):
            // with more of them, a drawing tool offers designed pages and none of them.
            stage = 'generated-page-takes-no-drawing';
            const show = await showPages();
            await click(`${hook('pages.list')} button[data-generated=true]`);
            await hidePages(show);
            await paginateShown();
            await length('margin.top', '4in');
            await b.wait(async () => (await source()) === edited);
            await ready();
            const extended = await pages(),
                occurrence = extended.generated.length;
            assert(occurrence > initial.generated.length);
            await click(hook('tool.frame'));
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-draw="frame"]')`,
                ),
            );
            // The canvas draws over the pages near the view alone (EDITOR_APP "Handles drawn
            // again"): each page, brought into view, has a draw surface, refusing a frame where
            // the page is generated.
            const frameDocument = `document.querySelector(${jsHook('preview.frame')}).contentDocument`;
            const pageAt = (i) => `${frameDocument}.querySelectorAll('svg.page')[${i}]`;
            const count = await b.evaluate(`${frameDocument}.querySelectorAll('svg.page').length`);
            assert(count > 1);
            for (let i = 0; i < count; i++) {
                await b.evaluate(`${pageAt(i)}.scrollIntoView({block:'center'})`);
                await b.wait(() =>
                    b.evaluate(`!!${pageAt(i)}.querySelector('[data-publishing-draw]')`),
                );
                assert.equal(
                    await b.evaluate(
                        `!!${pageAt(i)}.querySelector('[data-publishing-draw-refused]')`,
                    ),
                    await b.evaluate(
                        `!!document.querySelectorAll(${jsHook('pages.list', ' li')})[${i}]?.querySelector('button[data-generated=true]')`,
                    ),
                    `page ${i + 1}: a draw surface, refusing a frame where the page is generated`,
                );
            }
            await b.evaluate(`${frameDocument}.defaultView.scrollTo(0, 0)`);
            await b.key('Escape');
            await click(hook('tool.select'));
            await ready();
            const retained = edited;
            assert.equal(await source(), retained, 'choosing a tool writes nothing');
            await shot('generated-pages-no-drawing');
            // Download/Open keeps the explicit object/flow source, never resolved pages.
            stage = 'retained-project';
            const beforeOpen = await state();
            await click(hook('file.save-project'));
            // Firefox replaces its placeholder with the finished file: the project is the one
            // the same listing shows complete, with no download still being written.
            let saved;
            await b.wait(async () => {
                const names = await fs.readdir(b.downloadDir);
                const name = names.find((n) => n.endsWith('.litryn-project'));
                if (!name || names.some((n) => /\.(part|crdownload)$/.test(n))) return false;
                const at = path.join(b.downloadDir, name);
                if (((await fs.stat(at).catch(() => null))?.size ?? 0) <= 1000) return false;
                saved = at;
                return true;
            });
            await b.evaluate('window.confirm=()=>true');
            await b.files(hook('file.open-input'), [saved]);
            await b.wait(async () => (await state()).document !== beforeOpen.document);
            assert.equal(await source(), retained);
            assert(!(await state()).trusted);
            assert.equal((await state()).steps, 0);
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            assert.equal((await pages()).generated.length, occurrence);
            if (route === 'wasm') {
                stage = 'retained-recovery';
                const beforeRestore = await state();
                await click(hook('recovery.item'));
                await click(hook('recovery.enabled'));
                const complete =
                    'Array.from(document.querySelectorAll("[data-recovery-id]")).find(e=>e.textContent.startsWith("Continuation.litryn")&&e.textContent.includes("checkpoint with files and matching profile"))?.dataset.recoveryId';
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('recovery.status')}).textContent.startsWith('Recovery checkpoint kept in this browser. ')&&!!${complete}`,
                    ),
                );
                const record = await b.evaluate(complete);
                await click(`[data-recovery-id="${record}"] button`);
                await b.wait(async () => (await state()).document !== beforeRestore.document);
                assert.equal(await source(), retained);
                assert(!(await state()).trusted);
                assert.equal((await state()).steps, 0);
                if (!(await state()).authorized) await click(hook('scripts.trust'));
                await b.wait(async () => (await state()).authorized);
                await ready();
                assert.equal((await pages()).generated.length, occurrence);
            }
            stage = 'retained-proof';
            await click(hook('export.open'));
            await click(hook('export.preflight'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.result')}).textContent.length>0`,
                ),
            );
            await click(hook('export.pdf-proof'));
            await b.wait(async () => {
                const names = await fs.readdir(b.downloadDir);
                const name = names.find((n) => n.endsWith('.pdf'));
                if (!name || names.some((n) => /\.(part|crdownload)$/.test(n))) return false;
                // Firefox may still rename the file it is writing: gone now means not yet.
                const bytes = await fs
                    .readFile(path.join(b.downloadDir, name))
                    .catch((error) => (error.code === 'ENOENT' ? null : Promise.reject(error)));
                return !!bytes && bytes.subarray(-32).toString().trimEnd().endsWith('%%EOF');
            });
            const pdf = path.join(
                b.downloadDir,
                (await fs.readdir(b.downloadDir)).find((n) => n.endsWith('.pdf')),
            );
            assert.equal((await fs.readFile(pdf)).subarray(0, 8).toString(), '%PDF-1.7');
            assert.equal(await source(), retained);
            await shot('retained-proof');

            // The document's identity (LANGUAGE §7): File → Document Settings shows it in
            // Properties; each field committed with Enter is written into \document, one Undo
            // step each, and carried into the PDF's Info.
            stage = 'document-identity';
            await click(hook('export.close'));
            await click(hook('file.document-settings'));
            for (const [field, value, written] of [
                [hook('identity.title'), 'Lower Reach', /title: ?"Lower Reach"/],
                [hook('identity.keywords'), 'river, survey', /\["river", "survey"\]/],
            ]) {
                // Document Settings shows the page scope's sections: each field is revealed once shown.
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${JSON.stringify(field + ' input')}).getBoundingClientRect().width>0`,
                    ),
                );
                await click(field + ' input');
                await b.key('a', ['Control']);
                await b.type(value);
                await b.key('Enter');
                await b.wait(async () => written.test(await source()));
            }
            await ready();
            await click(hook('export.open'));
            await clearDownloads(b.downloadDir);
            await click(hook('export.pdf-proof'));
            await b.wait(async () => {
                const names = await fs.readdir(b.downloadDir);
                const name = names.find((n) => n.endsWith('.pdf'));
                if (!name || names.some((n) => /\.(part|crdownload)$/.test(n))) return false;
                // Firefox may still rename the file it is writing: gone now means not yet.
                const bytes = await fs
                    .readFile(path.join(b.downloadDir, name))
                    .catch((error) => (error.code === 'ENOENT' ? null : Promise.reject(error)));
                return !!bytes && bytes.subarray(-32).toString().trimEnd().endsWith('%%EOF');
            });
            const titled = pdfText(
                await fs.readFile(
                    path.join(
                        b.downloadDir,
                        (await fs.readdir(b.downloadDir)).find((n) => n.endsWith('.pdf')),
                    ),
                ),
            );
            const hex = [...'Lower Reach']
                .map((c) => c.charCodeAt(0).toString(16).toUpperCase().padStart(4, '0'))
                .join('');
            assert(titled.includes(`/Title <FEFF${hex}>`), 'the PDF carries the title');
            assert(titled.includes('/DisplayDocTitle true'));
            await shot('document-identity');
            await click(hook('export.close'));
            await click(hook('edit.undo'));
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === retained);
            await ready();

            // Page numbering (LANGUAGE §7) from Pages: a generated page's numbering is its
            // paginate's; the list shows each label that is not the page's place.
            stage = 'page-numbering';
            {
                const opened = await showPages();
                await click(`${hook('pages.list')} button[data-generated=true]`);
                await b.wait(() =>
                    b.evaluate(
                        `!document.querySelector(${jsHook('page-numbering.style', ' .kit-dropdown__trigger')}).disabled&&document.querySelector(${jsHook('properties.page')}).dataset.owner.length>0`,
                    ),
                );
                // Choosing a style commits it.
                await b.evaluate(
                    `(()=>{const s=document.querySelector(${jsHook('page-numbering.style', ' .kit-dropdown__trigger')});s.value="roman";s.dispatchEvent(new Event("change",{bubbles:true}))})()`,
                );
                await b.wait(async () => /numbering: ?roman/.test(await source()));
                await ready();
                await b.wait(() =>
                    b.evaluate(
                        `[...document.querySelectorAll(${jsHook('pages.list', ' button[data-generated=true]')})].every(b=>/ · [ivxl]+/.test(b.textContent))`,
                    ),
                );
                await shot('page-numbering');
                await click(hook('edit.undo'));
                await b.wait(async () => (await source()) === retained);
                await ready();
                await hidePages(opened);
            }
            // Headers and footers (LANGUAGE "Headers and footers"): Insert › Page Number writes on
            // the footer the current page shows. On a page of the guide that is its paginate's,
            // which already holds the number: the command says so and writes nothing. On the cover
            // it is the document's, unwritten: written, it shows on the cover and the back page,
            // and the guide's pages keep their paginate's. Insert › Header, written nowhere, holds
            // the caret on the page and the first letter typed writes the document's header, the
            // header on every page; a double click on a page's header types in it.
            stage = 'header-footer';
            {
                // The glyphs with ink on each page: a header or footer adds its own to every page.
                // Pages out of view stay pending, shown as they stood, until the session is quiet.
                const inked = async () => {
                    await b.wait(() =>
                        b.evaluate(
                            `!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.pendingNear(${NEAR})`,
                        ),
                    );
                    await ready();
                    return b.evaluate(
                        `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication),n=[];for(const x of g??[])if(x.ink)n[x.page]=(n[x.page]??0)+1;return g?n:null})()`,
                    );
                };
                const added = (before, after, least) =>
                    before?.length > 0 &&
                    after?.length === before.length &&
                    after.every((n, i) => (n ?? 0) - (before[i] ?? 0) >= least);
                const plain = await inked();
                // A page of the guide, then the cover.
                const current = async (selector, owner) => {
                    const opened = await showPages();
                    await click(`${hook('pages.list')} ${selector}`);
                    await b.wait(() =>
                        b.evaluate(
                            `document.querySelector(${jsHook('properties.page')}).dataset.owner===${JSON.stringify(owner)}`,
                        ),
                    );
                    await hidePages(opened);
                };
                await current('button[data-generated=true]', 'guide');
                await click(hook('menu.insert'));
                await click(hook('menu.page-number'));
                await b.wait(() =>
                    b.evaluate(
                        `/already has a page number\\. It's written in the text flow guide/.test(document.querySelector(${jsHook('status.notice')}).textContent)`,
                    ),
                );
                assert.equal(await source(), retained);
                await current('li:first-child button', 'cover');
                await click(hook('menu.insert'));
                await click(hook('menu.page-number'));
                await b.wait(async () =>
                    /\\document\([^)]*footer: ?\{\\page-number\}/.test(await source()),
                );
                await ready();
                const numbered = await inked();
                const last = plain.length - 1;
                assert(
                    added([plain[0], plain[last]], [numbered[0], numbered[last]], 1) &&
                        numbered.length === plain.length &&
                        numbered.slice(1, last).every((n, i) => n === plain[i + 1]),
                    JSON.stringify({ plain, numbered }),
                );
                // Insert › Header on the cover, which shows none: the caret waits at the top of the
                // page, which dims, and writes nothing until the first letter, which writes the
                // document's header; the rest follow in the cover's copy (EDITING "Headers and
                // footers on the page").
                const shade = `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-margin-shade]')?.getAttribute('data-margin-shade')??''`;
                assert.equal(await b.evaluate('document.hasFocus()'), true);
                const unheaded = await source();
                await click(hook('menu.insert'));
                await click(hook('menu.header'));
                await b.wait(async () => (await b.evaluate(shade)) === 'header');
                assert.equal(await source(), unheaded);
                assert.equal(
                    await b.evaluate(
                        `document.querySelector(${jsHook('preview.frame')}).contentDocument.hasFocus()`,
                    ),
                    true,
                );
                await b.type('The Lower Reach');
                await b.wait(async () =>
                    /\\document\([^)]*header: ?\{The Lower Reach\}/.test(await source()),
                );
                await ready();
                // "The Lower Reach": thirteen inked glyphs on every page.
                const headed = await inked();
                assert(added(numbered, headed, 13), JSON.stringify({ numbered, headed }));
                await shot('header-footer');
                // Escape gives the page back.
                await b.key('Escape');
                await b.wait(async () => (await b.evaluate(shade)) === '');
                // A double click on a guide page's header puts the caret in that page's copy, the
                // page dimmed; End and a letter change the one value every page shows.
                const top = await b.evaluate(
                    `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter((x)=>x.page===1&&x.ink).sort((a,b)=>a.ink[1]-b.ink[1])[0];return{x:(g.ink[0]+g.ink[2])/2,y:(g.ink[1]+g.ink[3])/2}})()`,
                );
                const at = await pagePoint(1, top.x, top.y);
                await b.clicks(at.x, at.y, { count: 2 });
                await b.wait(async () => (await b.evaluate(shade)) === 'header');
                await b.key('End');
                await b.type('!');
                await b.wait(async () => /header: ?\{The Lower Reach!\}/.test(await source()));
                await ready();
                // Properties reads the selected copy. One alignment change edits the single
                // written header and one Undo restores it, with the typed punctuation intact.
                const punctuated = await source();
                const align = (value) => `${hook('paragraph.alignment')} [data-value="${value}"]`;
                const chosen = (value) =>
                    b.evaluate(
                        `document.querySelector(${JSON.stringify(align(value))})?.getAttribute('aria-checked') === 'true'`,
                    );
                await b.wait(() => chosen(2)); // Centre
                const beforeAlign = (await state()).revision;
                await click(align(0)); // Start
                const aligned = punctuated.replace(
                    '{The Lower Reach!}',
                    '{\\align(start){The Lower Reach!}}',
                );
                await b.wait(async () => (await state()).revision !== beforeAlign);
                assert.equal(await source(), aligned);
                await ready();
                await b.wait(() => chosen(0));
                await click(hook('edit.undo'));
                await b.wait(async () => (await source()) === punctuated);
                await ready();
                await b.key('Escape');
                for (let i = 0; i < 8 && (await source()) !== retained; ++i) {
                    const before = (await state()).revision;
                    await click(hook('edit.undo'));
                    await b.wait(async () => (await state()).revision !== before);
                }
                assert.equal(await source(), retained);
                await ready();
                console.log(JSON.stringify({ stage }));
            }
            // Sides (LANGUAGE §7): Facing pages starts each chapter on a right page, so page 2
            // is a blank page and page 3 is opened by the break. The chapter style's Break before
            // offers Left page and Right page under a binding; Next page removes the blank page.
            stage = 'side-break';
            {
                await b.files(hook('file.open-input'), [facingFile]);
                await b.wait(async () => (await source()) === facing);
                if (!(await state()).authorized) await click(hook('scripts.trust'));
                await b.wait(async () => (await state()).authorized);
                await ready();
                const opened = await showPages();
                await b.wait(async () => (await pages()).listed === 5);
                const sided = await pageButtons();
                assert(/blank/.test(sided[1].text) && sided[1].readOnly, JSON.stringify(sided));
                assert(
                    /opens/.test(sided[2].text) && /right/.test(sided[2].text),
                    JSON.stringify(sided),
                );
                assert(
                    !sided.some((p, i) => i !== 1 && /blank/.test(p.text)),
                    JSON.stringify(sided),
                );
                await shot('side-break');
                const before = (await state()).cursor;
                await openEditStyle(b, 'chapter');
                assert.equal(
                    await b.evaluate(
                        `document.querySelector(${JSON.stringify(styleField('break-before'))}).choices.filter(o=>!o.disabled).map(o=>o.value).join()`,
                    ),
                    'none,column,frame,page,left,right',
                );
                await setStyleField(b, 'break-before', 'page');
                await b.wait(async () => /break-before: ?page,/.test(await source()));
                await ready();
                await b.wait(async () => (await pages()).listed === 4);
                assert(!(await pageButtons()).some((p) => /blank/.test(p.text)));
                await closeEditStyle(b);
                await undoTo(before);
                await b.wait(async () => (await source()) === facing);
                await b.wait(async () => (await pages()).listed === 5);
                await hidePages(opened);
                console.log(JSON.stringify({ stage, pages: sided.length }));
            }
            // Spreads (LANGUAGE §7): the canvas shows a spread's pages side by side, the root
            // spread and the one written in the notes' text alike; Pages marks them; a document
            // layer hides on every page, in this workspace only.
            stage = 'spread';
            {
                await openExample('Spread');
                await b.wait(async () => (await source()) === spreadExample);
                if (!(await state()).authorized) await click(hook('scripts.trust'));
                await b.wait(async () => (await state()).authorized);
                await ready();
                const geometry = () =>
                    b.evaluate(
                        `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')].map(s=>{const r=s.getBoundingClientRect(),v=s.ownerDocument.defaultView;return{x:Math.round(r.x+v.scrollX),y:Math.round(r.y+v.scrollY),w:Math.round(r.width),h:Math.round(r.height),spread:s.parentElement.dataset.spread??null}})`,
                    );
                // Typing on the notes page (Pages closed, so nothing covers the canvas) repaints
                // it; the spread pages kept keep their places.
                {
                    const shown = await geometry();
                    await queriesQuiet(b);
                    const p = await pagePoint(2, 2, 0.85);
                    await b.click(p.x, p.y);
                    await b.wait(() =>
                        b.evaluate(
                            `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.selectionState().nativeSelection?.collapsed===true`,
                        ),
                    );
                    await queriesQuiet(b);
                    await b.type('x');
                    await b.wait(async () => (await source()).length === spreadExample.length + 1);
                    await ready();
                    assert.deepEqual(await geometry(), shown);
                    await click(hook('edit.undo'));
                    await b.wait(async () => (await source()) === spreadExample);
                    await ready();
                    assert.deepEqual(await geometry(), shown);
                }
                const opened = await showPages();
                await b.wait(async () => (await pages()).listed === 5);
                const boxes = await geometry();
                assert.deepEqual(
                    boxes.map((box) => box.spread),
                    ['first', 'last', null, 'first', 'last'],
                    JSON.stringify(boxes),
                );
                for (const [left, right] of [
                    [0, 1],
                    [3, 4],
                ]) {
                    // Side by side at the spine, tops level.
                    assert(
                        Math.abs(boxes[left].x + boxes[left].w - boxes[right].x) <= 1 &&
                            Math.abs(boxes[left].y - boxes[right].y) <= 1,
                        JSON.stringify(boxes),
                    );
                }
                // The page alone stands below the first spread, the second spread below it.
                assert(
                    boxes[2].y >= boxes[0].y + boxes[0].h && boxes[3].y >= boxes[2].y + boxes[2].h,
                );
                // Every page can be scrolled to: none starts left of the document.
                assert(
                    boxes.every((box) => box.x >= 0),
                    JSON.stringify(boxes),
                );
                const marked = await pageButtons();
                assert(/spread/.test(marked[0].text) && /beside/.test(marked[1].text));
                assert(/spread/.test(marked[3].text) && /beside/.test(marked[4].text));
                await shot('spread');
                // Hide the art layer: each spread page's tint goes, on every page; the source
                // stays.
                const tints = () =>
                    b.evaluate(
                        `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('path[data-graphic]')].filter(e=>['#eee8dc','#dee8f0'].includes(e.getAttribute('fill'))).map(e=>e.style.visibility)`,
                    );
                await b.wait(async () => (await tints()).length === 4);
                assert((await tints()).every((v) => v === ''));
                // Layers loads when its tab first shows.
                await click(hook('left.layers'));
                await click(
                    `${hook('document-layers.list')} li[data-document-layer=art] ${hook('layers.visibility')}`,
                );
                await b.wait(async () => (await tints()).every((v) => v === 'hidden'));
                assert.equal(await source(), spreadExample);
                await click(
                    `${hook('document-layers.list')} li[data-document-layer=art] ${hook('layers.visibility')}`,
                );
                await b.wait(async () => (await tints()).every((v) => v === ''));
                // Lock it: the art rows of the page shown are locked, and only those.
                const lockedRows = () =>
                    b.evaluate(
                        `document.querySelectorAll(${jsHook('layers.list', ' li[data-locked]')}).length`,
                    );
                await click(`${hook('pages.list')} li:first-child ${hook('pages.select')}`);
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('layers.page')}).textContent==='page 1'`,
                    ),
                );
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelectorAll(${jsHook('layers.list', ' li')}).length>0`,
                    ),
                );
                assert.equal(await lockedRows(), 0);
                await click(
                    `${hook('document-layers.list')} li[data-document-layer=art] ${hook('layers.lock')}`,
                );
                await b.wait(async () => (await lockedRows()) > 0);
                await click(
                    `${hook('document-layers.list')} li[data-document-layer=art] ${hook('layers.lock')}`,
                );
                await b.wait(async () => (await lockedRows()) === 0);
                assert.equal(await source(), spreadExample);
                await hidePages(opened);
                console.log(JSON.stringify({ stage, pages: boxes.length }));
            }
            // Copies written once (LANGUAGE §7, §10): page 1's decoration detached there, and
            // the mask tool on its picture; each one Undo step, undone back to the example's exact
            // bytes.
            stage = 'copies';
            {
                await openExample('Master pages');
                await b.wait(async () => (await source()) === masterExample);
                if (!(await state()).authorized) await click(hook('scripts.trust'));
                await b.wait(async () => (await state()).authorized);
                await ready();
                const cursor = (await state()).cursor;
                const opened = await showPages();
                await b.wait(async () => (await pages()).listed === 2);
                await click(`${hook('pages.list')} li:nth-child(1) ${hook('pages.select')}`);
                // Page 1 is layout: Decorations shows its own list.
                await click(hook('decoration.open'));
                await chooseFromMenu(b, fieldControl('decoration.artwork'), 'furniture');
                await click(hook('decoration.detach'));
                await b.wait(async () =>
                    (await source()).includes(
                        '\\page(layout, width: 6in, height: 8.5in, decorations: none){\n  \\rectangle(',
                    ),
                );
                await ready();
                assert.match(await source(), /\\frame\(folio-\d+,/);
                await shot('copies');
                await undoTo(cursor);
                await b.wait(async () => (await source()) === masterExample);
                await hidePages(opened);
                // The picture is node 4: furniture's two, fade's one, then layout's decoration.
                await click(hook('tool.select'));
                await queriesQuiet(b);
                const picture = await objectPoint('#4');
                await b.click(picture.x, picture.y);
                await b.wait(() =>
                    b.evaluate(`!!document.querySelector(${jsHook('object.mask')})`),
                );
                await choose(fieldControl('object.mask'), 'fade');
                await b.wait(async () => (await source()).includes('\\group(mask: fade){'));
                await ready();
                // The picture stays chosen in the group that masks it.
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${JSON.stringify(fieldControl('object.mask'))})?.value==='fade'`,
                    ),
                );
                await undoTo(cursor);
                await b.wait(async () => (await source()) === masterExample);
                console.log(JSON.stringify({ stage, copies: 2 }));
            }
            // Delete Page: the first page from its context menu in Pages (Shift+F10 on its row),
            // its frames leaving the story's route and the story keeping its text, then the second
            // from Page › Delete Page; each one Undo step back to the example's exact bytes.
            stage = 'delete-page';
            {
                const cursor = (await state()).cursor;
                const opened = await showPages();
                await b.wait(async () => (await pages()).listed === 2);
                await click(`${hook('pages.list')} li:nth-child(1) ${hook('pages.select')}`);
                await b.evaluate(
                    `document.querySelector(${jsHook('pages.list', ' li:nth-child(1) button')}).focus()`,
                );
                await b.key('F10', ['Shift']);
                await click(hook('pages.menu-delete'));
                await b.wait(async () => !(await source()).includes('\\page(layout'));
                await ready();
                await b.wait(async () => (await pages()).listed === 1);
                const kept = await source();
                assert(kept.includes('\\story(guide, through: []){The harbour'), kept);
                assert(kept.includes('\\page(next, width: 6in, height: 8.5in)'), kept);
                assert.equal((await state()).cursor, cursor + 1, 'one Undo step');
                await click(hook('edit.undo'));
                await b.wait(async () => (await source()) === masterExample);
                await ready();
                await b.wait(async () => (await pages()).listed === 2);
                await click(`${hook('pages.list')} li:nth-child(2) ${hook('pages.select')}`);
                await click(hook('menu.page'));
                await click(hook('page-menu.delete'));
                await b.wait(
                    async () =>
                        (await source()) ===
                        masterExample.replace('\n\\page(next, width: 6in, height: 8.5in)\n', ''),
                );
                await ready();
                await b.wait(async () => (await pages()).listed === 1);
                await undoTo(cursor);
                await b.wait(async () => (await source()) === masterExample);
                await hidePages(opened);
                console.log(JSON.stringify({ stage, deleted: 2 }));
            }
            stage = 'thumbnail-picture';
            // Field Notes' cover is known by its river: its thumbnail shows it, in its own place on
            // the page, between banks of its own colour.
            {
                await openExample('Field Notes — four pages');
                await b.wait(async () => (await state()).name === 'Field Notes.litryn');
                await ready();
                const opened = await showPages();
                const colours = () =>
                    b.evaluate(
                        `(()=>{const c=document.querySelector(${jsHook('pages.list', ' li canvas')});if(!c?.width)return null;const at=(x,y)=>[...c.getContext('2d').getImageData(Math.floor(x/8*c.width),Math.floor(y/10*c.height),1,1).data];return {river:at(4.2,5.1),bank:at(1.2,7)}})()`,
                    );
                await b
                    .wait(async () => {
                        const c = await colours();
                        return c && c.river[2] > c.river[0] + 40 && c.bank[0] > c.bank[2];
                    })
                    .catch(async () => {
                        throw Error(`The cover shows ${JSON.stringify(await colours())}`);
                    });
                await shot('field-notes-pages');
                await hidePages(opened);
            }
            console.log(
                JSON.stringify({
                    stage,
                    occurrence,
                    savedProject: true,
                    recovery: route === 'wasm',
                    proof: true,
                    source: retained,
                }),
            );
            assert.deepEqual(b.errors, []);
            console.log(
                JSON.stringify({
                    browser: b.version,
                    route,
                    journey:
                        'open-trust-generated-pages-type-undo-flow-continuation-no-drawing-project-proof-identity-numbering-side-break-spread-master-pages-delete-page',
                    passed: true,
                }),
            );
        } catch (error) {
            console.error(
                JSON.stringify({
                    stage,
                    feedback: await b
                        .evaluate(
                            `({action:document.querySelector(${jsHook('properties.action-error')}).textContent,notice:document.querySelector(${jsHook('status.notice')}).textContent,title:document.querySelector(${jsHook('properties.title')}).textContent})`,
                        )
                        .catch(() => null),
                }),
            );
            await shot('failure-' + stage).catch(() => {});
            throw error;
        }
    });
} catch (error) {
    console.error(JSON.stringify({ stage, route }));
    throw error;
} finally {
    await app.close();
}
