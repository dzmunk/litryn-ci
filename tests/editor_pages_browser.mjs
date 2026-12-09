// Continuous pages through visible controls on either engine route: the bundled
// continuation example grows a generated page while typing, Undo restores the exact
// bytes and recomposition restores the page count, a flow edit applies to every
// generated page, and the selected frame offers the one Continuation control. Facing pages
// shows the blank page a side break inserts, and the chapter style's Break before removes it.
import assert from 'node:assert/strict';
import os from 'node:os';
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { clickExample, queriesQuiet, withEditorBrowser } from './editor_browser_driver.mjs';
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
                  path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
const example = await fs.readFile('examples/continuation.litryn', 'utf8');
const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-pages-'));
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
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false';})()`,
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
                `({rendered:document.querySelector('#native-frame').contentDocument.querySelectorAll('svg.page').length,listed:document.querySelectorAll('#page-list li').length,generated:[...document.querySelectorAll('#page-list button[data-generated=true]')].map(e=>e.querySelector('.page-generated').textContent)})`,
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
                `(()=>{const f=document.querySelector('#native-frame'),s=f.contentDocument.querySelectorAll('svg.page')[${page}];s.scrollIntoView({block:'start'});const p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};})()`,
            );
        const objectPoint = async (id) => {
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-object="${id}"] rect')`,
                ),
            );
            return b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),g=f.contentDocument.querySelector('[data-publishing-object="${id}"] rect');g.scrollIntoView({block:'center'});const r=g.getBoundingClientRect(),fr=f.getBoundingClientRect();return{x:fr.x+r.x+r.width/2,y:fr.y+r.y+r.height/2};})()`,
            );
        };
        // Narrow windows collapse Pages into an overlay opened from View → Pages.
        const pagesShown = () =>
            b.evaluate(`getComputedStyle(document.querySelector('#pages-panel')).display!=='none'`);
        const showPages = async () => {
            if (await pagesShown()) return false;
            await click('.app-menu:nth-of-type(3) summary');
            await click('#pages-toggle');
            await b.wait(pagesShown);
            if (await b.evaluate(`document.querySelector('.app-menu:nth-of-type(3)').open`))
                await click('.app-menu:nth-of-type(3) summary');
            return true;
        };
        const hidePages = async (opened) => {
            if (opened) await click('#pages-close');
        };
        const choose = async (selector, value) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&[...e.options].some(o=>o.value===${JSON.stringify(value)}&&!o.disabled)})()`,
                ),
            );
            const index = await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.focus();return [...e.options].findIndex(o=>o.value===${JSON.stringify(value)})})()`,
            );
            await b.key('Home');
            for (let i = 0; i < index; i++) await b.key('ArrowDown');
            await b.key('Tab');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
                ),
            );
        };
        // Each listed page's own button: its text and whether it is read-only.
        const pageButtons = () =>
            b.evaluate(
                `[...document.querySelectorAll('#page-list li')].map(li=>li.querySelector('button')).map(e=>({text:e.textContent,readOnly:e.dataset.generated==='true'}))`,
            );
        const undoTo = async (cursor) => {
            for (let now = (await state()).cursor; now > cursor; now--) {
                await click('[data-command=undo]');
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
                        '!!document.querySelector(".cm-content")&&!!document.querySelector("#native-frame").contentWindow.litrynPreview',
                    );
                } catch {
                    return false;
                }
            });
            await ready();

            stage = 'open-example';
            const start = await state();
            await b.evaluate('window.confirm=()=>true');
            await b.files('#open-file', [file]);
            await b.wait(async () => (await state()).document !== start.document);
            assert.equal(await source(), example);
            assert(!(await state()).trusted, 'Open never grants evaluation trust');
            if (!(await state()).authorized) await click('[data-command=trust]');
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
                    `[...document.querySelectorAll('#page-list li')].map(e=>!!e.querySelector('button[data-generated=true]')).join()`,
                ),
                [false, ...initial.generated.map(() => true), false].join(),
            );
            console.log(JSON.stringify({ stage, pages: initial }));
            const overlay = await showPages();
            await shot('pages-generated');
            await hidePages(overlay);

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
                    `document.querySelector('#native-frame').contentWindow.litrynPreview?.selectionState().nativeSelection?.collapsed===true`,
                ),
            );
            let grown = initial;
            for (
                let batch = 0;
                batch < 60 && grown.generated.length === initial.generated.length;
                batch++
            ) {
                // A short paragraph per batch: Enter beside the typed space absorbs it.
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
            const narrow = await showPages();
            await click('#page-list button[data-generated=true]');
            await hidePages(narrow);
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-flow-controls").disabled'),
            );
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-flow-choice").value'),
                'guide',
            );
            await b.evaluate('document.querySelector("#publishing-flow-field").focus()');
            // Width, height, then the top margin: keyboard selection of the property.
            await b.key('ArrowDown');
            await b.key('ArrowDown');
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-flow-field").value'),
                'margin.top',
            );
            await click('#publishing-flow-length');
            await b.key('a', ['Control']);
            await b.type('4');
            await click('#publishing-flow-apply');
            // An omitted default becomes one new field; every other byte stays.
            const edited = example.replace(
                '\\paginate(guide,decorations:[folios])',
                '\\paginate(guide,margin:(top:4in),decorations:[folios])',
            );
            await b.wait(async () => (await source()) === edited);
            await ready();
            const taller = await pages();
            assert(taller.generated.length > initial.generated.length, JSON.stringify(taller));
            assert.equal((await state()).cursor, opened.cursor + 1);
            console.log(JSON.stringify({ stage, pages: taller }));
            await shot('flow-edited');
            await click('[data-command=undo]');
            await b.wait(async () => (await source()) === example);
            await ready();
            assert.deepEqual(await pages(), initial);

            // The page box from Edit pages (LANGUAGE_12 §5, §7): one bleed edge of the
            // paginate, then the document's paper colour, which the preview paints under every
            // page; each one Undo step.
            stage = 'page-box';
            const property = (value) =>
                b.evaluate(
                    `(()=>{const f=document.querySelector("#publishing-flow-field");f.value=${JSON.stringify(value)};f.dispatchEvent(new Event("change",{bubbles:true}))})()`,
                );
            await property('bleed.right');
            await click('#publishing-flow-length');
            await b.key('a', ['Control']);
            await b.type('0.125');
            await click('#publishing-flow-apply');
            const bled = example.replace(
                '\\paginate(guide,decorations:[folios])',
                '\\paginate(guide,bleed:(right:0.125in),decorations:[folios])',
            );
            await b.wait(async () => (await source()) === bled);
            await ready();
            await property('paper');
            assert(
                await b.evaluate('!document.querySelector("#publishing-flow-paper-label").hidden'),
            );
            await click('#publishing-flow-paper');
            await b.key('a', ['Control']);
            await b.type('black');
            await click('#publishing-flow-apply');
            const papered = bled.replace(
                '\\document(style:basic)',
                '\\document(paper:black,style:basic)',
            );
            await b.wait(async () => (await source()) === papered);
            await ready();
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=document.querySelector('#native-frame').contentDocument;const p=[...d.querySelectorAll('rect.paper')];return p.length>0&&p.every((r)=>r.getAttribute('fill')==='#000000');})()`,
                ),
            );
            assert.match(
                await b.evaluate('document.querySelector("#publishing-flow-current").textContent'),
                /paper black/,
            );
            await shot('page-box');
            await click('[data-command=undo]');
            await b.wait(async () => (await source()) === bled);
            await click('[data-command=undo]');
            await b.wait(async () => (await source()) === example);
            await ready();
            assert.deepEqual(await pages(), initial);
            console.log(JSON.stringify({ stage }));

            // A named paper from Edit pages (LANGUAGE_12 §7): `size:` on the paginate, its pages
            // that paper exactly, and None removes it again; each one Undo step.
            stage = 'named-paper';
            await property('size');
            assert(
                await b.evaluate('!document.querySelector("#publishing-flow-size-label").hidden'),
            );
            await b.evaluate(
                `(()=>{const s=document.querySelector("#publishing-flow-size");s.value="3";s.dispatchEvent(new Event("change",{bubbles:true}))})()`,
            );
            await click('#publishing-flow-apply');
            await b.wait(async () => /\\paginate\(guide,\s*size:\s*a5,/.test(await source()));
            const sized = await source();
            assert.equal(sized.replace(/size:\s*a5,\s*/, ''), example);
            await ready();
            await b.wait(async () =>
                (
                    await b.evaluate(
                        'document.querySelector("#publishing-flow-current").textContent',
                    )
                ).startsWith('740/127 × 1050/127 in'),
            );
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-flow-size").value'),
                '3',
            );
            await b.evaluate(
                `(()=>{const s=document.querySelector("#publishing-flow-size");s.value="0";s.dispatchEvent(new Event("change",{bubbles:true}))})()`,
            );
            await click('#publishing-flow-apply');
            await b.wait(async () => (await source()) === example);
            await ready();
            await click('[data-command=undo]');
            await b.wait(async () => (await source()) === sized);
            await click('[data-command=undo]');
            await b.wait(async () => (await source()) === example);
            await ready();
            assert.deepEqual(await pages(), initial);
            console.log(JSON.stringify({ stage }));

            // A generated page holds only its paginate's text and decorations (LANGUAGE_12 §4):
            // with more of them, a drawing tool offers designed pages and none of them.
            stage = 'generated-page-takes-no-drawing';
            const show = await showPages();
            await click('#page-list button[data-generated=true]');
            await hidePages(show);
            await b.evaluate(
                '(()=>{document.querySelector("#publishing-flow-field").value="margin.top";document.querySelector("#publishing-flow-field").dispatchEvent(new Event("change",{bubbles:true}))})()',
            );
            await click('#publishing-flow-length');
            await b.key('a', ['Control']);
            await b.type('4');
            await click('#publishing-flow-apply');
            await b.wait(async () => (await source()) === edited);
            await ready();
            const extended = await pages(),
                occurrence = extended.generated.length;
            assert(occurrence > initial.generated.length);
            await click('#tool-rectangle');
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-draw="rectangle"]')`,
                ),
            );
            assert(
                await b.evaluate(
                    `(()=>{const d=document.querySelector('#native-frame').contentDocument;return [...d.querySelectorAll('svg.page')].every((page,i)=>!!page.querySelector('[data-publishing-draw]')===!document.querySelectorAll('#page-list li')[i]?.querySelector('button[data-generated=true]'));})()`,
                ),
                'a draw surface on each designed page and on no generated page',
            );
            assert.match(
                await b.evaluate("document.querySelector('#publishing-canvas-help').textContent"),
                /designed page/,
            );
            await b.key('Escape');
            await click('#publishing-frame-tool');
            await ready();
            const retained = edited;
            assert.equal(await source(), retained, 'choosing a tool writes nothing');
            await shot('generated-pages-no-drawing');
            // Download/Open keeps the explicit object/flow source, never resolved pages.
            stage = 'retained-project';
            const beforeOpen = await state();
            await click('[data-command=save-project]');
            await b.wait(async () =>
                (await fs.readdir(b.downloadDir)).some((n) => n.endsWith('.litryn-project')),
            );
            const saved = path.join(
                b.downloadDir,
                (await fs.readdir(b.downloadDir)).find((n) => n.endsWith('.litryn-project')),
            );
            await b.wait(async () => {
                try {
                    return (await fs.stat(saved)).size > 1000;
                } catch {
                    return false;
                }
            });
            await b.evaluate('window.confirm=()=>true');
            await b.files('#open-file', [saved]);
            await b.wait(async () => (await state()).document !== beforeOpen.document);
            assert.equal(await source(), retained);
            assert(!(await state()).trusted);
            assert.equal((await state()).steps, 0);
            if (!(await state()).authorized) await click('[data-command=trust]');
            await ready();
            assert.equal((await pages()).generated.length, occurrence);
            if (route === 'wasm') {
                stage = 'retained-recovery';
                const beforeRestore = await state();
                await click('#local-recovery summary');
                await click('#recovery-enabled');
                const complete =
                    'Array.from(document.querySelectorAll("[data-recovery-id]")).find(e=>e.textContent.startsWith("Continuation.litryn")&&e.textContent.includes("checkpoint with files and matching profile"))?.dataset.recoveryId';
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector('#recovery-status').textContent.startsWith('Recovery checkpoint persisted locally. ')&&!!${complete}`,
                    ),
                );
                const record = await b.evaluate(complete);
                await click(`[data-recovery-id="${record}"] button`);
                await b.wait(async () => (await state()).document !== beforeRestore.document);
                assert.equal(await source(), retained);
                assert(!(await state()).trusted);
                assert.equal((await state()).steps, 0);
                if (!(await state()).authorized) await click('[data-command=trust]');
                await ready();
                assert.equal((await pages()).generated.length, occurrence);
            }
            stage = 'retained-proof';
            await click('#export-open');
            await click('#publishing-preflight');
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#publishing-proof-result").textContent.length>0',
                ),
            );
            await click('#publishing-proof-pdf');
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

            // The document's identity (LANGUAGE_12 §7): typed in Export, written into
            // \document one field per Undo step, and carried into the PDF's Info.
            stage = 'document-identity';
            for (const [field, value] of [
                ['title', 'Lower Reach'],
                ['keywords', 'river, survey'],
            ]) {
                await click(`#document-${field}`);
                await b.key('a', ['Control']);
                await b.type(value);
            }
            await click('#document-identity-apply');
            await b.wait(async () => {
                const text = await source();
                return /title: ?"Lower Reach"/.test(text) && text.includes('["river", "survey"]');
            });
            await ready();
            for (const name of await fs.readdir(b.downloadDir))
                await fs.rm(path.join(b.downloadDir, name));
            await click('#publishing-proof-pdf');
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
            const titled = await fs.readFile(
                path.join(
                    b.downloadDir,
                    (await fs.readdir(b.downloadDir)).find((n) => n.endsWith('.pdf')),
                ),
            );
            const hex = [...'Lower Reach']
                .map((c) => c.charCodeAt(0).toString(16).toUpperCase().padStart(4, '0'))
                .join('');
            assert(titled.includes(`/Title <FEFF${hex}>`), 'the PDF carries the title');
            assert(titled.includes('/DisplayDocTitle true'));
            await shot('document-identity');
            await click('#export-close');
            await click('[data-command=undo]');
            await click('[data-command=undo]');
            await b.wait(async () => (await source()) === retained);
            await ready();

            // Page numbering (LANGUAGE_12 §7) from Pages: a generated page's numbering is its
            // paginate's; the list shows each label that is not the page's place.
            stage = 'page-numbering';
            {
                const opened = await showPages();
                await click('#page-list button[data-generated=true]');
                await b.wait(() =>
                    b.evaluate(
                        "!document.querySelector('#page-numbering-controls').disabled&&document.querySelector('#page-numbering-owner').textContent.length>0",
                    ),
                );
                await b.evaluate(
                    '(()=>{const s=document.querySelector("#page-numbering-style");s.value="roman";s.dispatchEvent(new Event("change",{bubbles:true}))})()',
                );
                await click('#page-numbering-apply');
                await b.wait(async () => /numbering: ?roman/.test(await source()));
                await ready();
                await b.wait(() =>
                    b.evaluate(
                        `[...document.querySelectorAll('#page-list button[data-generated=true]')].every(b=>/ · [ivxl]+/.test(b.textContent))`,
                    ),
                );
                await shot('page-numbering');
                await click('[data-command=undo]');
                await b.wait(async () => (await source()) === retained);
                await ready();
                await hidePages(opened);
            }
            // Sides (LANGUAGE_12 §7): Facing pages starts each chapter on a right page, so page 2
            // is a blank page and page 3 is opened by the break. The chapter style's Break before
            // offers Left page and Right page under a binding; Next page removes the blank page.
            stage = 'side-break';
            {
                await b.files('#open-file', [facingFile]);
                await b.wait(async () => (await source()) === facing);
                if (!(await state()).authorized) await click('[data-command=trust]');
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
                await click('#styles-open');
                await choose('#publishing-declaration', 'chapter');
                await choose('#publishing-declaration-field', 'break-before');
                assert.equal(
                    await b.evaluate(
                        `[...document.querySelector('#publishing-declaration-break').options].filter(o=>!o.disabled).map(o=>o.value).join()`,
                    ),
                    'none,column,frame,page,left,right',
                );
                await choose('#publishing-declaration-break', 'page');
                await click('#publishing-declaration-apply');
                await b.wait(async () => /break-before: ?page,/.test(await source()));
                await ready();
                await b.wait(async () => (await pages()).listed === 4);
                assert(!(await pageButtons()).some((p) => /blank/.test(p.text)));
                await click('#styles-close');
                await undoTo(before);
                await b.wait(async () => (await source()) === facing);
                await b.wait(async () => (await pages()).listed === 5);
                await hidePages(opened);
                console.log(JSON.stringify({ stage, pages: sided.length }));
            }
            // Spreads (LANGUAGE_12 §7): the canvas shows a spread's pages side by side, the root
            // spread and the one written in the notes' text alike; Pages marks them; a document
            // layer hides on every page, in this workspace only.
            stage = 'spread';
            {
                await click('details.app-menu:first-of-type summary');
                await click('[data-command=examples]');
                await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
                await clickExample(b, 'Spread');
                await b.wait(async () => (await source()) === spreadExample);
                if (!(await state()).authorized) await click('[data-command=trust]');
                await b.wait(async () => (await state()).authorized);
                await ready();
                const geometry = () =>
                    b.evaluate(
                        `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('svg.page')].map(s=>{const r=s.getBoundingClientRect(),v=s.ownerDocument.defaultView;return{x:Math.round(r.x+v.scrollX),y:Math.round(r.y+v.scrollY),w:Math.round(r.width),h:Math.round(r.height),spread:s.parentElement.dataset.spread??null}})`,
                    );
                // Typing on the notes page (Pages closed, so nothing covers the canvas) repaints
                // it; the spread pages kept keep their places. The proofs' downloads took the
                // window's focus (Firefox): the page takes it back before keys typed there count,
                // since a page without the focus refuses them.
                await b.activate();
                assert.equal(await b.evaluate('document.hasFocus()'), true);
                {
                    const shown = await geometry();
                    await queriesQuiet(b);
                    const p = await pagePoint(2, 2, 0.85);
                    await b.click(p.x, p.y);
                    await b.wait(() =>
                        b.evaluate(
                            `document.querySelector('#native-frame').contentWindow.litrynPreview?.selectionState().nativeSelection?.collapsed===true`,
                        ),
                    );
                    await queriesQuiet(b);
                    await b.type('x');
                    await b.wait(async () => (await source()).length === spreadExample.length + 1);
                    await ready();
                    assert.deepEqual(await geometry(), shown);
                    await click('[data-command=undo]');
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
                        `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('path[data-graphic]')].filter(e=>['#eee8dc','#dee8f0'].includes(e.getAttribute('fill'))).map(e=>e.style.visibility)`,
                    );
                await b.wait(async () => (await tints()).length === 4);
                assert((await tints()).every((v) => v === ''));
                await click('#document-layers li[data-document-layer=art] .layer-eye');
                await b.wait(async () => (await tints()).every((v) => v === 'hidden'));
                assert.equal(await source(), spreadExample);
                await click('#document-layers li[data-document-layer=art] .layer-eye');
                await b.wait(async () => (await tints()).every((v) => v === ''));
                // Lock it: the art rows of the page shown are locked, and only those.
                const lockedRows = () =>
                    b.evaluate(`document.querySelectorAll('#layers-list li[data-locked]').length`);
                await click('#page-list li:first-child button');
                await b.wait(() =>
                    b.evaluate(`document.querySelector('#layers-page').textContent==='page 1'`),
                );
                await b.wait(() =>
                    b.evaluate(`document.querySelectorAll('#layers-list li').length>0`),
                );
                assert.equal(await lockedRows(), 0);
                await click('#document-layers li[data-document-layer=art] .layer-lock');
                await b.wait(async () => (await lockedRows()) > 0);
                await click('#document-layers li[data-document-layer=art] .layer-lock');
                await b.wait(async () => (await lockedRows()) === 0);
                assert.equal(await source(), spreadExample);
                await hidePages(opened);
                console.log(JSON.stringify({ stage, pages: boxes.length }));
            }
            // Copies written once (LANGUAGE_12 §4, §7, §9): a master page applied to page 2, its
            // decoration detached there, and the mask tool on page 1's picture; each one Undo
            // step, undone back to the example's exact bytes.
            stage = 'master-pages';
            {
                await click('details.app-menu:first-of-type summary');
                await click('[data-command=examples]');
                await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
                await clickExample(b, 'Master pages');
                await b.wait(async () => (await source()) === masterExample);
                if (!(await state()).authorized) await click('[data-command=trust]');
                await b.wait(async () => (await state()).authorized);
                await ready();
                const cursor = (await state()).cursor;
                const opened = await showPages();
                await b.wait(async () => (await pages()).listed === 2);
                await click('#page-list li:nth-child(2) button');
                await choose('#pages-master', 'layout');
                await click('#pages-master-apply');
                await b.wait(async () => (await source()).includes('through:[column,column-2]'));
                await ready();
                assert(
                    (await source()).includes(
                        '\\page(next,width:6in,height:8.5in, decorations: [furniture]){',
                    ),
                );
                await click('#decorations-open');
                await choose('#publishing-decorations-owner', 'next');
                await choose('#publishing-decorations-artwork', 'furniture');
                await click('#publishing-decorations-detach');
                await b.wait(async () =>
                    (await source()).includes(
                        '\\page(next,width:6in,height:8.5in, decorations: []){\n  \\rectangle(',
                    ),
                );
                await ready();
                assert((await source()).includes('\\frame(folio-2,'));
                await shot('master-pages');
                await undoTo(cursor);
                await b.wait(async () => (await source()) === masterExample);
                await hidePages(opened);
                // The picture is node 4: furniture's two, fade's one, then layout's decoration.
                await click('#publishing-frame-tool');
                await queriesQuiet(b);
                const picture = await objectPoint('#4');
                await b.click(picture.x, picture.y);
                await choose('#object-mask', 'fade');
                await click('#object-mask-apply');
                await b.wait(async () => (await source()).includes('\\group(mask: fade){'));
                await ready();
                await undoTo(cursor);
                await b.wait(async () => (await source()) === masterExample);
                console.log(JSON.stringify({ stage, copies: 3 }));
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
                        'open-trust-generated-pages-type-undo-flow-continuation-no-drawing-project-proof-identity-numbering-side-break-spread-master-pages',
                    passed: true,
                }),
            );
        } catch (error) {
            console.error(
                JSON.stringify({
                    stage,
                    feedback: await b
                        .evaluate(
                            `({canvas:document.querySelector('#publishing-canvas-error').textContent,action:document.querySelector('#publishing-action-error').textContent,notice:document.querySelector('#notice').textContent,title:document.querySelector('#properties-title').textContent})`,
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
