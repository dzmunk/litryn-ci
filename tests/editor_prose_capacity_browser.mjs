// Frozen ordinary-prose cold capacity and real native continuation. No OS IME.
import fs from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';
import { launchEditor } from '../tools/editor.mjs';
import {
    clickExample,
    withEditorBrowser,
    awaitPublication,
    check,
    pause,
    openSourcePane,
} from './editor_browser_driver.mjs';
import { fixtures } from './editor_prose_fixtures.mjs';
import {
    atParagraphStart,
    atStoryEnd,
    caretAtOffset,
    caretToStoryEnd,
    paragraphStart,
} from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
import { installExchangeHold } from './editor_exchange_hold.mjs';
const [
    worker = 'build-editor-prose-outgoing-native/litryn_editor_worker',
    browser = 'google-chrome',
] = process.argv.slice(2);
const editorAssets = process.env.LITRYN_EDITOR_ASSETS || 'build-editor-prose-outgoing-app';
const inspectionAssets =
    process.env.LITRYN_INSPECTION_ASSETS || 'build-editor-prose-outgoing-inspection';
// The repeated case opens through the bundled example, so that example's bytes are its source.
const bundled = await fs.readFile('examples/editor-prose-100.litryn', 'utf8');
const selected = fixtures()
    .filter(
        (r) =>
            r.name.includes('prose-100') &&
            (!process.env.LITRYN_PROSE_CASE || r.name === process.env.LITRYN_PROSE_CASE),
    )
    .map((r) => (r.name === 'repeated-prose-100' ? { ...r, source: bundled } : r));
