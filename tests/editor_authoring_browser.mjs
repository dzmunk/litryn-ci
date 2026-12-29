// The ordinary Live authoring journey on either engine route, through visible
// tools only: no source typing and no internal IDs or hashes are entered. Each
// step checks the exact source change it caused; Source view verifies afterwards.
import assert from 'node:assert/strict';
import os from 'node:os';
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    found,
    queriesQuiet,
    withEditorBrowser,
    openSourcePane,
    closeSourcePane,
    applyStyle,
    chooseFromMenu,
    pdfCheck,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, jsFieldControl, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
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
// New opens the blank starter: an empty story on its first generated page.
// The authoring journey then opens an explicit fixed-page publication.
const starter = await fs.readFile('examples/starters/blank.litryn', 'utf8');
const blank = await fs.readFile('examples/authoring-blank.litryn', 'utf8');
const blankFile = path.join(temporaryDirectory('litryn-authoring-'), 'Untitled.litryn');
await fs.writeFile(blankFile, blank);
const png = path.resolve('examples/resources/gradient.png');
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
        // Inch coordinates on a rendered page; geometry is a gesture input, not authority.
        // The canvas scrolls so the point is visible, as a person would.
        const pagePoint = async (page, x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[${page}],at=()=>{const p=s.createSVGPoint();p.x=${x};p.y=${y};return p.matrixTransform(s.getScreenCTM());};let q=at();const h=f.clientHeight,w=f.clientWidth;if(q.y<40||q.y>h-40||q.x<20||q.x>w-20){f.contentWindow.scrollBy(q.x<20||q.x>w-20?q.x-w/2:0,q.y-h/2);q=at();}const r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};})()`,
            );
        // Where an object's handle is, once the tool chosen has put it there.
        const objectPoint = (id) =>
            found(b, () =>
                b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),g=f.contentDocument.querySelector('[data-publishing-object="${id}"] rect');if(!g)return null;const centre=()=>{const r=g.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2};};let c=centre();const h=f.clientHeight,w=f.clientWidth;if(c.y<40||c.y>h-40||c.x<20||c.x>w-20){f.contentWindow.scrollBy(c.x<20||c.x>w-20?c.x-w/2:0,c.y-h/2);c=centre();}const fr=f.getBoundingClientRect();return{x:fr.x+c.x,y:fr.y+c.y};})()`,
                ),
            );
        const objectSelected = (id) =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object="${id}"]')?.getAttribute('aria-pressed')==='true'`,
            );
        const changed = async (before, expected, steps = 1) => {
            await b.wait(async () => (await source()) === expected);
            await ready();
            const now = await state();
            assert.equal(now.cursor, before.cursor + steps);
            assert.equal(now.steps, now.cursor);
            return now;
        };
        // Both ends are computed after one scroll so the gesture stays inside the view.
        // Firefox creates the target before writing it; wait for a complete, stable file.
        const downloaded = async (file) => {
            let last = -1;
            await b
                .wait(async () => {
                    const names = await fs.readdir(b.downloadDir);
                    const size = (await fs.stat(file).catch(() => null))?.size ?? 0;
                    const done =
                        size > 0 && size === last && !names.some((n) => n.endsWith('.part'));
                    last = size;
                    return done;
                })
                .catch(async (error) => {
                    const names = await fs.readdir(b.downloadDir);
                    const sizes = await Promise.all(
                        names.map(async (n) => {
                            const at = path.join(b.downloadDir, n);
                            return `${n}:${(await fs.stat(at).catch(() => null))?.size ?? 'gone'}`;
                        }),
                    );
                    throw Error(`${path.basename(file)} never finished: ${sizes.join(' ')}`, {
                        cause: error,
                    });
                });
        };
        const drag = async (page, a, z) => {
            await queriesQuiet(b);
            const mid = [(a[0] + z[0]) / 2, (a[1] + z[1]) / 2];
            await pagePoint(page, ...mid);
            const from = await pagePoint(page, ...a),
                to = await pagePoint(page, ...z);
            await b.drag(from, to);
        };
        try {
            await b.viewport(width, height);
            await b.navigate(app.url);
            // The browser-owned route redirects once to its tokenized page during load.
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

            stage = 'startup';
            const start = await state();
            assert(start.trusted);
            assert.equal(await source(), starter);
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane`,
                ),
                'closed',
            );
            // No flow warning in the status bar; File › Document Info… names the kind.
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('typography.view')}).textContent`,
                ),
                '',
            );
            await click(hook('menu.file'));
            await click(hook('file.document-info'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('document-info.kind', ' input')})?.value==='Publication'`,
                ),
            );
            await click(hook('document-info.close'));
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('document-info.dialog')}).open`),
            );
            await shot('startup');

            stage = 'new-publication';
            await b.evaluate('window.confirm=()=>true');
            await click(hook('file.new'));
            await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
            await shot('new-dialog');
            await click(hook('new.create'));
            await b.wait(async () => (await state()).document !== start.document);
            await ready();
            let now = await state();
            assert.equal(await source(), starter);
            assert.equal(now.steps, 0);
            assert(now.trusted);

            stage = 'open-fixed-page';
            await b.files(hook('file.open-input'), [blankFile]);
            await b.wait(async () => (await state()).document !== now.document);
            assert.equal(await source(), blank);
            // Nothing in this source can execute, so no authorization is asked for.
            assert((await state()).authorized);
            await ready();
            now = await state();
            assert.equal(now.steps, 0);

            stage = 'draw-frame';
            await click(hook('tool.frame'));
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector("[data-publishing-draw]")`,
                ),
            );
            await drag(0, [1, 9.125], [7, 9.75]);
            await b.wait(async () => /\\frame\(\s*frame1,/.test(await source()));
            await ready();
            const drawnSource = await source();
            console.log(JSON.stringify({ stage, source: drawnSource }));
            now = await changed(now, drawnSource);

            stage = 'type';
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.selectionState().story==='story1'`,
                ),
            );
            await b.type('Live journey text.');
            // Native prose retains ordinary typed punctuation.
            const words = String.raw`Live journey text.`;
            await b.wait(async () => (await source()).includes(words));
            await ready();
            const typed = await source();
            console.log(JSON.stringify({ stage, source: typed }));
            assert(drawnSource.includes('\\story(story1, through: frame1){}'));
            assert.equal(
                typed.replace(words, ''),
                drawnSource,
                'typing inserts only between the empty story braces',
            );
            now = await state();
            await shot('text-caret');

            stage = 'style';
            for (let i = 0; i < 5; i++) await b.key('ArrowLeft', ['Shift']);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.selectionState().nativeSelection?.collapsed===false`,
                ),
            );
            await shot('text-range');
            await applyStyle(b, 'body', 'selection');
            await shot('styles');
            await b.wait(async () => (await source()).includes(String.raw`\format(body){`));
            await ready();
            const styled = await source();
            console.log(JSON.stringify({ stage, source: styled }));
            // The only change is one wrapper around the native range; no other byte moves.
            assert.equal(styled.replace(/\\format\(body\)\{([^{}]*)\}/, '$1'), typed);
            now = await changed(now, styled);

            stage = 'add-page';
            await queriesQuiet(b);
            await click(hook('pages.add'));
            await b.wait(async () => (await source()).includes('\\page(width:'));
            await ready();
            const pagedSource = await source();
            console.log(JSON.stringify({ stage, source: pagedSource }));
            now = await changed(now, pagedSource);

            stage = 'thread';
            await click(hook('tool.select'));
            {
                await queriesQuiet(b);
                const p = await objectPoint('frame1');
                await b.click(p.x, p.y);
            }
            await b.wait(() => objectSelected('frame1'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('properties.title')}).textContent==="Text frame"`,
                ),
            );
            await shot('frame-selected');
            // Its outlet, past the right side of the selected frame, so over none of its text, draws
            // the next frame of its thread.
            {
                const p = await b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.contentDocument.querySelector('[data-publishing-outlet="frame1"]'),r=o.getBoundingClientRect(),q=f.getBoundingClientRect(),box=o.parentNode.querySelector('rect').getBoundingClientRect();return{x:q.x+r.x+r.width/2,y:q.y+r.y+r.height/2,past:r.left-box.right};})()`,
                );
                assert(p.past > 0, `the outlet stands past its frame: ${JSON.stringify(p)}`);
                await b.click(p.x, p.y);
            }
            // The Frame tool is on: each page takes a drawing.
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector("[data-publishing-draw]")`,
                ),
            );
            await drag(1, [1, 1], [7, 4]);
            await b.wait(async () => /\\frame\(\s*frame2,/.test(await source()));
            await ready();
            const threaded = await source();
            console.log(JSON.stringify({ stage, source: threaded }));
            assert(threaded.includes('through: [frame1, frame2]'), threaded);
            now = await changed(now, threaded);

            stage = 'place-image';
            await b.files(hook('image.place-file'), [png]);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('tool.image')}).getAttribute("aria-pressed")==="true"`,
                ),
            );
            await drag(1, [1, 5], [4, 8]);
            await b.wait(async () => (await source()).includes(String.raw`\image(`));
            await ready();
            const placed = await source();
            console.log(JSON.stringify({ stage, source: placed }));
            // The image names its file first: the path the editor gives the bytes it placed.
            // It has no id.
            assert.match(placed, /\\image\(\s+"images\/[0-9a-f]{64}\.png",\s+x: /);
            now = await changed(now, placed);

            stage = 'image-crop-fit';
            await click(hook('tool.select'));
            // The canvas names an object with no id by `#N`, its node in this revision.
            const unnamedImage = `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object^="#"][aria-label^="Image"]')`;
            await b.wait(() => b.evaluate(`!!${unnamedImage}`));
            const imageId = await b.evaluate(`${unnamedImage}.dataset.publishingObject`);
            {
                await queriesQuiet(b);
                const p = await objectPoint(imageId);
                await b.click(p.x, p.y);
            }
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('properties.title')}).textContent==="Image"`,
                ),
            );
            await shot('image-selected');
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsFieldControl('image.fit')}).disabled`),
            );
            // A drag wrote x, y and a width; the height follows the picture.
            assert.equal(
                await b.evaluate(`document.querySelector(${jsFieldControl('image.height')}).value`),
                '',
            );
            // Fitting is a group's: a new group wraps the image, its box the rectangle it fills.
            await chooseFromMenu(b, fieldControl('image.fit'), 'contain');
            await b.wait(async () => (await source()) !== placed);
            await ready();
            const cropped = await source();
            console.log(JSON.stringify({ stage, source: cropped }));
            assert.match(cropped, /\\group\([^)]*fit: contain[^)]*\)\{\s*\\image\(/);
            now = await changed(now, cropped);

            // A group that fits the image places it: dragging the image moves that group by its
            // own x and y, and the image's bytes stay; one Undo step.
            stage = 'fitted-image-move';
            await b.wait(() => b.evaluate(`!!${unnamedImage}`));
            {
                await queriesQuiet(b);
                const fitted = await b.evaluate(`${unnamedImage}.dataset.publishingObject`);
                const from = await objectPoint(fitted);
                await b.dragBy(from, 48, 32);
            }
            await b.wait(async () => (await source()) !== cropped);
            await ready();
            const movedGroup = await source();
            console.log(JSON.stringify({ stage, source: movedGroup }));
            const imageCall = (text) => text.slice(text.indexOf('\\image('));
            const groupCall = (text) =>
                /\\group\(([^)]*fit: contain[^)]*)\)/.exec(text)[1].replace(/\s+/g, ' ');
            assert.equal(imageCall(movedGroup), imageCall(cropped));
            assert.notEqual(groupCall(movedGroup), groupCall(cropped));
            assert.match(groupCall(movedGroup), /x: [^,]+, y: [^,]+/);
            assert.equal((await state()).cursor, now.cursor + 1);
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === cropped);
            await ready();
            now = await state();

            stage = 'reorder-pages';
            await click(`${hook('pages.list')} li:nth-child(2) ${hook('pages.select')}`);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('properties.title')}).textContent==="Page"`,
                ),
            );
            // Page › Move Page Earlier moves the page Properties is about.
            await click(hook('menu.page'));
            await click(hook('page-menu.earlier'));
            await b.wait(async () => (await source()) !== cropped);
            await ready();
            const reordered = await source();
            console.log(JSON.stringify({ stage, source: reordered }));
            // Page declaration order is page order; only the moved declaration, with its body, changes place.
            assert(
                reordered.indexOf(String.raw`\page(width:`) <
                    reordered.indexOf(String.raw`\page(page,`),
            );
            const others = (text) =>
                text.split('\n').filter((line) => line && !line.startsWith(String.raw`\page(`));
            assert.deepEqual(others(reordered).sort(), others(cropped).sort());
            now = await changed(now, reordered);
            await shot('pages');

            stage = 'undo-redo';
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === cropped);
            await ready();
            await click(hook('edit.redo'));
            await b.wait(async () => (await source()) === reordered);
            await ready();
            now = await state();

            if (route === 'wasm') {
                // Browser-owned recovery keeps the exact readable bytes and admitted PNG;
                // Restore is a fresh untrusted owner with empty history.
                stage = 'local-recovery';
                await click(hook('recovery.item'));
                await click(hook('recovery.enabled'));
                // The first checkpoint can be source-only while the profile/files are
                // still collected; restore the complete one (its row is rebuilt on upgrade).
                const complete =
                    'Array.from(document.querySelectorAll("[data-recovery-id]")).find(e=>e.textContent.startsWith("Untitled.litryn")&&e.textContent.includes("checkpoint with files and matching profile"))?.dataset.recoveryId';
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('recovery.status')}).textContent.startsWith("Recovery checkpoint kept in this browser. ")&&!!${complete}`,
                    ),
                );
                const record = await b.evaluate(complete);
                assert(record);
                await click(`[data-recovery-id="${record}"] button`);
                await b.wait(async () => (await state()).document !== now.document);
                const restored = await state();
                assert.equal(await source(), reordered);
                assert(!restored.trusted);
                assert.equal(restored.steps, 0);
                assert.equal(restored.cursor, 0);
                assert(restored.filesGeneration > 0);
                assert(restored.authorized);
                await ready();
                now = await state();
            }
            stage = 'source-view';
            await openSourcePane(b);
            // Wrapped lines can put the end of even this short document outside CodeMirror's
            // rendered range. Check the whole editor document and every line it has drawn.
            const pane = await b.evaluate(`(()=>{
                const content=document.querySelector('.cm-content'),view=content.cmTile.root.view;
                const doc=view.state.doc;
                return {source:doc.toString(),lines:[...content.querySelectorAll('.cm-line')].map(
                    line=>[doc.lineAt(view.posAtDOM(line)).number,line.textContent])};
            })()`);
            assert.equal(pane.source, reordered);
            assert(pane.lines.length, 'Source has rendered lines');
            const lines = reordered.split('\n');
            for (const [number, text] of pane.lines)
                assert.equal(text, lines[number - 1], `Source line ${number}`);
            assert.equal(
                (await state()).revision,
                now.revision,
                'switching views never edits source',
            );
            await shot('source');
            await closeSourcePane(b);
            await ready();

            stage = 'save-project';
            await click(hook('file.save-project'));
            const project = path.join(b.downloadDir, 'Untitled.litryn-project');
            await downloaded(project);
            const projectBytes = await fs.readFile(project);
            assert(projectBytes.length > 1000);

            stage = 'open-project';
            await b.evaluate('window.confirm=()=>true');
            await b.files(hook('file.open-input'), [project]);
            await b.wait(async () => (await state()).document !== now.document);
            const opened = await state();
            assert.equal(await source(), reordered);
            assert.equal(opened.trusted, false);
            assert.equal(opened.steps, 0);
            await shot('untrusted');
            assert((await state()).authorized, 'no Lua: composes without an authorization grant');
            await ready();

            stage = 'overset-text';
            await click(hook('tool.text'));
            {
                const p = await pagePoint(1, 1.5, 1.1);
                await b.click(p.x, p.y);
            }
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.selectionState().story==='story'`,
                ),
            );
            await b.type('One.');
            await b.key('Enter');
            await b.type('Two.');
            await b.wait(async () => (await source()).includes('One.\n\nTwo.'));
            await ready();

            stage = 'overset-refusal';
            // A frame with room for the first of its text's lines: preflight names the blocked
            // story, proof is refused without changing source, and one Undo restores the exact
            // bytes.
            const beforeOverset = await state();
            await click(hook('tool.select'));
            {
                const p = await objectPoint('frame');
                await b.click(p.x, p.y);
            }
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('properties.title')}).textContent==="Text frame"`,
                ),
            );
            await click(fieldControl('frame.height'));
            await b.key('a', ['Control']);
            await b.type('0.25in');
            await b.key('Tab');
            await b.wait(async () => (await source()).includes('height: 0.25in'));
            await ready();
            await click(hook('export.open'));
            await click(hook('export.preflight'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.preflight-blockers')}).textContent.includes("story: overset")`,
                ),
            );
            await shot('export-blocked');
            const blockedSource = await source();
            await click(hook('export.pdf-proof'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.error')}).textContent.length>0`,
                ),
            );
            assert.equal(await source(), blockedSource);
            await click(hook('export.close'));
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === beforeOverset.source);
            await ready();

            stage = 'export';
            await click(hook('export.open'));
            await click(hook('export.preflight'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.result')}).textContent.length>0`,
                ),
            );
            await shot('export');
            const proofResult = await b.evaluate(
                `document.querySelector(${jsHook('export.result')}).textContent`,
            );
            console.log(JSON.stringify({ stage, proofResult }));
            await click(hook('export.pdf-proof'));
            // The name seen is the one read: Firefox may replace the file it created while it
            // writes the download.
            const whole = pdfCheck(b.downloadDir);
            let pdf;
            await b.wait(async () => !!(pdf = await whole()));
            assert.equal(pdf.bytes.subarray(0, 8).toString(), '%PDF-1.7');
            await click(hook('export.close'));
            assert.deepEqual(b.errors, []);
            console.log(
                JSON.stringify({
                    browser: b.version,
                    route,
                    journey:
                        'new-draw-type-style-page-thread-image-crop-reorder-undo' +
                        (route === 'wasm' ? '-recovery' : '') +
                        '-source-project-trust-preflight-proof',
                    passed: true,
                }),
            );
        } catch (error) {
            // Visible task feedback at the failing step; observations only.
            console.error(
                JSON.stringify({
                    stage,
                    source: await source().catch(() => null),
                    feedback: await b
                        .evaluate(
                            `({action:document.querySelector(${jsHook('properties.action-error')}).textContent,notice:document.querySelector(${jsHook('status.notice')}).textContent,title:document.querySelector(${jsHook('properties.title')}).textContent,tool:[...document.querySelectorAll(${jsHook('tool.palette', ' [aria-pressed=true]')})].map(e=>e.id),selection:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.selectionState(),active:document.activeElement?.id})`,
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