check(selected.length > 0, 'Known frozen capacity case');
const samples = Number(process.env.LITRYN_PROSE_SAMPLES || 1);
check(Number.isInteger(samples) && samples > 0 && samples <= 20, 'Bounded sample count');
for (const row of selected) {
    const dir = temporaryDirectory('litryn-prose-capacity-');
    const file = path.join(dir, row.name + '.litryn');
    await fs.writeFile(file, row.source);
    const app = await launchEditor({
        worker,
        editorAssets,
        inspectionAssets,
        family: 'Tinos',
        fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
            path.join('dependencies/fonts/tinos', `Tinos-${f}.ttf`),
        ),
    });
    try {
        await withEditorBrowser(browser, async (b) => {
            await b.viewport(1440, 1000);
            await b.navigate(app.url);
            await openSourcePane(b);
            const wait = async (predicate) => {
                const end = Date.now() + 60000;
                while (Date.now() < end) {
                    if (await predicate()) return;
                    await pause(25);
                }
                throw Error(
                    'Capacity condition timed out: ' +
                        JSON.stringify({
                            case: row.name,
                            revision: app.snapshot().revision,
                            preview: app.snapshot().preview,
                            renderStatus: app.snapshot().renderStatus,
                            diagnostic: app.snapshot().diagnostic,
                            notice: await b.evaluate(
                                `document.querySelector(${jsHook('status.notice')}).textContent`,
                            ),
                        }),
                );
            };
            const ready = () =>
                wait(() =>
                    b.evaluate(
                        `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)};})()`,
                    ),
                );
            const click = async (selector) => {
                await b.reveal(selector);
                await wait(() =>
                    b.evaluate(
                        `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.disabled&&!e.hidden;})()`,
                    ),
                );
                await b.clickElement(selector);
            };
            await ready();
            await b.evaluate('window.confirm=()=>true');
            // A render held: a render request's reply, or the render a typed command's exchange
            // carries after its reply.
            await b.evaluate(`(${installExchangeHold.toString()})()`);
            await b.evaluate(
                `(()=>{window.__exchangeHold=async()=>{if(!window.__capacityHold)return;window.__capacityRenderPending++;try{await new Promise((done)=>setTimeout(done,window.__capacityHold));}finally{window.__capacityRenderPending--;}};window.__capacityRequests=[];window.__capacityRenderPending=0;const old=window.fetch.bind(window);window.fetch=async(...args)=>{const start=performance.now();const rendering=String(args[0])==='render';if(rendering)window.__capacityRenderPending++;let r;try{r=await old(...args);if(rendering&&window.__capacityHold)await new Promise((done)=>setTimeout(done,window.__capacityHold));}finally{if(rendering)window.__capacityRenderPending--;}const end=performance.now();if(window.__capacityRequests.length===1024)throw Error('Trace bound exceeded');const request=args[1]?.body?JSON.parse(args[1].body):{};window.__capacityRequests.push({route:String(args[0]),start,end,kind:request.kind,revision:request.revision});return r;};})()`,
            );
            const opened = Date.now();
            if (row.name === 'repeated-prose-100') {
                await click(hook('file.examples'));
                await clickExample(b, '100 prose paragraphs');
                await wait(
                    () => app.snapshot().projection === row.source && app.snapshot().authorized,
                );
            } else {
                await b.files(hook('file.open-input'), [file]);
                await wait(
                    () => app.snapshot().projection === row.source && !app.snapshot().trusted,
                );
                if (!app.snapshot().authorized) await click(hook('scripts.trust'));
                await b.wait(() => app.snapshot().authorized);
            }
            await ready();
            const coldMs = Date.now() - opened;
            await awaitPublication(b, app);
            const cold = structuredClone(app.snapshot().usage);
            check(cold.optimized && cold.overfull === 0, 'Cold native publication');
            const sourceUpdates = [];
            for (let sample = 0; sample < samples; sample++) {
                await openSourcePane(b);
                await click(hook('source.editor'));
                await caretToStoryEnd(b, row.source);
                const inputStarted = Date.now();
                await b.type('S');
                await wait(() => app.snapshot().projection === atStoryEnd(row.source, 'S'));
                const committed = Date.now();
                await ready();
                await wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('preview.pane')}).getAttribute("aria-busy")==="false"`,
                    ),
                );
                sourceUpdates.push({
                    sample,
                    commitObservedMs: committed - inputStarted,
                    activeFrameMs: Date.now() - inputStarted,
                    timing: await b.evaluate(
                        `JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).timing`,
                    ),
                });
                await click(hook('edit.undo'));
                await wait(() => app.snapshot().projection === row.source);
                await ready();
            }
            await openSourcePane(b);
            await click(hook('source.editor'));
            await caretToStoryEnd(b, row.source);
            // Each render reaches the page 400 ms late, so 'T' is typed while the render 'S'
            // starts is pending however fast the worker answers.
            await b.evaluate('void(window.__capacityHold=400)');
            await b.type('S');
            await wait(() => app.snapshot().projection === atStoryEnd(row.source, 'S'));
            await wait(() => b.evaluate('window.__capacityRenderPending>0'));
            const busyInputStarted = Date.now();
            await b.type('T');
            await wait(() => app.snapshot().projection === atStoryEnd(row.source, 'ST'));
            await b.evaluate('void(window.__capacityHold=0)');
            await ready();
            const busyInputMs = Date.now() - busyInputStarted;
            const busyTiming = await b.evaluate(
                `JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).timing`,
            );
            for (let undo = 0; undo < 2 && app.snapshot().projection !== row.source; undo++) {
                const before = app.snapshot().projection;
                await click(hook('edit.undo'));
                await wait(() => app.snapshot().projection !== before);
                await ready();
            }
            check(
                app.snapshot().projection === row.source,
                'Source input during native render and Undo preserve exact bytes',
            );
            const pages = await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll("svg.page").length`,
            );
            check(pages > 1, 'Complete later pages exist');
            // Source navigation asks the native source-reveal query for an exact fresh stop.
            // Expected source positions below are assertions only, never submitted patches.
            // The page holds the keyboard with its caret: a reveal has landed. A caret alone may be
            // the one an Undo left there, while the keyboard is still in Source.
            const pageHoldsKeyboard = () =>
                b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')});return document.activeElement===f&&!!f.contentWindow.litrynPreview.observe().nativeSelection&&f.contentDocument.activeElement?.getAttribute('aria-label')==='Committed native text input';})()`,
                );
            const reveal = async (paragraph) => {
                await openSourcePane(b);
                await click(hook('source.editor'));
                await caretAtOffset(b, paragraphStart(row.source, paragraph));
                await click(hook('selection.reveal-document'));
                await ready();
                await wait(pageHoldsKeyboard);
            };
            for (const paragraph of [0, 50]) {
                await reveal(paragraph);
                await b.type('Z');
                const changed = atParagraphStart(row.source, paragraph, 'Z');
                await wait(() => app.snapshot().projection === changed);
                await ready();
                await click(hook('edit.undo'));
                await wait(() => app.snapshot().projection === row.source);
                await ready();
            }
            await openSourcePane(b);
            await click(hook('source.editor'));
            await b.key('f', ['Control']);
            await click(hook('search.text'));
            await b.type('begins with');
            await click(hook('search.close'));
            await click(hook('source.editor'));
            await caretToStoryEnd(b, row.source);
            await click(hook('selection.reveal-document'));
            await ready();
            await wait(pageHoldsKeyboard);
            const start = Date.now();
            for (let i = 0; i < 40; i++) {
                await b.type('x');
                await pause(32);
            }
            const typed = Date.now();
            await wait(() => app.snapshot().projection === atStoryEnd(row.source, 'x'.repeat(40)));
            await ready();
            await wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection`,
                ),
            );
            const insertReady = Date.now();
            for (let i = 0; i < 40; i++) {
                await b.key('Backspace');
                await pause(32);
            }
            const deleted = Date.now();
            await wait(() => app.snapshot().projection === row.source);
            await ready();
            await wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection`,
                ),
            );
            const drained = Date.now();
            await b.type('Q');
            await wait(() => app.snapshot().projection === atStoryEnd(row.source, 'Q'));
            await ready();
            await click(hook('edit.undo'));
            await wait(() => app.snapshot().projection === row.source);
            await ready();
            await click(hook('edit.redo'));
            await wait(() => app.snapshot().projection === atStoryEnd(row.source, 'Q'));
            await ready();
            await click(hook('edit.undo'));
            await wait(() => app.snapshot().projection === row.source);
            await ready();
            await click(hook('view.fit-width'));
            await reveal(99);
            await wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.pane')}).getAttribute("aria-busy")==="false"&&!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection`,
                ),
            );
            await b.screenshot(
                `/tmp/litryn-capacity-${b.firefox ? 'firefox' : 'chrome'}-${row.name}.png`,
            );
            const beforeFiles = new Set(await fs.readdir(b.downloadDir));
            await click(
                (await b.evaluate(
                    `document.querySelector(${jsHook('file.download-source')}).hidden`,
                ))
                    ? hook('file.save-source')
                    : hook('file.download-source'),
            );
            let downloaded;
            await wait(async () => {
                downloaded = (await fs.readdir(b.downloadDir)).find(
                    (n) => n.endsWith('.litryn') && !beforeFiles.has(n),
                );
                return (
                    downloaded &&
                    (await fs.stat(path.join(b.downloadDir, downloaded))).size ===
                        Buffer.byteLength(row.source)
                );
            });
            const downloadedFile = path.join(b.downloadDir, downloaded);
            check(
                (await fs.readFile(downloadedFile, 'utf8')) === row.source,
                'Exact source Download',
            );
            const old = app.snapshot().document;
            await b.wait(
                () =>
                    app.snapshot().exported &&
                    b.evaluate(`!document.querySelector(${jsHook('file.open')}).disabled`),
            );
            await b.files(hook('file.open-input'), [downloadedFile]);
            await wait(() => app.snapshot().document !== old);
            check(
                app.snapshot().projection === row.source &&
                    !app.snapshot().trusted &&
                    !app.snapshot().steps,
                'Reopen exact source with intentional trust/history reset',
            );
            if (!app.snapshot().authorized) await click(hook('scripts.trust'));
            await b.wait(() => app.snapshot().authorized);
            await ready();
            check(!b.errors.length, JSON.stringify(b.errors));
            const evidence = await b.evaluate(
                `({requests:window.__capacityRequests,timing:JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).timing})`,
            );
            console.log(
                JSON.stringify({
                    case: row.name,
                    sha256: row.sha256,
                    bytes: row.bytes,
                    browser: b.version,
                    coldMs,
                    pages,
                    cold,
                    sourceUpdates,
                    busyInputMs,
                    busyTiming,
                    insertBurstMs: typed - start,
                    insertDrainMs: insertReady - typed,
                    deleteBurstMs: deleted - insertReady,
                    deleteDrainMs: drained - deleted,
                    sourceExact: true,
                    sourcePaneEdit: true,
                    firstMiddleLater: true,
                    characters: 40,
                    deletions: 40,
                    continuedTyping: true,
                    undoRedo: true,
                    downloadReopen: true,
                    finalUsage: app.snapshot().usage,
                    liveBytes: app.snapshot().liveBytes,
                    peakBytes: app.snapshot().peakBytes,
                    ...evidence,
                    osIme: 'UNRUN',
                }),
            );
        });
    } finally {
        await app.close();
        await fs.rm(dir, { recursive: true, force: true });
    }
}
