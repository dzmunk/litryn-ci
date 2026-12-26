import { snapshotExpression } from './editor_snapshot_expression.mjs';
// One real selected-story journey on either existing engine route.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import os from 'node:os';
import path from 'node:path';
import fs from 'node:fs/promises';
import { decodeProject, encodeProject, readProjectEntries } from '../apps/editor/host/project.mjs';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    chooseValue,
    applyStyle,
    chooseFromMenu,
    closeSourcePane,
    examplesShown,
    holdReads,
    openAdvanced,
    openEditStyle,
    queriesQuiet,
    resetStyleField,
    selectObject,
    setStyleField,
    styleRow,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, hookKey, jsFieldControl, jsHook, jsHookKey } from './editor_hooks.mjs';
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
const stories = await fs.readFile('examples/publishing-stories.litryn', 'utf8'),
    article =
        /\\story\(article, through: \[[^\]]*\]\)\{\\block\(composer: paragraph\)\{([^}\\]*)/.exec(
            stories,
        )[1],
    // A long article through unequal frames composes with the composer it declares.
    source = stories.replace(article, Array(4).fill(article).join(' ')),
    directory = temporaryDirectory('litryn-publishing-browser-'),
    file = path.join(directory, 'publishing-stories.litryn');
await fs.writeFile(file, source);
const composedSource = source.replace(
    '{\\block(composer: paragraph){Across',
    '{\\block(composer: line){Across',
);
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // The contextual inspector is persistent; reopen it so each step reads fresh native state.
        // This owning test edits exact records through the explicit Advanced publication
        // route; ordinary direct-canvas journeys are covered by editor_authoring_browser.
        const openProperties = async () => {
            if (!(await b.evaluate(`document.querySelector(${jsHook('properties.panel')}).hidden`)))
                await click(hook('properties.toggle'));
            await click(hook('properties.toggle'));
            // The panel's sections fill as the readings it opens with arrive, moving what is
            // below them: the next click waits until none is in flight.
            await queriesQuiet(b);
            await openAdvanced(b);
        };
        // The page `id` chosen in Pages (shown if hidden): Properties shows its producer. True
        // when Pages was shown for it, to hide again.
        const choosePage = async (id) => {
            const opened = !(await b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('pages.panel')})).display!=='none'`,
            ));
            if (opened) await click(hook('pages.toggle'));
            const owner = `document.querySelector(${jsHook('properties.page')})?.dataset.owner??''`;
            const count = await b.evaluate(
                `document.querySelectorAll(${jsHook('pages.row')}).length`,
            );
            for (let at = 1; at <= count; at++) {
                await click(`${hookKey('pages.row', at)} ${hook('pages.select')}`);
                await b.wait(async () => (await b.evaluate(owner)).length > 0);
                if ((await b.evaluate(owner)) === id) return opened;
            }
            throw Error(`No page ${id} in Pages`);
        };
        // Compare both views of the selected object, including the first lazy toolbar read.
        const sameDimension = (toolbar, panel) =>
            b.wait(() =>
                b.evaluate(
                    `(()=>{const a=document.querySelector(${JSON.stringify(toolbar)}),b=document.querySelector(${JSON.stringify(panel)});return !!a?.getBoundingClientRect().width&&!a.disabled&&a.value!==''&&a.value===b?.value})()`,
                ),
            );
        // A Properties field typed and committed with Enter, its section opened when closed.
        const enter = async (control, value) => {
            await b.reveal(control);
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${JSON.stringify(control)}).disabled`),
            );
            await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(control)});e.focus();e.value=${JSON.stringify(value)}})()`,
            );
            await b.key('Enter');
        };
        // A point of page `page` (from 0), in inches, in the top document's coordinates; the page
        // scrolled to the middle first.
        const pagePoint = (page, x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[${page}];s.scrollIntoView({block:'center'});const p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y};})()`,
            );
        // A drag from one point of a page to another, once the queries rest.
        const pageDrag = async (page, from, to) => {
            await queriesQuiet(b);
            const start = await pagePoint(page, ...from);
            await b.drag(start, await pagePoint(page, ...to));
        };
        // Page › Move Page Earlier or Later, on the page chosen.
        const movePage = async (item) => {
            await click(hook('menu.page'));
            await click(item);
        };
        const openExport = async () => {
            if (await b.evaluate(`document.querySelector(${jsHook('export.dialog')}).open`))
                await click(hook('export.close'));
            await click(hook('export.open'));
        };
        const closeSurface = async () =>
            click(
                (await b.evaluate(`document.querySelector(${jsHook('edit-style.dialog')})?.open`))
                    ? hook('edit-style.close')
                    : (await b.evaluate(`document.querySelector(${jsHook('export.dialog')}).open`))
                      ? hook('export.close')
                      : hook('properties.toggle'),
            );
        const choose = (selector, _index, value) => chooseValue(b, selector, value);
        // With whole, until the quiet session has completed the pages left pending (PUBLISHING
        // "Pending pages"): a read of a page past the viewport waits for it.
        const ready = (whole = false) =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&(${!whole}||!p.pendingPages())&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                ),
            );
        // A format reply counts as installed a task after its last (Strike) reply is read: the
        // controls take the replies at once and render in a microtask.
        const installObservations = () =>
            b.evaluate(
                `(()=>{window.publishingGestures=[];const log=(event)=>{const t=event.target;if(t.closest?.(${jsHook('properties.panel')})||t.matches?.(${jsHook('properties.toggle')})){publishingGestures.push({type:event.type,trusted:event.isTrusted,id:t.id,value:t.value,key:event.key,disabled:t.disabled,active:document.activeElement?.id});if(publishingGestures.length>64)publishingGestures.shift();}};for(const type of ['pointerdown','click','keydown','input','change','submit'])document.addEventListener(type,log,true);const original=window.fetch;window.publishingRequests=[];window.publishingPending=new Set();let sequence=0;window.fetch=async(...args)=>{const route=String(args[0]),id=++sequence,body=args[1]?.body?JSON.parse(args[1].body):null,log=(phase)=>{publishingRequests.push({id,route,phase,body,ms:performance.now()});if(publishingRequests.length>100)publishingRequests.shift();};if(route==='state')return original(...args);publishingPending.add(id);log('start');try{const response=await original(...args);if(route==='render'&&window.holdFrameRender===body.revision){window.holdFrameRender=null;await new Promise(resolve=>window.releaseFrameUpdate=resolve);}if(route.endsWith('/update.bin')&&window.holdFrameUpdate&&response.headers.get('X-Litryn-Revision')===window.holdFrameUpdate){window.holdFrameUpdate=null;await new Promise(resolve=>window.releaseFrameUpdate=resolve);}if(route==='format-state'&&body.revision===window.holdFrameFormatRevision){window.holdFrameFormatRevision=null;window.frameFormatHeld={body};await new Promise(resolve=>window.releaseFrameFormat=resolve);}if(route==='format-state'){const json=response.json.bind(response);response.json=async()=>{const value=await json();log('body');if(body.wrappers?.includes(1))window.lastConsumedFormat={...body,ms:performance.now()};if(body.wrappers?.includes(2))setTimeout(()=>{installedFormats.push({...body,installedMs:performance.now()});if(installedFormats.length>32)installedFormats.shift();});return value;};}return response;}finally{publishingPending.delete(id);log('complete');}};window.installedFormats=[];window.frameEvents=[];window.frameObserved=new WeakSet();})()`,
            );
        let stage = 'startup';
        try {
            await b.viewport(1440, 1000);
            await b.navigate(app.url);
            await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
            await ready();
            await b.evaluate('window.confirm=()=>true');
            stage = 'open';
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await state()).projection === source);
            assert.equal((await state()).trusted, false);
            await openProperties();
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('story.choice')}).options.length===3`),
            );
            assert.equal(
                await b.evaluate(`document.querySelector(${jsHook('story.show')}).disabled`),
                true,
            );
            await closeSurface();
            await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).trusted);

            await installObservations();
            stage = 'article-composes';
            await openProperties();
            await click(hook('story.show'));
            await ready();
            const composes = await state();
            assert.equal(composes.source, Buffer.from(source).toString('base64'));
            assert.equal(composes.steps, 0);
            stage = 'explicit-composer-choice';
            await choose(hook('composer.choice'), 1, 'line');
            await b.wait(async () => (await state()).projection === composedSource);
            await closeSurface();
            await ready();
            const original = await state();
            assert.equal(original.selectedStory, 'article');
            assert.equal(original.steps, 1);
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll("svg.page").length`,
                ),
                2,
            );
            stage = 'native-input';
            const point = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).find(g=>g.ink),svg=w.document.querySelectorAll('svg.page')[g.page],p=svg.createSVGPoint();p.x=g.ink[0]+(g.ink[2]-g.ink[0])/4;p.y=(g.ink[1]+g.ink[3])/2;const s=p.matrixTransform(svg.getScreenCTM()),fr=f.getBoundingClientRect();return{x:fr.x+s.x,y:fr.y+s.y};})()`,
            );
            await b.click(point.x, point.y);
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection === composedSource.replace('Across', 'ZAcross'),
            );
            await ready();
            const edited = await state();
            assert.equal(edited.cursor, original.cursor + 1);
            assert.equal(edited.selectedStory, 'article');
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === original.source);
            await ready();
            const select = async (index) => {
                await openProperties();
                await choose(hook('story.choice'), index, ['article', 'caption', 'note'][index]);
                await click(hook('story.show'));
                await closeSurface();
                await ready();
            };
            stage = 'caption';
            await select(1);
            const caption = await state();
            assert.equal(caption.selectedStory, 'caption');
            assert.equal(caption.source, original.source);
            assert.equal(caption.steps, edited.steps);
            // This source Text spans a real native hard break. Query exact native cell
            // endpoints on its second line; browser text geometry grants no authority.
            const captionEdge = async (position, after) =>
                b.evaluate(
                    `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if((n(at+80)&2)||n(at+32)+(${after}?n(at+40):0)!==${position})continue;const left=q(at+48),right=q(at+64),svg=w.document.querySelectorAll('svg.page')[n(at+8)],p=new w.DOMPoint(left+(right-left)*(${after}?.8:.2),(q(at+56)+q(at+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('Missing native caption edge');})()`,
                );
            stage = 'named-story-style';
            // A character's cell on the caption's last line, or its first: a frame's first line
            // stands by its ascent, without its extra leading (LANGUAGE "Frame alignment"); a later
            // one keeps it.
            const nativeCellHeight = (line = 'last') =>
                b.evaluate(
                    `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;let last=-1;for(let i=0;i<n(120);i++){const at=base+i*96;if(!(n(at+80)&2)&&(last<0||v.getBigInt64(at+56,true)${line === 'last' ? '>' : '<'}v.getBigInt64(last+56,true)))last=at;}if(last<0)throw Error('Missing native character');return String(v.getBigInt64(last+72,true)-v.getBigInt64(last+56,true));})()`,
                );
            const oldHeight = BigInt(await nativeCellHeight());
            const oldFirst = BigInt(await nativeCellHeight('first'));
            await applyStyle(b, 'caption', 'story');
            const styledSource = composedSource.replace(
                '\\story(caption, through:',
                '\\story(caption, text-style: caption, through:',
            );
            await b.wait(async () => (await state()).projection === styledSource);
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 1);
            const newHeight = BigInt(await nativeCellHeight());
            assert.equal(
                newHeight,
                1550960412n,
                '26pt named minimum leading reaches actual native caret geometry',
            );
            assert(newHeight > oldHeight, 'named style changes actual native geometry');
            stage = 'start-aligned-live-caption';
            await openEditStyle(b, 'caption');
            await setStyleField(b, 'align', '0');
            const startAligned = styledSource.replace(
                '\\style(caption, for: \\caption, ',
                '\\style(caption, for: \\caption, align: start, ',
            );
            await b.wait(async () => (await state()).projection === startAligned);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 2);
            const alignedPoint = await captionEdge(0, false);
            await b.click(alignedPoint.x, alignedPoint.y);
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection === startAligned.replace('{A short', '{ZA short'),
            );
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 3);
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).projection === startAligned);
            await ready();
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).projection === styledSource);
            await ready();
            const stylePoint = await captionEdge(0, false);
            await b.click(stylePoint.x, stylePoint.y);
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection === styledSource.replace('{A short', '{ZA short'),
            );
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 2);
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).projection === styledSource);
            await ready();
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === caption.source);
            await ready();
            assert.equal(
                BigInt(await nativeCellHeight()),
                oldHeight,
                'Undo restores exact native metrics',
            );
            stage = 'named-native-range';
            {
                const a = await captionEdge(0, false),
                    z = await captionEdge(7, true);
                await b.drag({ x: a.x, y: a.y }, { x: z.x, y: z.y });
            }
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false`,
                ),
            );
            await applyStyle(b, 'caption', 'selection');
            const rangedSource = composedSource.replace(
                '{A short ',
                String.raw`{\format(caption){A short} `,
            );
            await b.wait(async () => (await state()).projection === rangedSource);
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 1);
            const rangedFirst = BigInt(await nativeCellHeight('first'));
            assert(
                rangedFirst > oldFirst && rangedFirst < newHeight,
                'inline style changes font metrics without applying story paragraph leading',
            );
            assert.equal(
                BigInt(await nativeCellHeight()),
                oldHeight,
                'a line holding none of its text stands as it did',
            );
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === caption.source);
            await ready();
            assert.equal(
                BigInt(await nativeCellHeight()),
                oldHeight,
                'range Undo restores native geometry',
            );
            stage = 'caption-hard-break-input';
            const secondLine = 'A short caption uses the line-oriented composer.\n'.length;
            const captionPoint = await captionEdge(secondLine, false);
            await b.click(captionPoint.x, captionPoint.y);
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(String.raw`\newline()Its`, String.raw`\newline()ZIts`),
            );
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 1);
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === caption.source);
            await ready();
            stage = 'caption-hard-break-selection';
            {
                const a = await captionEdge(secondLine, false),
                    z = await captionEdge(secondLine + 1, true);
                await b.drag({ x: a.x, y: a.y }, { x: z.x, y: z.y });
            }
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false`,
                ),
            );
            await b.key('Backspace');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(String.raw`\newline()Its`, String.raw`\newline()ts`),
            );
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 1);
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === caption.source);
            await ready();

            stage = 'caption-hard-break-range';
            {
                const a = await captionEdge(secondLine - 2, false),
                    z = await captionEdge(secondLine + 1, true);
                await b.drag({ x: a.x, y: a.y }, { x: z.x, y: z.y });
            }
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false`,
                ),
            );
            await b.key('Backspace');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(String.raw`.\newline()I`, ''),
            );
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 1);
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === caption.source);
            await ready();
            stage = 'generated';
            await select(2);
            assert.equal((await state()).selectedStory, 'note');
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
                null,
            );
            assert.equal((await state()).source, original.source);
            stage = 'return';
            await select(0);
            assert.equal((await state()).selectedStory, 'article');
            assert.equal((await state()).source, original.source);
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('properties.action-error')}).textContent`,
                ),
                '',
            );
            const fill = async (selector, value) => {
                await click(selector);
                await b.key('a', ['Control']);
                // Typing nothing replaces nothing: clearing a field takes its own key.
                if (value) await b.type(value);
                else await b.key('Backspace');
                await b.key('Tab');
                assert.equal(
                    await b.evaluate(`document.querySelector(${JSON.stringify(selector)}).value`),
                    value,
                );
            };
            // A positive frame gesture starts after the source graph and formatting owner have
            // installed their results: the page's update is let go once the graph is read. The
            // reading of the marks of the Source range an Undo selects is asked at once, ahead
            // of the graph (EDITOR_APP "Commands at the caret"), so where that reading is held
            // (`read`) the graph waits its turn behind it, and the update is let go once the
            // reading is held.
            const releaseCanvasUpdate = async (read = false) => {
                const revision = JSON.stringify((await state()).revision);
                await b.wait(() =>
                    b.evaluate(
                        read
                            ? `!!window.releaseFrameUpdate&&window.frameFormatHeld?.body.revision===${revision}`
                            : `!!window.releaseFrameUpdate&&publishingRequests.some(r=>r.route==='publishing-state'&&r.phase==='complete'&&r.body.revision===${revision})`,
                    ),
                );
                await b.evaluate('releaseFrameUpdate()');
            };
            // A background render can still answer for the old revision after the canvas
            // drains. Hold only the new edit's own update (or its render for a full page).
            const holdCanvas = async (work = 'publication') => {
                const revision = String(BigInt((await state()).revision) + 1n);
                await b.evaluate(
                    `(()=>{const revision=${JSON.stringify(revision)};window.frameFormatHeld=window.releaseFrameFormat=window.releaseFrameUpdate=null;window.holdFrameUpdate=${work !== 'page'}?revision:null;window.holdFrameRender=${work === 'page'}?revision:null;window.holdFrameFormatRevision=${work === 'read'}?revision:null;})()`,
                );
                return revision;
            };
            const undoExact = async (bytes, canvas = false) => {
                if (canvas) await holdCanvas();
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).source === bytes);
                if (canvas) await releaseCanvasUpdate();
                await ready();
            };
            stage = 'complete-publication';
            await openProperties();
            await click(hook('view.all-pages'));
            await closeSurface();
            await ready();
            const complete = await state();
            assert.equal(complete.selectedStory, null);
            assert.equal(complete.compositionView, 'Publication');
            assert.equal(complete.source, original.source);
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll("svg.page").length`,
                ),
                2,
            );
            // A frame is selected on the canvas of all pages, where its Properties write each
            // field as it is committed: one edit, no Apply.
            stage = 'frame-resize';
            await openProperties();
            await selectObject(b, 'lead');
            await sameDimension(fieldControl('placement.width'), fieldControl('frame.width'));
            await fill(fieldControl('frame.width'), '3.5in');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace('width: 3in', 'width: 3.5in'),
            );
            await closeSurface();
            await ready();
            await undoExact(original.source);
            stage = 'frame-toolbar-width';
            await openProperties();
            await selectObject(b, 'lead');
            await sameDimension(fieldControl('placement.width'), fieldControl('frame.width'));
            await enter(fieldControl('placement.width'), '3.25in');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace('width: 3in', 'width: 3.25in'),
            );
            await ready();
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsFieldControl('frame.width')})?.value==='3.25in'`,
                ),
            );
            await closeSurface();
            await undoExact(original.source);
            stage = 'frame-toolbar-columns';
            await openProperties();
            await selectObject(b, 'lead');
            await sameDimension(fieldControl('placement.columns'), fieldControl('frame.columns'));
            await enter(fieldControl('placement.columns'), '2');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace('frame(lead,', 'frame(lead, columns: 2,'),
            );
            await ready();
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsFieldControl('frame.columns')})?.value==='2'`,
                ),
            );
            await closeSurface();
            await undoExact(original.source);
            // Duplicate threads a copy after the frame, which takes the next free name.
            stage = 'frame-duplicate';
            await openProperties();
            await selectObject(b, 'lead');
            const frameIds = (text) =>
                [...text.matchAll(/\\frame\(\s*([A-Za-z][\w-]*),/g)].map((m) => m[1]);
            const before = frameIds((await state()).projection);
            await click(hook('object.duplicate'));
            await b.wait(async () => frameIds((await state()).projection).length > before.length);
            const extra = frameIds((await state()).projection).find((id) => !before.includes(id));
            await closeSurface();
            await ready();
            const created = await state();
            assert.equal(
                created.projection.match(/Across the quiet workshop/g).length,
                source.match(/Across the quiet workshop/g).length,
                'frame duplication never duplicates story text',
            );
            // Its Story section moves a frame of the thread earlier: lead, copy, continued
            // becomes copy, lead, continued, one edit.
            stage = 'frame-thread';
            await openProperties();
            await selectObject(b, extra);
            await click(`${hook('thread.list')} button[aria-label="Move thread frame 2 earlier"]`);
            await b.wait(async () => (await state()).revision !== created.revision);
            await closeSurface();
            await ready();
            assert.notEqual((await state()).source, created.source);
            await undoExact(created.source);
            stage = 'frame-delete';
            await openProperties();
            await selectObject(b, extra);
            await click(hook('object.delete'));
            await b.wait(async () => !frameIds((await state()).projection).includes(extra));
            await closeSurface();
            await ready();
            await undoExact(created.source);
            await undoExact(original.source);
            assert.equal((await state()).cursor, complete.cursor);
            stage = 'page-order';
            // A page moves with its whole body.
            const opening = /\\page\(opening,[^]*?\n\}/.exec(composedSource)[0],
                continuation = /\\page\(continuation,[^]*?\n\}/.exec(composedSource)[0];
            const reorderedSource = composedSource
                .replace(opening, 'TEMP_PAGE_RECORD')
                .replace(continuation, opening)
                .replace('TEMP_PAGE_RECORD', continuation);
            await b.evaluate(
                `window.beforePageMove=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview`,
            );
            const pagesShown = await choosePage('opening');
            await movePage(hook('page-menu.later'));
            await b.wait(async () => (await state()).projection === reorderedSource);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, complete.cursor + 1);
            // Not a wait for the current page: the old page has no authority.
            assert.equal(
                await b.evaluate('window.beforePageMove.isActive()'),
                false,
                'old page mapping has no current authority',
            );
            // The page moved stays chosen, by its id, now the last: Later moves it no further.
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('properties.page')})?.dataset.owner==='opening'`,
                ),
            );
            const settled = (await state()).projection;
            await movePage(hook('page-menu.later'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('properties.action-error')}).textContent.length>0||document.querySelector(${jsHook('status.notice')})?.textContent.length>0`,
                ),
            );
            assert.equal((await state()).projection, settled);
            assert.equal((await state()).cursor, complete.cursor + 1);
            if (pagesShown) await click(hook('pages.toggle'));
            stage = 'complete-caption-input';
            // The frames selected above leave the canvas selecting objects: the Text tool
            // places a caret.
            await click(hook('tool.text'));
            // Resolve the caption's global target from its native story scope. Its local
            // logical zero is distinct from the article's logical zero.
            const fullPoint =
                await b.evaluate(`(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')};
   if(d.version!==3||d.stories.length!==3)throw Error('Expected complete scoped snapshot');
   const target=d.stories[0].targets,v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296;
   const base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;
   for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at)!==target||n(at+32)!==0||(n(at+80)&2))continue;
    if(n(at+8)!==1)throw Error('Caption mapping did not follow reordered opening page');
    const svg=w.document.querySelectorAll('svg.page')[n(at+8)];svg.scrollIntoView({block:'start'});
    const left=q(at+48),right=q(at+64),point=new w.DOMPoint(left+(right-left)*.2,(q(at+56)+q(at+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();
    return{x:r.x+point.x,y:r.y+point.y};}throw Error('Missing complete-publication caption caret');})()`);
            await b.click(fullPoint.x, fullPoint.y);
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection === reorderedSource.replace('A short ', 'ZA short '),
            );
            await ready();
            assert((await state()).cursor > complete.cursor);
            assert.equal((await state()).selectedStory, null);
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await undoExact(Buffer.from(reorderedSource).toString('base64'));
            await undoExact(complete.source);
            stage = 'current-story-capacity';
            await openProperties();
            await selectObject(b, 'continued');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('story.capacity')}).textContent.includes("0 overset")&&document.querySelector(${jsHook('story.capacity')}).textContent.includes("still composing")===false`,
                ),
            );
            await b.evaluate(
                `window.previousCapacityReader=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview`,
            );
            await fill(fieldControl('frame.height'), '0.125in');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(
                        'width: 5in, height: 6in',
                        'width: 5in, height: 0.125in',
                    ),
            );
            await ready();
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('story.capacity')}).textContent.includes("1 overset")&&document.querySelector(${jsHook('story.status')}).textContent.includes("article: overset")`,
                ),
            );
            assert.equal(
                await b.evaluate('window.previousCapacityReader.publishing()'),
                null,
                'retired publication cannot report current capacity',
            );
            assert.equal((await state()).cursor, complete.cursor + 1);
            const blockedProof = await state();
            // The first Export brings its own rules before showing any controls.
            const exportLayout = () =>
                b.evaluate(
                    `getComputedStyle(document.querySelector(${jsHook('export.controls')})).display`,
                );
            assert.notEqual(await exportLayout(), 'grid');
            await openExport();
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('export.dialog')}).open`),
            );
            assert.equal(await exportLayout(), 'grid');
            await click(hook('export.preflight'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.result')}).textContent.includes("blocking stories")&&document.querySelector(${jsHook('export.preflight-blockers')}).textContent.includes("article: overset")`,
                ),
            );
            await click(hook('export.pdf-proof'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.error')}).textContent.includes("Nothing was exported")`,
                ),
            );
            const afterBlockedProof = await state();
            assert.equal(afterBlockedProof.source, blockedProof.source);
            assert.equal(afterBlockedProof.highWater, blockedProof.highWater);
            assert.equal(afterBlockedProof.cursor, blockedProof.cursor);
            await click(hook('export.close'));
            // Advanced publication, closed when the frame was selected on the canvas.
            await openAdvanced(b);
            await click(hook('properties.refresh'));
            await click(hook('export.open'));
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('export.controls')}).disabled`),
            );
            assert(
                (
                    await b.evaluate(
                        `document.querySelector(${jsHook('export.error')}).textContent`,
                    )
                ).includes('Nothing was exported'),
                'routine graph refresh preserves proof refusal',
            );
            await closeSurface();
            await undoExact(complete.source);
            stage = 'unplaced-story-preservation';
            await openProperties();
            await selectObject(b, 'caption-box');
            await click(hook('object.delete'));
            await b.wait(async () => !(await state()).projection.includes('\\frame(caption-box'));
            await ready();
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('story.status')}).textContent.includes("caption: not placed; its text is kept")`,
                ),
            );
            assert((await state()).projection.includes('A short ' + String.raw`\emph{caption}`));
            assert.equal((await state()).cursor, complete.cursor + 1);
            await closeSurface();
            await click(hook('tool.select'));
            await undoExact(complete.source, true);
            stage = 'canvas-frame-move';
            // At 100%, where a quarter inch is whole pixels: the window opens at Fit Page, where a
            // browser's rounded pointer may stop a hundredth of an inch short.
            await chooseValue(b, hook('view.zoom'), '1');
            // Records the pointer's events on the shown page, each page frame once, and around
            // it, in `frameEvents` (its last hundred): ahead of the page's own listeners, the
            // handle each reached (an id per handle element), and the page's state then.
            const observeFrame = `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument,w=f.contentWindow;const record=(entry)=>{frameEvents.push({...entry,ms:performance.now(),pending:[...publishingPending],publication:f.contentWindow?.litrynPreview?.identity,installed:installedFormats.at(-1)});if(frameEvents.length>100)frameEvents.shift();};const types=['pointerdown','pointermove','pointerup','pointercancel','gotpointercapture','lostpointercapture'];if(!window.hostObserved){window.hostObserved=true;for(const type of types)window.addEventListener(type,event=>{if(event.target?.closest?.('iframe'))return;record({type:'host '+type,trusted:event.isTrusted,buttons:event.buttons,x:event.clientX,y:event.clientY});},true);}if(!d||!w||frameObserved.has(d))return;frameObserved.add(d);for(const type of types)w.addEventListener(type,event=>{const h=event.target.closest?.('[data-publishing-frame]');const ids=(window.frameHandles??=new WeakMap());if(h&&!ids.has(h))ids.set(h,(window.frameHandleCount=(window.frameHandleCount??0)+1));record({type,handle:h?ids.get(h):0,trusted:event.isTrusted,buttons:event.buttons,x:event.clientX,y:event.clientY,busy:h?.getAttribute('aria-busy')??null,pressed:h?.getAttribute('aria-pressed')??null,connected:event.target.isConnected});},true);})()`;
            // Drained, the session is idle with the current revision's format states read; a source
            // caret (`formats` false) has none to read.
            const canvasReady = (drained = true, formats = true) =>
                b.wait(() =>
                    b.evaluate(
                        `(()=>{${observeFrame};const d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-publishing-frame]').length===4&&(!${drained}||((!${formats}||installedFormats.some(r=>r.document===d.document&&r.revision===d.revision&&!r.visual))&&publishingPending.size===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)&&d.queue.pendingCommands===0&&d.queue.changing===0));})()`,
                    ),
                );
            await canvasReady();
            const framePoint = async (resize = false, frame = 'lead') =>
                b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument,said=document.querySelector(${jsHook('canvas.error')});if(said&&!window.canvasSaid){window.canvasSaid=[];new MutationObserver(()=>{canvasSaid.push({ms:performance.now(),text:said.textContent});if(canvasSaid.length>20)canvasSaid.shift();}).observe(said,{childList:true,characterData:true,subtree:true});}const g=d.querySelector('[data-publishing-frame="${frame}"]'),e=g.querySelector(${JSON.stringify(resize ? '[data-publishing-resize]' : 'rect')}),svg=g.ownerSVGElement;${observeFrame};e.scrollIntoView({block:'center'});const x=Number(e.getAttribute('x'))+(${resize}?.05:.5),y=Number(e.getAttribute('y'))+(${resize}?.05:.5),m=svg.getScreenCTM(),r=f.getBoundingClientRect(),point=(x,y)=>{const p=svg.createSVGPoint();p.x=x;p.y=y;const q=p.matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y};};return{start:point(x,y),end:point(x+.25,y+.25)};})()`,
                );
            await openProperties();
            const checkPlacement = async (toolbar, panel, value) => {
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${JSON.stringify(toolbar)})?.value===${JSON.stringify(value)}`,
                    ),
                );
                await sameDimension(toolbar, panel);
                assert.equal((await state()).projection, composedSource);
            };
            let gesture = await framePoint();
            await b.hold(gesture.start);
            await b.holdMove(gesture.end);
            await checkPlacement(fieldControl('placement.x'), fieldControl('frame.x'), '1.25in');
            await b.key('Escape');
            await b.release(gesture.end);
            await checkPlacement(fieldControl('placement.x'), fieldControl('frame.x'), '1in');
            await canvasReady();
            gesture = await framePoint();
            await b.hold(gesture.start);
            await b.holdMove(gesture.end);
            await checkPlacement(fieldControl('placement.y'), fieldControl('frame.y'), '1.25in');
            await b.release(gesture.end);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(
                        'x: 1in, y: 1in, width: 3in',
                        'x: 1.25in, y: 1.25in, width: 3in',
                    ),
            );
            await ready();
            assert.equal((await state()).cursor, complete.cursor + 1);
            await undoExact(complete.source, true);
            await canvasReady();
            // A frame drags past its page's top left into the bleed, as any object does: its x
            // and y are written negative, and Undo restores them.
            stage = 'canvas-frame-bleed';
            gesture = await framePoint();
            await b.drag(gesture.start, {
                x: gesture.start.x - 5 * (gesture.end.x - gesture.start.x),
                y: gesture.start.y - 5 * (gesture.end.y - gesture.start.y),
            });
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(
                        'x: 1in, y: 1in, width: 3in',
                        'x: -0.25in, y: -0.25in, width: 3in',
                    ),
            );
            await ready();
            await undoExact(complete.source, true);
            await canvasReady();
            stage = 'canvas-frame-resize';
            gesture = await framePoint(true);
            await b.hold(gesture.start);
            await b.holdMove(gesture.end);
            await checkPlacement(
                fieldControl('placement.width'),
                fieldControl('frame.width'),
                '3.25in',
            );
            await b.release(gesture.end);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(
                        'width: 3in, height: 1in',
                        'width: 3.25in, height: 1.25in',
                    ),
            );
            await ready();
            assert.equal((await state()).cursor, complete.cursor + 1);
            console.log(
                JSON.stringify({
                    stage: 'frame-gesture-order',
                    route,
                    browser: b.version,
                    observations: await b.evaluate(
                        '({events:frameEvents,formats:installedFormats,queries:publishingRequests.filter(r=>r.route==="format-state")})',
                    ),
                }),
            );
            // Undo selects the exact restored source span. Its real formatting query can
            // outlive current publication adoption; paint alone is not idle admission.
            stage = 'canvas-format-query-ordering';
            const undoRevision = await holdCanvas('read');
            await click(hook('edit.undo'));
            await b.wait(
                async () =>
                    (await state()).source === complete.source &&
                    (await state()).revision === undoRevision,
            );
            await releaseCanvasUpdate(true);
            const older = await b.evaluate('frameFormatHeld.body');
            await ready();
            await canvasReady(false);
            // Meanwhile a word of the article is selected in Source, and its reading is held in
            // its turn: the Undo's answer, come late, is the older one and is never shown over
            // what the buttons show for the newer selection.
            const strong = `(()=>{const e=document.querySelector(${jsHook('format.strong')});return [e.disabled,e.dataset.tooltip,e.getAttribute('aria-pressed')].join(' ')})()`;
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,at=v.state.doc.toString().indexOf('Across');window.releaseOlderFormat=window.releaseFrameFormat;window.holdFrameFormatRevision=${JSON.stringify(undoRevision)};v.dispatch({selection:{anchor:at,head:at+6}});})()`,
            );
            const shown = await b.evaluate(strong);
            await b.evaluate('releaseOlderFormat()');
            await b.wait(() =>
                b.evaluate(
                    `installedFormats.some(r=>r.revision===${JSON.stringify(undoRevision)}&&r.from===${older.from}&&r.to===${older.to})`,
                ),
            );
            assert.equal(await b.evaluate(strong), shown, `${stage}: the older answer not shown`);
            stage = 'canvas-held-format-query';
            await b.wait(() => b.evaluate(`window.frameFormatHeld.body.from!==${older.from}`));
            const held = await state();
            assert.equal(await b.evaluate('frameFormatHeld.body.revision'), held.revision);
            gesture = await framePoint();
            await b.click(gesture.start.x, gesture.start.y);
            // The press on the handle left standing is neither refused nor applied while the query
            // runs. It starts at once when the canvas already stood on the Undo's publication as
            // the query began, and otherwise waits, shown busy on the frame; the record says which.
            const lead = `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-frame="lead"]')`;
            const pressWaited = (await b.evaluate(`${lead}.getAttribute('aria-busy')`)) === 'true';
            assert.equal(
                await b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent`),
                '',
            );
            assert.equal((await state()).source, held.source);
            assert.equal((await state()).cursor, held.cursor);
            assert.equal((await state()).highWater, held.highWater);
            console.log(
                JSON.stringify({
                    stage: 'frame-query-wait',
                    route,
                    browser: b.version,
                    waited: pressWaited,
                    revision: held.revision,
                    publication: held.artifact.publication,
                    query: await b.evaluate('frameFormatHeld.body'),
                    feedback: await b.evaluate(
                        `document.querySelector(${jsHook('canvas.error')}).textContent`,
                    ),
                }),
            );
            await b.evaluate('releaseFrameFormat()');
            await b.wait(() => b.evaluate('publishingPending.size===0'));
            await canvasReady();
            // Once the query ends the same graph is current again and takes the press: the frame
            // is selected and focused, nothing moved, and nothing is reported.
            const focusedLead = () =>
                b.wait(() =>
                    b.evaluate(
                        `(()=>{const g=${lead};return !!g&&!g.hasAttribute('aria-busy')&&g.getAttribute('aria-pressed')==='true'&&g.ownerDocument.activeElement===g})()`,
                    ),
                );
            await focusedLead();
            assert.equal(
                await b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent`),
                '',
            );
            assert.equal((await state()).source, held.source);
            assert.equal((await state()).cursor, held.cursor);
            // A drag made while the session reads, or while the publication it was made on gives
            // way to the next, is not lost: not when its button is lifted before the answer, not
            // when the answer comes between its last move and its release, which moves no more.
            // Escape gives it up.
            const moved = composedSource.replace(
                'x: 1in, y: 1in, width: 3in',
                'x: 1.25in, y: 1.25in, width: 3in',
            );
            const resized = composedSource.replace(
                'width: 3in, height: 1in',
                'width: 3.25in, height: 1.25in',
            );
            const nothingSaid = async () =>
                assert.equal(
                    await b.evaluate(
                        `document.querySelector(${jsHook('canvas.error')}).textContent`,
                    ),
                    '',
                    stage,
                );
            // Undoes a nudge, and holds either the read that follows its publication or that
            // publication on its way to the page, installed in place or (`page`) as a new page
            // frame, where the pointer cannot be captured again. Whether a press during the read
            // starts at once or waits for the page depends on whether the canvas stood on that
            // publication when the read began; each case says which it met, and either way the
            // drag must land once.
            const nudgeUndone = async (work) => {
                // The preceding Undo can still be installing its graph, and the pages it left
                // pending still be coming. Press once every page is exact and its handles stand;
                // start the setup nudge once that press has focused the frame.
                await ready(true);
                await canvasReady(true, false);
                const point = await framePoint();
                await b.click(point.start.x, point.start.y);
                await focusedLead();
                await b.key('ArrowRight');
                await b.wait(async () => (await state()).cursor === complete.cursor + 1);
                await ready();
                // A case whose Undo restored an empty span leaves a Source caret, with no format
                // states to read; the Undo below selects the nudge's span, which has them.
                await canvasReady(true, false);
                await b.evaluate(`window.litrynFullPublication=${work === 'page'}`);
                const revision = await holdCanvas(work);
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).revision === revision);
                if (work === 'read') {
                    await releaseCanvasUpdate(true);
                    await ready();
                    await canvasReady(false);
                    await b.wait(() => b.evaluate('!!window.frameFormatHeld'));
                } else await b.wait(() => b.evaluate('!!window.releaseFrameUpdate'));
            };
            // The press, still down, is taken once the object's handle is pressed and drawn where
            // the drag went: its box moved (x) or resized (width) from where it stands at rest.
            let rest = null;
            const box = (resize) =>
                `${lead}?.firstElementChild?.getAttribute(${resize ? "'width'" : "'x'"})`;
            const taken = (resize) =>
                b.wait(() =>
                    b.evaluate(
                        `(()=>{${observeFrame};const g=${lead};return !!g&&!g.hasAttribute('aria-busy')&&g.getAttribute('aria-pressed')==='true'&&${box(resize)}!==${JSON.stringify(rest)}})()`,
                    ),
                );
            // The new page has the press, still down, and has heard nothing of its pointer. Its
            // button comes up outside (off the window where the browser lets the pointer go, as
            // Chrome does; on the shell around the page in Firefox, which drives no pointer off
            // the window), or another press comes first. Either way the drag lands once or not
            // at all, and nothing is left pressed: a press there afterwards moves nothing.
            const carriedEnd = async (end, before, resize, answer) => {
                // Before another press, the reading that follows the new page, that of the objects
                // in text, is held: the change that press ends the drag with waits its turn behind
                // it, as behind any slow reading.
                const reads = end === 'second' ? await holdReads(b, 'text-objects') : null;
                await answer();
                await taken(resize);
                const left = await b.evaluate(box(resize));
                // The drag's own publication, and the press's after it, are held in place, as
                // every case's start is: the new page is the one that took the press.
                await b.evaluate('window.litrynFullPublication=false');
                if (end === 'outside') {
                    // Released off the page: up and left for a move, down and right for a resize,
                    // which a box with no width or height would refuse. Firefox's pointer stays in
                    // the window.
                    const out = b.firefox
                        ? await b.evaluate(
                              `(()=>{const r=document.querySelector(${jsHook('preview.frame')}).getBoundingClientRect(),w=innerWidth,h=innerHeight;if(${resize})return w-r.right>20?{x:(r.right+w)/2,y:r.top+r.height/2}:{x:r.left+r.width/2,y:(r.bottom+h)/2};return r.left>20?{x:r.left/2,y:r.top+r.height/2}:{x:r.left+r.width/2,y:Math.max(2,r.top/2)}})()`,
                          )
                        : resize
                          ? await b.evaluate('({x:innerWidth+40,y:innerHeight+40})')
                          : { x: -40, y: -40 };
                    await b.holdMove(out);
                    await b.release(out);
                }
                // A second press ends the drag where it went: made there, its pointer's move to it
                // (the button still down, in Firefox) is the drag's own.
                const second = end === 'second' ? gesture.end : gesture.start;
                const landed = resize ? resized : moved;
                if (reads) {
                    await b.wait(async () => (await reads.held()) > 0);
                    await b.click(second.x, second.y);
                    // While its change waits, the frame stays where the drag left it and the page
                    // says it is updating; a press on the frame waits for the page that paints the
                    // change, which takes it.
                    assert.equal(
                        await b.evaluate(box(resize)),
                        left,
                        `${stage}: the frame where the drag left it`,
                    );
                    await b.wait(() =>
                        b.evaluate(
                            `document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='true'&&JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).queue.changing===1`,
                        ),
                    );
                    await b.hold(gesture.start);
                    await b.wait(() => b.evaluate(`${lead}.getAttribute('aria-busy')==='true'`));
                    await b.release(gesture.start);
                    await reads.release();
                    await b.wait(async () => (await state()).projection === landed);
                } else await b.click(second.x, second.y);
                await b.wait(() => b.evaluate('publishingPending.size===0'));
                await ready();
                // The drag's change replaced the Source range the format states were read for: a
                // caret is left there, with none to read.
                await canvasReady(true, false);
                const settled = await state();
                const commits = Number(settled.highWater) - Number(before.highWater);
                if (end === 'second') {
                    // The other press ends the drag where it went: landed once, exactly.
                    assert.equal(settled.projection, landed, stage);
                    assert.equal(commits, 1, stage);
                } else assert(commits === 0 || commits === 1, `${stage}: ${commits} commits`);
                await b.click(gesture.start.x, gesture.start.y);
                await b.wait(() => b.evaluate('publishingPending.size===0'));
                await ready();
                assert.equal(
                    (await state()).highWater,
                    settled.highWater,
                    `${stage}: left pressed`,
                );
                assert.equal(await b.evaluate(`${lead}.hasAttribute('aria-busy')`), false, stage);
                await b.evaluate('window.litrynFullPublication=false');
                if (commits) {
                    await undoExact(complete.source, true);
                    await canvasReady(true, false);
                }
                await nothingSaid();
                await b.evaluate('window.litrynFullPublication=false');
                return commits;
            };
            for (const work of ['read', 'publication', 'page'])
                for (const resize of [false, true])
                    for (const end of [
                        ...['released', 'answered', 'escape'],
                        ...(work === 'page' ? ['outside', 'second'] : []),
                    ]) {
                        stage = `canvas-drag-held-${work}-${resize ? 'resize' : 'move'}-${end}`;
                        await nudgeUndone(work);
                        const before = await state();
                        const answer = async () => {
                            await b.evaluate(
                                work === 'read' ? 'releaseFrameFormat()' : 'releaseFrameUpdate()',
                            );
                            await b.wait(() => b.evaluate('publishingPending.size===0'));
                            await ready();
                        };
                        gesture = await framePoint(resize);
                        rest = await b.evaluate(box(resize));
                        await b.hold(gesture.start);
                        await b.holdMove(gesture.end);
                        const waited = await b.evaluate(`${lead}.getAttribute('aria-busy')`);
                        if (work !== 'read') assert.equal(waited, 'true', stage);
                        if (end === 'outside' || end === 'second') {
                            const commits = await carriedEnd(end, before, resize, answer);
                            console.log(
                                JSON.stringify({ stage, route, browser: b.version, commits }),
                            );
                            continue;
                        }
                        if (end === 'answered') {
                            await answer();
                            await taken(resize);
                            assert.equal((await state()).source, before.source, stage);
                            await b.release(gesture.end);
                        } else {
                            if (end === 'escape') await b.key('Escape');
                            await b.release(gesture.end);
                            assert.equal((await state()).source, before.source, stage);
                            assert.equal((await state()).highWater, before.highWater, stage);
                            await answer();
                        }
                        if (end === 'escape') {
                            await canvasReady();
                            assert.equal(
                                await b.evaluate(`${lead}.hasAttribute('aria-busy')`),
                                false,
                                stage,
                            );
                            assert.equal((await state()).source, before.source, stage);
                            assert.equal((await state()).highWater, before.highWater, stage);
                        } else {
                            const expected = resize ? resized : moved;
                            await b.wait(async () => (await state()).projection === expected);
                            await ready();
                            assert.equal((await state()).cursor, complete.cursor + 1, stage);
                            // The Undo's publication is held in place, as every case's start is.
                            await b.evaluate('window.litrynFullPublication=false');
                            await undoExact(complete.source, true);
                            await canvasReady();
                        }
                        await nothingSaid();
                        await b.evaluate('window.litrynFullPublication=false');
                        console.log(
                            JSON.stringify({ stage, route, browser: b.version, waited: !!waited }),
                        );
                    }
            stage = 'canvas-frame-keyboard';
            gesture = await framePoint();
            await b.click(gesture.start.x, gesture.start.y);
            await holdCanvas();
            await b.key('ArrowRight');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(
                        'x: 1in, y: 1in, width: 3in',
                        'x: 1.02in, y: 1in, width: 3in',
                    ),
            );
            await releaseCanvasUpdate();
            await ready();
            await canvasReady();
            // Fresh frame controls preserve focused keyboard intent across adoption.
            await b.key('ArrowRight');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(
                        'x: 1in, y: 1in, width: 3in',
                        'x: 1.04in, y: 1in, width: 3in',
                    ),
            );
            await ready();
            // Arrows pressed while the render of the change before them is held are neither lost
            // nor refused: they add up, and the handle that render draws makes them as one change,
            // its steps rounded once: 1.06in and two sixty-fourths make 1.09in, where two changes
            // would make 1.10in and one 1.08in (EDITOR_APP "Arrows that meet pending work"). That
            // render is shown in a page frame of its own, which takes the keyboard with no caret
            // for lead's handle drawn on it.
            stage = 'canvas-frame-keyboard-held';
            const placed = (x) =>
                composedSource.replace('x: 1in, y: 1in, width: 3in', `x: ${x}, y: 1in, width: 3in`);
            await b.evaluate('window.litrynFullPublication=true');
            await holdCanvas('page');
            await b.key('ArrowRight');
            await b.wait(async () => (await state()).projection === placed('1.06in'));
            await b.wait(() => b.evaluate('!!window.releaseFrameUpdate'));
            await b.key('ArrowRight');
            await b.key('ArrowRight');
            assert.equal((await state()).projection, placed('1.06in'), stage);
            await nothingSaid();
            await b.evaluate('releaseFrameUpdate()');
            await b.wait(async () => (await state()).projection === placed('1.09in'));
            await ready();
            await canvasReady();
            assert.ok(
                await b.evaluate(
                    `(()=>{const g=${lead};return g.ownerDocument.activeElement===g&&document.activeElement===g.ownerDocument.defaultView.frameElement})()`,
                ),
                `${stage}: the new page frame and lead's handle on it have the keyboard`,
            );
            await nothingSaid();
            await b.evaluate('window.litrynFullPublication=false');
            // One Undo step each.
            for (const x of ['1.06in', '1.04in']) {
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).projection === placed(x));
                await ready();
            }
            stage = 'canvas-frame-keyboard';
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).cursor === complete.cursor + 1);
            await ready();
            await undoExact(complete.source, true);
            await canvasReady();
            gesture = await framePoint();
            await b.click(gesture.start.x, gesture.start.y);
            // The quiet completion of the page the resize leaves pending waits for the press below.
            await b.evaluate('window.litrynCompletionHeld=true');
            await b.key('ArrowRight', ['Alt', 'Shift']);
            const wideLead = composedSource.replace(
                'width: 3in, height: 1in',
                'width: 3.13in, height: 1in',
            );
            await b.wait(async () => (await state()).projection === wideLead);
            await ready();
            // A press on a frame while that completion is installed, its graph still read, waits
            // for the installation that reads it, which takes it; the handles stand through the
            // completion, the keyboard's with it, in a document trusted or not (EDITOR_APP
            // "Handles drawn again"). Here the completion repaints the page it made exact in place.
            const pressThroughCompletion = async (resized) => {
                await canvasReady(true, false);
                await focusedLead();
                const frameDoc = `document.querySelector(${jsHook('preview.frame')}).contentDocument`;
                const pending = `${frameDoc}.defaultView.litrynPreview.pendingPages()`;
                assert.ok(
                    await b.evaluate(`!!${pending}`),
                    `${stage}: the resize leaves a page pending`,
                );
                const captionPress = await framePoint(false, 'caption-box');
                await b.evaluate(`(()=>{window.leadHeld=${lead};})()`);
                // The completion's own read of the graph is made as its render answers, before its
                // pages are installed: held, it waits while those pages, made exact, are installed.
                const completionReads = await holdReads(b, 'publishing-state');
                await b.evaluate('delete window.litrynCompletionHeld');
                await b.wait(async () => (await completionReads.held()) > 0);
                await b.wait(() => b.evaluate(`!${pending}`));
                assert.ok(
                    await b.evaluate(
                        `${lead}===leadHeld&&leadHeld.ownerDocument.activeElement===leadHeld`,
                    ),
                    `${stage}: lead keeps its handle and the keyboard`,
                );
                await b.click(captionPress.start.x, captionPress.start.y);
                const captionHandle = `${frameDoc}.querySelector('[data-publishing-frame="caption-box"]')`;
                assert.equal(
                    await b.evaluate(`${captionHandle}?.getAttribute('aria-busy')`),
                    'true',
                    `${stage}: the press waits on the caption's frame`,
                );
                await completionReads.release();
                await b.wait(() =>
                    b.evaluate(
                        `(()=>{const g=${captionHandle};return !!g&&!g.hasAttribute('aria-busy')&&g.getAttribute('aria-pressed')==='true'&&g.ownerDocument.activeElement===g})()`,
                    ),
                );
                await nothingSaid();
                assert.equal(
                    (await state()).projection,
                    resized,
                    `${stage}: the press moved nothing`,
                );
                await ready(true);
            };
            stage = 'canvas-frame-press-completion';
            await pressThroughCompletion(wideLead);
            await undoExact(complete.source);
            await click(hook('tool.text'));
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll("[data-publishing-frame]").length`,
                ),
                0,
            );
            // The same in a copy of the document whose scripts wait for Trust: it composes, each
            // script a stand-in, and its handles stand through a refresh as a trusted one's do.
            stage = 'canvas-frame-press-completion-untrusted';
            const untrustedFile = path.join(directory, 'publishing-untrusted.litryn');
            await fs.writeFile(untrustedFile, composedSource);
            await b.files(hook('file.open-input'), [untrustedFile]);
            await b.wait(async () => (await state()).projection === composedSource);
            assert.equal((await state()).authorized, false, `${stage}: its scripts wait for Trust`);
            await click(hook('tool.select'));
            // The completion lands after the press on lead, at the revision of the caret the
            // document opened with, which it restores: lead's handle keeps the keyboard.
            await b.evaluate('window.litrynCompletionHeld=true');
            await canvasReady(true, false);
            gesture = await framePoint();
            await b.click(gesture.start.x, gesture.start.y);
            await focusedLead();
            const untrustedPage = `document.querySelector(${jsHook('preview.frame')}).contentDocument`;
            const pagesOpened = `${untrustedPage}.defaultView.litrynPreview.pendingPages()`;
            assert.ok(await b.evaluate(`!!${pagesOpened}`), `${stage}: a page is pending`);
            await b.evaluate('delete window.litrynCompletionHeld');
            await b.wait(() => b.evaluate(`!${pagesOpened}`));
            await ready();
            await focusedLead();
            await b.evaluate('window.litrynCompletionHeld=true');
            await b.key('ArrowRight', ['Alt', 'Shift']);
            await b.wait(async () => (await state()).projection === wideLead);
            await ready();
            await pressThroughCompletion(wideLead);
            stage = 'blank-template';
            const blankFile = path.resolve('examples/publishing-blank.litryn'),
                blankSource = await fs.readFile(blankFile, 'utf8');
            await b.files(hook('file.open-input'), [blankFile]);
            await b.wait(async () => (await state()).projection === blankSource);
            assert.equal((await state()).trusted, false);
            assert.equal((await state()).steps, 0);
            // A script-free document is already authorized, with no Trust control to offer.
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await openProperties();
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('story.choice')}).value==="story"`),
            );
            await click(hook('story.show'));
            await closeSurface();
            await ready();
            const blank = await state();
            // Not a wait for the current page: its caret, after ready().
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),p=f.contentWindow.litrynPreview,c=f.contentDocument.querySelector('[data-native-edit="caret"]');return p.isActive()&&p.selectionState().nativeSelection&&p.commandSelection(p.publication)&&c?.getBoundingClientRect().height>0;})()`,
                ),
            );
            const blankPoint = await b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296;if(n(120)!==1)throw Error('Expected one native blank cell');const at=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,left=q(at+48),right=q(at+64),top=q(at+56),bottom=q(at+72),svg=w.document.querySelectorAll('svg.page')[n(at+8)],p=new w.DOMPoint(left+(right-left)/4,(top+bottom)/2).matrixTransform(svg.getScreenCTM()),fr=f.getBoundingClientRect(),caret=w.document.querySelector('[data-native-edit="caret"]').getBoundingClientRect();return{x:fr.x+p.x,y:fr.y+p.y,native:{left,right,top,bottom},caret:{x:caret.x,y:caret.y,width:caret.width,height:caret.height}};})()`,
            );
            console.log(JSON.stringify({ stage: 'blank-native-point', point: blankPoint }));
            stage = 'blank-native-pointer';
            await b.click(blankPoint.x, blankPoint.y);
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await b.type('Fresh');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    blankSource.replace(String.raw`{\blankline}`, '{Fresh}'),
            );
            await ready();
            // Chrome inserts one text payload; Firefox sends five real key events. The
            // native input owner may batch those events while a publication is pending.
            // Every acknowledged batch must remain reversible, with no hidden edit.
            stage = 'blank-history';
            const typed = await state();
            assert(typed.cursor > 0 && typed.cursor <= 5);
            assert.equal(typed.steps, typed.cursor);
            for (let cursor = typed.cursor; cursor > 0; cursor--) {
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).cursor === cursor - 1);
                await ready();
                const undone = await state();
                assert.equal(undone.steps, typed.steps);
                if (cursor === 1) assert.equal(undone.source, blank.source);
                else
                    assert(
                        ['F', 'Fr', 'Fre', 'Fres'].some(
                            (prefix) =>
                                undone.projection ===
                                blankSource.replace(String.raw`{\blankline}`, `{${prefix}}`),
                        ),
                    );
            }
            assert.equal((await state()).cursor, 0);
            stage = 'paragraph-scopes';
            stage = 'export-with-problems';
            {
                // A document with problems composes with each standing in: a call to no command
                // as its bytes, a style's unknown option left out. Export asks once: Show
                // problems, the default, opens them; Export anyway writes the PDF as it composes.
                const problemFile = path.join(directory, 'Problem.litryn');
                await fs.writeFile(
                    problemFile,
                    (await fs.readFile('examples/publishing-paragraphs.litryn', 'utf8'))
                        .replace('Styled paragraph.', '\\nosuch{Styled} paragraph.')
                        .replace(
                            '\\style(body, leading: 16pt)',
                            '\\style(body, leading:16pt,colr:red)',
                        ),
                );
                await b.files(hook('file.open-input'), [problemFile]);
                await b.wait(async () => (await state()).name === 'Problem.litryn');
                if (!(await state()).authorized) await click(hook('scripts.trust'));
                await b.wait(async () => (await state()).authorized);
                await ready();
                assert((await state()).problems.some((problem) => problem.code === 2005));
                const option = (await state()).projection.indexOf('colr:red');
                assert(
                    (await state()).problems.some(
                        (problem) =>
                            problem.code === 3018 &&
                            problem.from <= option &&
                            problem.to >= option + 8,
                    ),
                    JSON.stringify((await state()).problems),
                );
                const asks = () =>
                    b.evaluate(
                        `(()=>{const q=h=>document.querySelector(h);return !q(${jsHook('export.problems')}).hidden&&q(${jsHook('export.problems')}).textContent.includes('This document has 2 problems.')&&document.activeElement===q(${jsHook('export.show-problems')});})()`,
                    );
                await openExport();
                await click(hook('export.pdf-proof'));
                await b.wait(asks);
                // Closing cancels the proposed export, even when the same file is reopened.
                await click(hook('export.close'));
                await openExport();
                await b.wait(() =>
                    b.evaluate(`document.querySelector(${jsHook('export.dialog')}).open`),
                );
                assert(
                    await b.evaluate(`document.querySelector(${jsHook('export.problems')}).hidden`),
                );
                await click(hook('export.pdf-proof'));
                await b.wait(asks);
                await click(hook('export.show-problems'));
                await b.wait(() =>
                    b.evaluate(
                        `!document.querySelector(${jsHook('export.dialog')}).open&&document.body.dataset.workspace==='review'`,
                    ),
                );
                // The question lists the problem; its Show in Source closes Export and selects
                // the problem's bytes.
                const pane = () =>
                    b.evaluate(
                        `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane`,
                    );
                const paneBefore = await pane();
                await openExport();
                await click(hook('export.pdf-proof'));
                await b.wait(asks);
                const listed = await b.evaluate(
                    `[...document.querySelectorAll(${jsHook('export.problem-list', ' li')})].map((e)=>e.textContent)`,
                );
                const unknown = listed.findIndex((said) =>
                    said.startsWith('No command has this name'),
                );
                assert(
                    listed.length === 2 &&
                        unknown >= 0 &&
                        listed[1 - unknown].startsWith('This command has no option of this name'),
                    JSON.stringify(listed),
                );
                await click(
                    `${hook('export.problem-list')} li:nth-child(${unknown + 1}) ${hook('export.problem-show')}`,
                );
                const from = (await state()).projection.indexOf('\\nosuch');
                await b.wait(() =>
                    b.evaluate(
                        `(()=>{const m=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return !document.querySelector(${jsHook('export.dialog')}).open&&m.from===${from}&&m.to===${from + '\\nosuch{Styled}'.length};})()`,
                    ),
                );
                // Source opened for it; the page's layout is restored for the steps after.
                if (paneBefore !== (await pane())) {
                    await click(hook('view.source-pane'));
                    await b.wait(async () => (await pane()) === paneBefore);
                }
                await openExport();
                await click(hook('export.pdf-proof'));
                await b.wait(asks);
                await click(hook('export.anyway'));
                const destination = path.join(b.downloadDir, 'Problem.pdf');
                await b.wait(async () => {
                    try {
                        return (await fs.stat(destination)).size > 8;
                    } catch {
                        return false;
                    }
                });
                assert.equal(
                    (await fs.readFile(destination)).subarray(0, 8).toString(),
                    '%PDF-1.7',
                );
                assert(
                    await b.evaluate(`document.querySelector(${jsHook('export.problems')}).hidden`),
                );
                await closeSurface();
                await fs.rm(problemFile);
            }
            const paragraphFile = path.resolve('examples/publishing-paragraphs.litryn'),
                paragraphSource = await fs.readFile(paragraphFile, 'utf8');
            await b.files(hook('file.open-input'), [paragraphFile]);
            await b.wait(async () => (await state()).projection === paragraphSource);
            assert.equal((await state()).trusted, false);
            assert.equal((await state()).steps, 0);
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready(true);
            const paragraphOriginal = await state();
            stage = 'current-proof';
            await openExport();
            await click(hook('export.preflight'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.result')}).textContent.includes("0 blocking stories")`,
                ),
            );
            const stem = paragraphOriginal.name.replace(/\.litryn$/, '');
            for (const [control, name, prefix] of [
                [hook('export.pdf-proof'), stem + '.pdf', '%PDF-1.7'],
                [hook('export.svg-page'), stem + '-1.svg', '<svg xml'],
            ]) {
                await click(control);
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('export.result')}).textContent.includes("Exported ")&&!document.querySelector(${jsHook('export.controls')}).disabled`,
                    ),
                );
                const destination = path.join(b.downloadDir, name);
                await b.wait(async () => {
                    try {
                        return (await fs.stat(destination)).size > 8;
                    } catch {
                        return false;
                    }
                });
                assert.equal((await fs.readFile(destination)).subarray(0, 8).toString(), prefix);
                assert.equal(
                    await b.evaluate(
                        `document.querySelector(${jsHook('export.error')}).textContent`,
                    ),
                    '',
                );
            }
            const afterProof = await state();
            for (const key of [
                'source',
                'revision',
                'highWater',
                'steps',
                'cursor',
                'saved',
                'exported',
            ])
                assert.deepEqual(
                    afterProof[key],
                    paragraphOriginal[key],
                    'proof query preserves ' + key,
                );
            assert.equal(
                afterProof.artifact.publication,
                paragraphOriginal.artifact.publication,
                'proof never recomposes',
            );
            await closeSurface();
            await ready();
            stage = 'paragraph-scopes';

            // The first paragraph opens its frame: its line stands by its ascent, without the
            // extra leading above it (LANGUAGE "Frame alignment"), so its cell is shorter than its
            // leading; the later ones are their leading high.
            const paragraphHeights = () =>
                b.evaluate(
                    `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;return [0,15,32].map(position=>{for(let i=0;i<n(120);i++){const at=base+i*96;if(!(n(at+80)&2)&&n(at+32)===position)return String(v.getBigInt64(at+72,true)-v.getBigInt64(at+56,true));}throw Error('Missing scoped paragraph cell '+position);});})()`,
                );
            assert.deepEqual(await paragraphHeights(), ['881018932', '1550960412', '954437177']);
            await b.evaluate(
                `(()=>{window.proofInputEvents=[];const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument;for(const type of ['pointerdown','pointerup','keydown','keyup','beforeinput','input','focusin','focusout'])d.addEventListener(type,e=>{if(proofInputEvents.length<32)proofInputEvents.push({type,key:e.key,inputType:e.inputType,data:e.data,trusted:e.isTrusted,x:e.clientX,y:e.clientY,target:e.target.id,active:d.activeElement?.id,focused:d.hasFocus()});},true);})()`,
            );
            // Downloads may leave the editor tab in the background. Returning to the tab
            // is an explicit user action, not a DOM focus/event shim or an engine retry.
            console.log(
                JSON.stringify({
                    stage: 'proof-download-focus',
                    route,
                    focused: await b.evaluate('document.hasFocus()'),
                    contexts: b.firefox
                        ? await b.call('browsingContext.getTree').then((r) =>
                              r.contexts.map((c) => ({
                                  context: c.context,
                                  url: new URL(c.url).protocol,
                                  children: c.children?.length,
                              })),
                          )
                        : null,
                }),
            );
            await b.activate();
            assert.equal(
                await b.evaluate('document.hasFocus()'),
                true,
                'editor tab must own real focus after returning from downloads',
            );
            const paragraphPoint = await captionEdge(15, false);
            const inputState = () =>
                b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument,r=f.getBoundingClientRect(),x=${paragraphPoint.x},y=${paragraphPoint.y};return{point:{x,y},outer:document.elementFromPoint(x,y)?.id,inner:d.elementFromPoint(x-r.x,y-r.y)?.outerHTML?.slice(0,200),outerActive:document.activeElement?.id,outerFocused:document.hasFocus(),innerActive:d.activeElement?.id,innerFocused:d.hasFocus(),preview:f.contentWindow.litrynPreview.observe(),events:proofInputEvents};})()`,
                );
            console.log(
                JSON.stringify({
                    stage: 'proof-following-input-before',
                    route,
                    input: await inputState(),
                }),
            );
            await b.click(paragraphPoint.x, paragraphPoint.y);
            console.log(
                JSON.stringify({
                    stage: 'proof-following-input-click',
                    route,
                    input: await inputState(),
                }),
            );
            await b.type('Z');
            console.log(
                JSON.stringify({
                    stage: 'proof-following-input-key',
                    route,
                    input: await inputState(),
                }),
            );
            await b.wait(
                async () =>
                    (await state()).projection ===
                    paragraphSource.replace('Styled paragraph.', 'ZStyled paragraph.'),
            );
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.deepEqual(await paragraphHeights(), ['881018932', '1550960412', '954437177']);

            stage = 'native-paragraph-style';
            {
                const a = await captionEdge(0, false),
                    z = await captionEdge(15, true);
                await b.drag(a, z);
            }
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false`,
                ),
            );
            await applyStyle(b, 'caption', 'paragraph');
            const paragraphApplied = paragraphSource.replace(
                'Body paragraph.\n',
                '\\block(caption){Body paragraph.}\n',
            );
            await b.wait(async () => (await state()).projection === paragraphApplied);
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            assert.deepEqual(await paragraphHeights(), ['1314739541', '1550960412', '954437177']);
            // The Undo's reading of the formats where it leaves the selection is held: the drag
            // after it is pressed while that reading runs, and the page carries the press.
            await b.evaluate(
                `window.holdFrameFormatRevision=${JSON.stringify(String(BigInt((await state()).revision) + 1n))}`,
            );
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.deepEqual(await paragraphHeights(), ['881018932', '1550960412', '954437177']);
            stage = 'replace-paragraph-style';
            const paragraphBeforeReplace = await state();
            await b.wait(() => b.evaluate('!!window.frameFormatHeld'));
            // The readings of the selection the carried press makes are held in their turn.
            const shownSelection = `JSON.stringify(document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection)`;
            const undone = await b.evaluate(shownSelection);
            const reads = await holdReads(
                b,
                'format-state',
                `${shownSelection}!==${JSON.stringify(undone)}`,
            );
            {
                const a = await captionEdge(15, false),
                    z = await captionEdge(32, true);
                await b.drag(a, z);
            }
            await b.evaluate('releaseFrameFormat()');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false`,
                ),
            );
            await b.wait(async () => (await reads.held()) > 0);
            // With nothing typed after it, the press was all the page carried: a press on a
            // style's row is the panel's at once, and the style waits its turn behind the reading.
            const row = await styleRow(b, 'caption');
            await b.clickElement(row);
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('properties.action-error')}).textContent`,
                ),
                '',
                `${stage}: the row takes the press while the selection is read`,
            );
            // The list has the keyboard, the row chosen in it (an option is never focused itself):
            // what Shift+F10 opens the row's menu from.
            assert.equal(
                await b.evaluate(
                    `(()=>{const e=document.activeElement;return e?.matches(${jsHook('styles.dock')})?document.querySelector(${JSON.stringify(row)}).getAttribute('aria-selected'):e?.dataset.test??e?.tagName})()`,
                ),
                'true',
                `${stage}: the row chosen in the list that has the keyboard`,
            );
            await reads.release();
            await b.key('F10', ['Shift']);
            await b.clickElement(hook('style.apply-paragraph'));
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return publishingRequests.some(r=>r.phase==='complete'&&r.body?.kind==='paragraph-style'&&r.body?.style==='caption'&&r.body?.revision===${JSON.stringify(paragraphBeforeReplace.revision)})&&!d.queue.busy&&d.queue.pendingCommands===0;})()`,
                ),
            );
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('properties.action-error')}).textContent`,
                ),
                '',
            );
            assert.equal((await state()).projection, paragraphSource);
            assert.equal((await state()).cursor, paragraphOriginal.cursor);
            await ready();
            {
                const a = await captionEdge(15, false),
                    z = await captionEdge(32, true);
                await b.drag(a, z);
            }
            await queriesQuiet(b);
            await applyStyle(b, 'body', 'paragraph');
            const paragraphReplaced = paragraphSource.replace(
                String.raw`\block(caption){Styled paragraph.}`,
                String.raw`\block(body){Styled paragraph.}`,
            );
            await b.wait(async () => (await state()).projection === paragraphReplaced);
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            assert.deepEqual(await paragraphHeights(), ['881018932', '954437177', '954437177']);
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.deepEqual(await paragraphHeights(), ['881018932', '1550960412', '954437177']);
            assert.deepEqual(b.errors, []);
            stage = 'edit-paragraph-declaration';
            await openEditStyle(b, 'caption');
            await setStyleField(b, 'leading', '32pt');
            const declarationSource = paragraphSource.replace('leading: 26pt', 'leading: 32pt');
            await b.wait(async () => (await state()).projection === declarationSource);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            assert.deepEqual(await paragraphHeights(), ['881018932', '1908874354', '954437177']);
            const declared = await state();
            // The same length typed again, as source writes it, changes nothing and makes no
            // history step.
            await openEditStyle(b, 'caption');
            await setStyleField(b, 'leading', '32pt');
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return !publishingPending.size&&!d.queue.busy&&d.queue.pendingCommands===0;})()`,
                ),
            );
            assert.equal((await state()).revision, declared.revision);
            assert.equal((await state()).cursor, declared.cursor);
            await resetStyleField(b, 'leading');
            const inheritedSource = paragraphSource.replace('leading: 26pt, ', '');
            await b.wait(async () => (await state()).projection === inheritedSource);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 2);
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === declared.source);
            await ready();
            assert.deepEqual(await paragraphHeights(), ['881018932', '1908874354', '954437177']);
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.deepEqual(await paragraphHeights(), ['881018932', '1550960412', '954437177']);
            stage = 'edit-text-declaration';
            const scopedWidth = () =>
                b.evaluate(
                    `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(!(n(at+80)&2)&&n(at+32)===15)return String(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true));}throw Error('Missing caption glyph width');})()`,
                );
            const originalWidth = await scopedWidth();
            await openEditStyle(b, 'caption');
            await setStyleField(b, 'font-size', '24pt');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    paragraphSource.replace('font-size: 18pt', 'font-size: 24pt'),
            );
            await closeSurface();
            await ready();
            assert(BigInt(await scopedWidth()) > BigInt(originalWidth));
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.equal(await scopedWidth(), originalWidth);
            stage = 'text-declaration-resource-repair';
            await openEditStyle(b, 'caption');
            await setStyleField(b, 'font-family', 'Unavailable Litryn font');
            const missingFont = paragraphSource.replace(
                '\\style(caption, for: \\caption, ',
                '\\style(caption, for: \\caption, font-family: "Unavailable Litryn font", ',
            );
            await b.wait(async () => {
                const s = await state();
                return s.projection === missingFont && s.renderStatus !== 0;
            });
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            // Not a wait for the current page: the retired page.
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow?.litrynPreview?.isActive()??false`,
                ),
                false,
            );
            await setStyleField(b, 'font-family', 'Tinos');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    paragraphSource.replace(
                        '\\style(caption, for: \\caption, ',
                        '\\style(caption, for: \\caption, font-family: "Tinos", ',
                    ),
            );
            await closeSurface();
            await ready();
            assert.equal(await scopedWidth(), originalWidth);
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 2);
            await click(hook('edit.undo'));
            await b.wait(async () => {
                const s = await state();
                return s.projection === missingFont && s.renderStatus !== 0;
            });
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.equal(await scopedWidth(), originalWidth);

            stage = 'edit-composition-declaration';
            await openEditStyle(b, 'body');
            await setStyleField(b, 'word-spacing.max', '120');
            const compositionSource = paragraphSource.replace(
                '\\style(body, ',
                '\\style(body, word-spacing: (max: 120%), ',
            );
            await b.wait(async () => (await state()).projection === compositionSource);
            await closeSurface();
            await ready();
            const compositionDeclared = await state();
            assert.equal(compositionDeclared.cursor, paragraphOriginal.cursor + 1);
            // The same value, shown as 120 and typed as 120%, changes nothing and makes no
            // history step.
            await openEditStyle(b, 'body');
            await setStyleField(b, 'word-spacing.max', '120%');
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return publishingRequests.some(r=>r.phase==='complete'&&r.body?.kind==='style-composition'&&r.body?.revision===${JSON.stringify(compositionDeclared.revision)})&&!d.queue.busy&&d.queue.pendingCommands===0;})()`,
                ),
            );
            assert.equal((await state()).revision, compositionDeclared.revision);
            assert.equal((await state()).cursor, compositionDeclared.cursor);
            await resetStyleField(b, 'word-spacing.max');
            await b.wait(async () => (await state()).projection === paragraphSource);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 2);
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === compositionDeclared.source);
            await ready();
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.deepEqual(b.errors, []);

            stage = 'paragraph-break-declaration';
            const paragraphCells = async () => {
                await ready(true);
                return b.evaluate(
                    `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;return [0,15,32].map(position=>{for(let i=0;i<n(120);i++){const at=base+i*96;if(!(n(at+80)&2)&&n(at+32)===position)return{page:n(at+8),left:String(v.getBigInt64(at+48,true)),top:String(v.getBigInt64(at+56,true))};}throw Error('Missing current paragraph cell '+position);});})()`,
                );
            };
            const originalCells = await paragraphCells();
            for (const [value, page, left, minimumTop] of [
                ['column', 0, 4, 1],
                ['frame', 0, 1, 4],
                ['page', 1, 1, 1],
            ]) {
                stage = `paragraph-break-${value}`;
                await openEditStyle(b, 'caption');
                await setStyleField(b, 'break-before', value);
                const broken = paragraphSource.replace(
                    '\\style(caption, for: \\caption, ',
                    `\\style(caption, for: \\caption, break-before: ${value}, `,
                );
                await b.wait(async () => (await state()).projection === broken);
                await closeSurface();
                await ready();
                const changed = await state(),
                    cells = await paragraphCells();
                assert.equal(changed.cursor, paragraphOriginal.cursor + 1);
                assert.deepEqual(cells[0], originalCells[0]);
                assert.equal(cells[1].page, page);
                assert.equal(cells[1].left, String(BigInt(left) * 4294967296n));
                // LANGUAGE §7: space-before is dropped at a column's or frame's top and kept
                // after an explicit page break.
                if (value === 'page')
                    assert(
                        BigInt(cells[1].top) > BigInt(minimumTop) * 4294967296n &&
                            BigInt(cells[1].top) < BigInt(minimumTop + 1) * 4294967296n,
                    );
                else assert.equal(cells[1].top, String(BigInt(minimumTop) * 4294967296n));
                assert.equal(cells[2].page, page);
                assert.equal(cells[2].left, cells[1].left);
                assert(BigInt(cells[2].top) > BigInt(cells[1].top));
                const beforeScroll = await captionEdge(15, false);
                const viewport = await b.evaluate(
                    `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,r=f.getBoundingClientRect(),y=${JSON.stringify(beforeScroll.y)}-r.y;const before={pointY:y,height:w.innerHeight,scrollY:w.scrollY};w.scrollBy({top:y-w.innerHeight/2,behavior:'instant'});await new Promise(resolve=>w.requestAnimationFrame(()=>resolve()));return before;})()`,
                );
                const point = await captionEdge(15, false);
                const hit = await b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,r=f.getBoundingClientRect(),x=${JSON.stringify(point.x)},y=${JSON.stringify(point.y)},target=w.document.elementFromPoint(x-r.x,y-r.y);return{outer:document.elementFromPoint(x,y)===f,inside:x>=r.x&&x<r.right&&y>=r.y&&y<r.bottom,page:[...w.document.querySelectorAll('svg.page')].indexOf(target?.closest('svg.page')),target:target?.tagName};})()`,
                );
                console.log(JSON.stringify({ stage, viewport, point, hit }));
                assert(
                    hit.outer && hit.inside && hit.page === page,
                    'Current native cell must be visible and hit-testable before input',
                );
                await b.click(point.x, point.y);
                await b.type('Z');
                await b.wait(
                    async () =>
                        (await state()).projection ===
                        broken.replace('Styled paragraph.', 'ZStyled paragraph.'),
                );
                await ready();
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).source === changed.source);
                await ready();
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).source === paragraphOriginal.source);
                await ready();
                assert.deepEqual(await paragraphCells(), originalCells);
            }
            stage = 'paragraph-keeps-open';
            const keepFile = path.resolve('examples/publishing-keeps.litryn'),
                keepSource = await fs.readFile(keepFile, 'utf8');
            await b.files(hook('file.open-input'), [keepFile]);
            await b.wait(async () => (await state()).projection === keepSource);
            assert.equal((await state()).trusted, false);
            assert.equal((await state()).steps, 0);
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            const keepOriginal = await state();
            // The cell of the kept paragraph's first character: the split story's follows its
            // one-line lead, `Lead.` (0-4), at 5; the chain story's starts it.
            let kept = 0;
            const firstNativeCell = () =>
                b.evaluate(
                    `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(!(n(at+80)&2)&&n(at+32)===${kept})return {page:n(at+8),left:String(v.getBigInt64(at+48,true)),top:String(v.getBigInt64(at+56,true))};}throw Error('Missing current first cell');})()`,
                );
            // Two lines before a split: the first frame holds the lead and one line of the split
            // paragraph, so the paragraph moves on. A rule the frame could not hold (eight lines
            // in a frame of two) would stand aside (LANGUAGE §6).
            for (const [field, story, storyIndex, value, y] of [
                ['orphans', 'split', 0, 2, 2],
                ['widows', 'split', 0, 8, 2],
                ['keep-with-next', 'chain', 1, 1, 6],
            ]) {
                stage = `paragraph-keep-${field}`;
                kept = story === 'split' ? 5 : 0;
                await openProperties();
                await choose(hook('story.choice'), storyIndex, story);
                await click(hook('story.show'));
                await closeSurface();
                await ready();
                const originalCell = await firstNativeCell();
                assert.equal(originalCell.left, '4294967296');
                await openEditStyle(b, 'body');
                await setStyleField(b, field, String(value));
                // The example writes orphans and widows as 0 and leaves keep-with-next at its
                // default, 0: a value is changed where written, else written first in the style.
                const written = keepSource.includes(`${field}: 0`);
                const changedSource = written
                    ? keepSource.replace(`${field}: 0`, `${field}: ${value}`)
                    : keepSource.replace('\\style(body, ', `\\style(body, ${field}: ${value}, `);
                await b.wait(async () => (await state()).projection === changedSource);
                await closeSurface();
                await ready();
                const changed = await state(),
                    cell = await firstNativeCell();
                assert.equal(changed.cursor, keepOriginal.cursor + 1);
                assert.equal(cell.page, 0);
                assert.equal(cell.left, '8589934592');
                assert.equal(cell.top, String(BigInt(y) * 4294967296n));
                const beforeScroll = await captionEdge(kept, false);
                await b.evaluate(
                    `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,r=f.getBoundingClientRect();w.scrollBy({top:${JSON.stringify(beforeScroll.y)}-r.y-w.innerHeight/2,behavior:'instant'});await new Promise(resolve=>w.requestAnimationFrame(resolve));})()`,
                );
                const point = await captionEdge(kept, false);
                assert(
                    await b.evaluate(
                        `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),r=f.getBoundingClientRect(),x=${JSON.stringify(point.x)},y=${JSON.stringify(point.y)};return document.elementFromPoint(x,y)===f&&!!f.contentWindow.document.elementFromPoint(x-r.x,y-r.y)?.closest('svg.page');})()`,
                    ),
                    'Moved native cell is visible before real input',
                );
                // The story's text starts in \block(body, composer:…){…}.
                const typed = changedSource.replace(
                    story === 'split' ? 'line){One' : 'paragraph){A',
                    story === 'split' ? 'line){ZOne' : 'paragraph){ZA',
                );
                assert.notEqual(typed, changedSource);
                await b.click(point.x, point.y);
                await b.type('Z');
                await b.wait(async () => (await state()).projection === typed);
                await ready();
                assert.equal((await state()).cursor, keepOriginal.cursor + 2);
                assert(
                    await b.evaluate(
                        `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                    ),
                );
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).source === changed.source);
                await ready();
                await openEditStyle(b, 'body');
                await resetStyleField(b, field);
                const inherited = !written
                    ? keepSource
                    : keepSource.includes(`${field}: 0, `)
                      ? keepSource.replace(`${field}: 0, `, '')
                      : keepSource.replace(`, ${field}: 0`, '');
                await b.wait(async () => (await state()).projection === inherited);
                await closeSurface();
                await ready();
                // Unwritten, orphans are 2 (LANGUAGE §6): the paragraph stays moved.
                assert.deepEqual(
                    await firstNativeCell(),
                    field === 'orphans' ? cell : originalCell,
                );
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).source === changed.source);
                await ready();
                assert.deepEqual(await firstNativeCell(), cell);
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).source === keepOriginal.source);
                await ready();
                assert.deepEqual(await firstNativeCell(), originalCell);
            }

            stage = 'decorations-open';
            const parentFile = path.resolve('examples/decorations.litryn'),
                parentSource = await fs.readFile(parentFile, 'utf8');
            await b.files(hook('file.open-input'), [parentFile]);
            await b.wait(async () => (await state()).projection === parentSource);
            assert(!(await state()).trusted);
            assert.equal((await state()).steps, 0);
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            const parentOriginal = await state();
            const parentFacts = () =>
                b.evaluate(
                    `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=await ${snapshotExpression('w')},text=h=>new TextDecoder('utf-8',{fatal:true}).decode(Uint8Array.from(h.match(/../g)??[],x=>parseInt(x,16)));return{pages:w.document.querySelectorAll('svg.page').length,stories:d.stories.map(s=>({id:text(s.id),text:text(s.text),targets:s.targets}))};})()`,
                );
            let facts = await parentFacts();
            assert.equal(facts.pages, 2);
            assert.equal(facts.stories.length, 5);
            assert(facts.stories[0].targets > 0);
            assert(facts.stories.slice(1).every((s) => s.targets === 0));
            assert.equal(
                facts.stories.find((s) => s.id === '@opening/editorial/folio').text,
                'Page 1',
            );
            assert.equal(
                facts.stories.find((s) => s.id === '@continuation/editorial/folio').text,
                'Page 2',
            );
            stage = 'decorations-add';
            // Page › Decorations… on the continuation page: its own list.
            const decorationPages = await choosePage('continuation');
            await movePage(hook('page-menu.decorations'));
            await chooseFromMenu(b, fieldControl('decoration.artwork'), 'band');
            await b.evaluate(
                `window.parentOldReader=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview`,
            );
            await click(hook('decoration.add'));
            const continuationPage =
                '\\page(continuation, width: 8in, height: 10in, decorations: editorial)';
            const banded = parentSource.replace(
                continuationPage,
                '\\page(continuation, width: 8in, height: 10in, decorations: [editorial, band])',
            );
            await b.wait(async () => (await state()).projection === banded);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, parentOriginal.cursor + 1);
            // Not a wait for the current page: the old reader is retired.
            assert(!(await b.evaluate('parentOldReader.isActive()')));
            facts = await parentFacts();
            // The band has no text: the same repeated texts, all read-only.
            assert.equal(facts.stories.length, 5);
            assert(facts.stories.slice(1).every((s) => !s.targets));
            // The page stays chosen: its Decorations show the list as it is now.
            await movePage(hook('page-menu.decorations'));
            const current = (pattern) =>
                b.wait(async () =>
                    pattern.test(
                        await b.evaluate(
                            `document.querySelector(${jsHook('decoration.current')}).textContent`,
                        ),
                    ),
                );
            await current(/editorial, band/);
            stage = 'decorations-remove';
            await click(hook('decoration.remove-last'));
            await b.wait(async () => (await state()).projection === parentSource);
            // Each removal is of the list the source has then.
            await current(/Paints editorial before/);
            await click(hook('decoration.remove-last'));
            const cleared = parentSource.replace(
                continuationPage,
                '\\page(continuation, width: 8in, height: 10in, decorations: [])',
            );
            await b.wait(async () => (await state()).projection === cleared);
            await closeSurface();
            await ready();
            assert.equal((await parentFacts()).stories.length, 3);
            // Three steps, undone in turn: the list again, the band, the original.
            await undoExact(parentOriginal.source);
            await undoExact(Buffer.from(banded).toString('base64'));
            await undoExact(parentOriginal.source);
            stage = 'decorations-page-number-reorder';
            await choosePage('opening');
            await movePage(hook('page-menu.later'));
            // A page moves with the body that orders its objects.
            const p2 = '\\page(continuation, width: 8in, height: 10in, decorations: editorial)',
                p1 = parentSource.slice(
                    parentSource.indexOf('\\page(opening,'),
                    parentSource.indexOf('}\n' + p2) + 1,
                );
            const parentMoved = parentSource
                .replace(p1, 'PAGE_RECORD')
                .replace(p2, p1)
                .replace('PAGE_RECORD', p2);
            await b.wait(async () => (await state()).projection === parentMoved);
            if (decorationPages) await click(hook('pages.toggle'));
            await closeSurface();
            await ready();
            facts = await parentFacts();
            assert.equal(
                facts.stories.find((s) => s.id === '@opening/editorial/folio').text,
                'Page 2',
            );
            assert.equal(
                facts.stories.find((s) => s.id === '@continuation/editorial/folio').text,
                'Page 1',
            );
            assert(facts.stories.slice(1).every((s) => !s.targets));
            stage = 'decorations-article-current-input';
            await ready(true);
            const beforeParentScroll = await captionEdge(0, false);
            await b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,r=f.getBoundingClientRect();w.scrollBy({top:${JSON.stringify(beforeParentScroll.y)}-r.y-w.innerHeight/2,behavior:'instant'});await new Promise(resolve=>w.requestAnimationFrame(resolve));})()`,
            );
            const parentPoint = await captionEdge(0, false);
            // The Text tool places a caret in the frame's text; Select would choose the frame.
            await click(hook('tool.text'));
            assert(
                await b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),r=f.getBoundingClientRect(),x=${JSON.stringify(parentPoint.x)},y=${JSON.stringify(parentPoint.y)};return document.elementFromPoint(x,y)===f&&!!f.contentDocument.elementFromPoint(x-r.x,y-r.y)?.closest('svg.page');})()`,
                ),
            );
            await b.click(parentPoint.x, parentPoint.y);
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    parentMoved.replace('Editable article', 'ZEditable article'),
            );
            await ready();
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await undoExact(Buffer.from(parentMoved).toString('base64'));
            await undoExact(parentOriginal.source);
            assert.equal((await state()).cursor, 0);
            stage = 'graphics-open';
            const graphicFile = path.resolve('examples/publishing-graphics.litryn'),
                graphicSource = await fs.readFile(graphicFile, 'utf8');
            await b.files(hook('file.open-input'), [graphicFile]);
            await b.wait(async () => (await state()).projection === graphicSource);
            assert(!(await state()).trusted);
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready(true);
            const graphicOriginal = await state();
            const graphicFacts = () =>
                b.evaluate(
                    `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument;return [...d.querySelectorAll('svg.page')].map(svg=>[...svg.querySelectorAll('path[data-graphic]')].map(p=>({tuple:p.getAttribute('data-graphic'),fill:p.getAttribute('fill'),stroke:p.getAttribute('stroke'),order:[...p.parentNode.children].indexOf(p),glyph:[...p.parentNode.children].findIndex(n=>n.matches('foreignObject[data-glyphs]'))})));})()`,
                );
            let graphicPaint = await graphicFacts();
            console.log(JSON.stringify({ stage, graphicPaint }));
            assert.equal(graphicPaint.length, 2);
            assert(graphicPaint[0][0].glyph >= 0, 'bound native glyphs present');
            assert.equal(graphicPaint[0][0].fill, '#dcebfa');
            assert.equal(graphicPaint[1][0].stroke, '#1e3c5a');
            assert(
                graphicPaint[0][0].order < graphicPaint[0][0].glyph,
                'background rectangle precedes current native text',
            );
            stage = 'graphic-update';
            // A drawn shape has no id: the canvas names it by its `#N`, as read here. Every object's
            // without a kind (a CSS prefix match on "" matches nothing).
            const keysOf = (kind) =>
                b.evaluate(
                    `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll(${JSON.stringify(kind ? `[data-publishing-object][aria-label^=${JSON.stringify(kind)}]` : '[data-publishing-object]')})].map(e=>e.dataset.publishingObject)`,
                );
            // A document opens with the Text tool; Select's overlay gives the canvas's handles.
            await click(hook('tool.select'));
            await b
                .wait(async () => (await keysOf('rectangle')).length > 0)
                .catch(async (error) => {
                    const labels = await b.evaluate(
                        `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-publishing-object]')].map(e=>e.getAttribute('aria-label'))`,
                    );
                    throw Error(`${error.message}: ${JSON.stringify(labels)}`);
                });
            const [rectangle] = await keysOf('rectangle');
            assert.match(rectangle, /^#[0-9]+$/);
            // Its margin, round the text frame standing over its middle.
            await selectObject(b, rectangle, { x: 0.04, y: 0.08 });
            await enter(fieldControl('graphic.x'), '0.75in');
            const graphicChanged = graphicSource.replace(
                '\\rectangle(x: 0.5in',
                '\\rectangle(x: 0.75in',
            );
            await b.wait(async () => (await state()).projection === graphicChanged);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, 1);
            graphicPaint = await graphicFacts();
            assert(
                graphicPaint[0][0].order < graphicPaint[0][0].glyph,
                'a geometry update keeps the rectangle behind native text',
            );
            // The place it has, written again in another unit, changes nothing and takes no
            // Undo step.
            await selectObject(b, rectangle, { x: 0.04, y: 0.08 });
            const beforeNoop = await state();
            await sameDimension(fieldControl('placement.x'), fieldControl('graphic.x'));
            await enter(fieldControl('graphic.x'), '54pt');
            await b.wait(
                async () => BigInt((await state()).highWater) > BigInt(beforeNoop.highWater),
            );
            assert.equal((await state()).source, beforeNoop.source);
            assert.equal((await state()).cursor, 1);
            await closeSurface();
            stage = 'graphic-create-delete';
            // The rectangle tool draws a new shape on the second page, with no id; Delete takes
            // it away again, one Undo step each.
            const keysBefore = await keysOf('');
            await click(hook('tool.rectangle'));
            await pageDrag(1, [2, 3], [4, 5]);
            await b.wait(async () => (await state()).cursor === 2);
            await ready();
            const graphicCreated = await state();
            graphicPaint = await graphicFacts();
            assert.equal(graphicPaint[1].length, 2);
            // The Rectangle tool stays chosen; Select's overlay gives the new shape's handle.
            await click(hook('tool.select'));
            await b.wait(async () => (await keysOf('')).length === keysBefore.length + 1);
            const copy = (await keysOf('rectangle')).find((v) => !keysBefore.includes(v));
            assert.match(copy, /^#[0-9]+$/);
            await selectObject(b, copy);
            await click(hook('object.delete'));
            await b.wait(async () => (await state()).cursor === 3);
            await closeSurface();
            await ready();
            assert.equal((await graphicFacts())[1].length, 1);
            await undoExact(graphicCreated.source);
            await undoExact(beforeNoop.source);
            await undoExact(graphicOriginal.source);
            stage = 'graphic-native-input';
            await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),svg=f.contentDocument.querySelector('svg.page');svg.scrollIntoView({block:'start'});})()`,
            );
            await click(hook('tool.text'));
            const graphicPoint = await captionEdge(0, false);
            await b.click(graphicPoint.x, graphicPoint.y);
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    graphicSource.replace('Native text', 'ZNative text'),
            );
            await ready();
            assert.equal((await state()).cursor, 1);
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await undoExact(graphicOriginal.source);
            stage = 'image-acquisition';
            await click(hook('tool.select'));
            const imageBefore = await state();
            await b.files(hook('image.place-file'), [
                path.resolve('examples/resources/gradient.png'),
            ]);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('tool.image')}).getAttribute('aria-pressed')==='true'`,
                ),
            );
            assert.equal(
                (await state()).source,
                imageBefore.source,
                'choosing a file alone never mutates source',
            );
            // A new image has no id. A drag from 1in, 2in gives its width, 4in: the height
            // follows the picture's proportions.
            await pageDrag(0, [1, 2], [5, 3]);
            await b.wait(async () => (await state()).cursor === 1);
            await ready();
            const imageCreated = await state();
            assert(imageCreated.authorized);
            assert.equal(imageCreated.steps, 1);
            const imageFacts = () =>
                b.evaluate(
                    `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument;return [...d.querySelectorAll('svg[data-image]')].map(e=>({tuple:e.getAttribute('data-image').split(' '),href:(u=>u.tagName==='use'?d.getElementById(u.getAttribute('href').slice(1)).querySelector('image').getAttribute('href'):u.getAttribute('href'))(e.firstElementChild),width:e.getBoundingClientRect().width,height:e.getBoundingClientRect().height}));})()`,
                );
            const png = await fs.readFile('examples/resources/gradient.png');
            let imagePaint = await imageFacts();
            assert.equal(imagePaint.length, 1);
            assert.equal(imagePaint[0].href, 'data:image/png;base64,' + png.toString('base64'));
            assert(imagePaint[0].width > 0 && imagePaint[0].height > 0);
            // An 8 by 6 pixel image at 72 per inch, 4in wide: 3in high. Nothing clips it.
            assert.deepEqual(
                imagePaint[0].tuple.slice(3),
                Array(3).fill(['4294967296', '8589934592', '21474836480', '21474836480']).flat(),
            );
            // Decode in the actual artifact document: its CSP must admit the exact native
            // data image, without granting external URLs or browser-derived edit geometry.
            const pixel = await b.evaluate(
                `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,i=new w.Image();i.src=d.getElementById(d.querySelector('svg[data-image] > use').getAttribute('href').slice(1)).querySelector('image').getAttribute('href');await i.decode();const c=d.createElement('canvas');c.width=8;c.height=6;const ctx=c.getContext('2d');ctx.drawImage(i,0,0);return {width:i.naturalWidth,height:i.naturalHeight,pixel:[...ctx.getImageData(2,1,1,1).data]};})()`,
            );
            assert.deepEqual(pixel, { width: 8, height: 6, pixel: [60, 40, 90, 255] });
            stage = 'image-fit-and-size';
            // The image has no id: the canvas names it `#N`, as read now.
            const imageKey = async () => {
                // A current page can precede its Select overlay after Undo.
                let images;
                await b.wait(async () => {
                    images = await keysOf('Image');
                    return images.length === 1;
                });
                return images[0];
            };
            await click(hook('tool.select'));
            await selectObject(b, await imageKey());
            // Fitting is a group's: a new group wraps the image, its box the rectangle the image
            // fills, so nothing moves. The image stays selected, as `#N+1`.
            await sameDimension(fieldControl('placement.fit'), fieldControl('image.fit'));
            await chooseFromMenu(b, fieldControl('placement.fit'), 'cover');
            await b.wait(async () => (await state()).cursor === 2);
            await b.wait(async () =>
                b.evaluate(
                    `!!document.querySelector(${jsHookKey('properties.image', await imageKey(), ':not([hidden])')})`,
                ),
            );
            await closeSurface();
            await ready();
            const imageCovered = await state();
            assert.match(
                Buffer.from(imageCovered.source, 'base64').toString(),
                /\\group\(x: 72pt, y: 144pt, width: 288pt, height: 216pt, fit: cover\)\{/,
            );
            imagePaint = await imageFacts();
            // Native paint states the image in its group's coordinates, whole, at 0, 0.
            assert.deepEqual(
                imagePaint[0].tuple.slice(3),
                Array(3).fill(['0', '0', '17179869184', '12884901888']).flat(),
            );
            // Its width written again in another unit changes nothing and takes no Undo step.
            await selectObject(b, await imageKey());
            const beforeImageNoop = await state();
            await sameDimension(fieldControl('placement.width'), fieldControl('image.width'));
            await enter(fieldControl('image.width'), '288pt');
            await b.wait(
                async () => BigInt((await state()).highWater) > BigInt(beforeImageNoop.highWater),
            );
            assert.equal((await state()).source, imageCovered.source);
            assert.equal((await state()).cursor, 2);
            // A height written replaces the width: the other size follows the picture.
            await enter(fieldControl('image.height'), '3in');
            await b.wait(async () => (await state()).cursor === 3);
            const imageCall = (bytes) => {
                const text = Buffer.from(bytes, 'base64').toString();
                return text.slice(
                    text.indexOf('\\image('),
                    text.indexOf(')', text.indexOf('\\image(')),
                );
            };
            const tall = imageCall((await state()).source);
            assert.match(tall, /height: 216pt/);
            assert.doesNotMatch(tall, /width:/);
            await closeSurface();
            await ready();
            await undoExact(imageCovered.source);
            stage = 'image-toolbar-replace';
            await selectObject(b, await imageKey());
            await sameDimension(fieldControl('placement.fit'), fieldControl('image.fit'));
            const river = path.resolve('examples/resources/river.png');
            const riverBytes = await fs.readFile(river);
            const digestOf = (bytes) => createHash('sha256').update(bytes).digest('hex');
            const replaced = imageCovered.projection.replaceAll(
                digestOf(png),
                digestOf(riverBytes),
            );
            assert.notEqual(replaced, imageCovered.projection);
            await b.files(hook('placement.replace-file'), [river]);
            await b.wait(async () => (await state()).projection === replaced);
            await ready();
            assert.equal((await state()).cursor, 3);
            assert.equal(
                (await imageFacts())[0].href,
                'data:image/png;base64,' + riverBytes.toString('base64'),
            );
            await closeSurface();
            await undoExact(imageCovered.source);
            stage = 'image-delete';
            await selectObject(b, await imageKey());
            await click(hook('object.delete'));
            await b.wait(async () => (await state()).cursor === 3);
            await closeSurface();
            await ready();
            assert.equal((await imageFacts()).length, 0);
            await undoExact(imageCovered.source);
            assert.equal((await imageFacts()).length, 1);
            await undoExact(imageCreated.source);
            stage = 'image-convert';
            // A BMP chosen to place becomes a PNG copy (convertOnPlace): its dialog's Save copy
            // gives the image tool the copy's bytes, a PNG, which a drag places in one step; Undo
            // removes it.
            {
                const bmp = Buffer.alloc(54 + 8 * 2);
                bmp.write('BM', 0, 'latin1');
                bmp.writeUInt32LE(bmp.length, 2);
                bmp.writeUInt32LE(54, 10);
                bmp.writeUInt32LE(40, 14);
                bmp.writeInt32LE(2, 18);
                bmp.writeInt32LE(2, 22);
                bmp.writeUInt16LE(1, 26);
                bmp.writeUInt16LE(24, 28);
                bmp.writeUInt32LE(16, 34);
                for (let i = 54; i + 3 <= bmp.length; i += 3) bmp.set([40, 120, 200], i);
                const bmpPath = path.join(directory, 'tile.bmp');
                await fs.writeFile(bmpPath, bmp);
                await click(hook('tool.select'));
                assert.match(
                    await b.evaluate(
                        `document.querySelector(${jsHook('image.place-file')}).accept`,
                    ),
                    /\.bmp/,
                );
                await b.files(hook('image.place-file'), [bmpPath]);
                await b.wait(() =>
                    b.evaluate(`!!document.querySelector(${jsHook('image-copy.dialog')})?.open`),
                );
                await b.evaluate(`document.querySelector(${jsHook('image-copy.save')}).click()`);
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('tool.image')}).getAttribute('aria-pressed')==='true'`,
                    ),
                );
                await pageDrag(0, [5, 2], [6, 3]);
                await b.wait(async () => (await state()).cursor === 2);
                await ready();
                const converted = await imageFacts();
                assert.equal(converted.length, 2);
                assert(
                    converted.every((image) => image.href.startsWith('data:image/png;base64,')),
                    JSON.stringify(converted.map((image) => image.href.slice(0, 30))),
                );
                await undoExact(imageCreated.source);
            }
            stage = 'image-native-input';
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page').scrollIntoView({block:'start'})`,
            );
            // Text is typed with the Text tool; Select would take the frame.
            await click(hook('tool.text'));
            const imagePoint = await captionEdge(0, false);
            await b.click(imagePoint.x, imagePoint.y);
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace('Native text', 'ZNative text'),
            );
            await ready();
            assert.equal((await state()).cursor, 2);
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await undoExact(imageCreated.source);
            stage = 'image-canvas-controls';
            // At 100%, where a drag's pixels are whole fractions of a point (the window opens at
            // Fit Page, where a browser's rounded pointer may land a grid step on).
            await chooseValue(b, hook('view.zoom'), '1');
            await ready();
            await click(hook('tool.select'));
            const objectReady = (formats = false) =>
                b.wait(() =>
                    b.evaluate(
                        `(()=>{const d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent),root=document.querySelector(${jsHook('preview.frame')}).contentDocument;return root.querySelector('[data-publishing-object^="#"]:not([data-reach])')&&(!${formats}||installedFormats.some(r=>r.document===d.document&&r.revision===d.revision&&!r.visual))&&publishingPending.size===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)&&d.queue.pendingCommands===0;})()`,
                    ),
                );
            const objectPoint = (id, resize = false) =>
                b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument,g=d.querySelector('[data-publishing-object="'+${JSON.stringify(id)}+'"]'),e=g.querySelector(${JSON.stringify(resize ? '[data-publishing-resize]' : 'rect')}),svg=g.ownerSVGElement;if(!window.objectObserved)window.objectObserved=new WeakSet();if(!objectObserved.has(d)){objectObserved.add(d);for(const type of ['pointerdown','pointerup'])d.addEventListener(type,event=>{if(event.target.closest?.('[data-publishing-object]')){window.objectEvents||=[];objectEvents.push({type,trusted:event.isTrusted,id:event.target.closest('[data-publishing-object]').dataset.publishingObject,ms:performance.now(),pending:[...publishingPending],queue:JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).queue,publication:f.contentWindow.litrynPreview?.identity,installed:installedFormats.at(-1)});if(objectEvents.length>32)objectEvents.shift();}},true);}e.scrollIntoView({block:'center'});const x=Number(e.getAttribute('x'))+Math.min(.15,Number(e.getAttribute('width'))/2),y=Number(e.getAttribute('y'))+Math.min(.15,Number(e.getAttribute('height'))/2),m=svg.getScreenCTM(),r=f.getBoundingClientRect(),point=(x,y)=>{const p=svg.createSVGPoint();p.x=x;p.y=y;const q=p.matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y};};return{start:point(x,y),end:point(x+.25,y+.25)};})()`,
                );
            await objectReady();
            // The image has no id: the canvas keys it by its node, `#N`, and labels it Image.
            const photo = await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object][aria-label^="Image"]').dataset.publishingObject`,
            );
            const oldGeometry = 'x: 72pt, y: 144pt, width: 288pt';
            assert(imageCreated.projection.includes(oldGeometry));
            // The ink and the handles move together before release, with no edit yet.
            const dragPainted = async (id, selector, gesture, dimension, cancel = false) => {
                const measure = () =>
                    b.evaluate(
                        `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,g=d.querySelector('[data-publishing-object="'+${JSON.stringify(id)}+'"]'),ink=g.ownerSVGElement.querySelector(${JSON.stringify(selector)}),box=g.querySelector('rect'),n=e=>e.getBoundingClientRect()[${JSON.stringify(dimension)}];return [n(ink),n(box)]})()`,
                    );
                const before = await measure();
                await b.hold(gesture.start);
                await b.holdMove(gesture.end);
                await b.wait(async () => Math.abs((await measure())[1] - before[1]) > 5);
                const after = await measure();
                assert(
                    Math.abs(after[0] - before[0] - (after[1] - before[1])) < 1,
                    JSON.stringify({ stage, dimension, before, after }),
                );
                assert.equal((await state()).projection, imageCreated.projection);
                if (cancel) await b.key('Escape');
                await b.release(gesture.end);
                if (cancel) {
                    await b.wait(async () =>
                        (await measure()).every((v, i) => Math.abs(v - before[i]) < 0.1),
                    );
                    assert.equal((await state()).projection, imageCreated.projection);
                }
            };
            let objectGesture = await objectPoint(photo);
            await dragPainted(photo, 'svg[data-image]', objectGesture, 'x');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace(oldGeometry, 'x: 90pt, y: 162pt, width: 288pt'),
            );
            await ready();
            assert.equal((await state()).cursor, 2);
            assert.equal(
                (await imageFacts())[0].href,
                'data:image/png;base64,' + png.toString('base64'),
            );
            await undoExact(imageCreated.source, true);
            await objectReady(true);
            objectGesture = await objectPoint(photo, true);
            await dragPainted(photo, 'svg[data-image]', objectGesture, 'width');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace(
                        oldGeometry,
                        // The 4 × 3 inch picture keeps its proportions. Both edges move
                        // 1/4 inch, so the vertical scale wins (3.25 × 4/3 inches).
                        'x: 72pt, y: 144pt, width: 312pt',
                    ),
            );
            await ready();
            await undoExact(imageCreated.source, true);
            await objectReady(true);
            objectGesture = await objectPoint(photo);
            await b.click(objectGesture.start.x, objectGesture.start.y);
            await b.key('ArrowRight', ['Alt', 'Shift']);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace(oldGeometry, 'x: 72pt, y: 144pt, width: 297pt'),
            );
            await ready();
            await undoExact(imageCreated.source, true);
            await objectReady(true);
            stage = 'image-subject';
            // A selected image is the selection's subject; Show in Source selects its declaration.
            const subject = () =>
                b.evaluate(`document.querySelector(${jsHook('selection.subject')}).textContent`);
            objectGesture = await objectPoint(photo);
            await b.click(objectGesture.start.x, objectGesture.start.y);
            await b.wait(async () => (await subject()).startsWith('Image · page '));
            const paneWas = await b.evaluate(
                `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane`,
            );
            await b.clickElement(hook('selection.show-in-source'));
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const v=document.querySelector('.cm-content')?.cmTile?.root?.view,s=v?.state.selection.main;return !!s&&!s.empty&&v.state.sliceDoc(s.from,s.to).includes(${JSON.stringify(oldGeometry)})})()`,
                ),
            );
            if (paneWas === 'closed') await closeSourcePane(b);
            stage = 'graphic-canvas-controls';
            // Drawn shapes and the image have no id: each handle is told by what it is.
            const keyOf = (kind) =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object][aria-label^=${JSON.stringify(kind)}]').dataset.publishingObject`,
                );
            // A shape not chosen shows no grips: a click chooses it, and its grips show.
            const chooseForGrip = async (key) => {
                const grip = () =>
                    b.evaluate(
                        `(()=>{const g=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object="'+${JSON.stringify(key)}+'"]'),r=g.querySelector('[data-publishing-resize]');return{chosen:g.getAttribute('aria-pressed'),shown:getComputedStyle(r).visibility}})()`,
                    );
                assert.deepEqual(await grip(), { chosen: 'false', shown: 'hidden' });
                const at = await objectPoint(key);
                await b.click(at.start.x, at.start.y);
                await b.wait(async () => (await grip()).shown === 'visible');
                assert.equal((await grip()).chosen, 'true');
                // The grip is drawn over the object's own run and box: a press there is the grip's.
                assert(
                    await b.evaluate(
                        `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.getBoundingClientRect(),d=f.contentDocument,r=d.querySelector('[data-publishing-object="'+${JSON.stringify(key)}+'"] [data-publishing-resize]').getBoundingClientRect();return !!d.elementFromPoint(r.x+r.width/2,r.y+r.height/2)?.closest('[data-publishing-resize]')})()`,
                    ),
                    'the grip takes a press at its centre',
                );
            };
            const panelKey = await keyOf('rectangle');
            await chooseForGrip(panelKey);
            objectGesture = await objectPoint(panelKey, true);
            await dragPainted(panelKey, 'path[data-graphic]', objectGesture, 'width', true);
            await objectReady();
            objectGesture = await objectPoint(panelKey);
            await dragPainted(panelKey, 'path[data-graphic]', objectGesture, 'x');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace(
                        '\\rectangle(x: 0.5in, y: 0.5in',
                        '\\rectangle(x: 0.75in, y: 0.75in',
                    ),
            );
            await ready();
            await undoExact(imageCreated.source, true);
            await objectReady(true);
            // A shape dragged off its page's left edge stands on the pasteboard round the page,
            // where it is drawn and selected still (tests/litryn_cli.mjs: output keeps what lies
            // within the bleed).
            stage = 'graphic-pasteboard';
            objectGesture = await objectPoint(await keyOf('rectangle'));
            await b.drag(objectGesture.start, {
                x: objectGesture.start.x - 3 * (objectGesture.end.x - objectGesture.start.x),
                y: objectGesture.start.y,
            });
            const offPage = imageCreated.projection.replace(
                '\\rectangle(x: 0.5in, y: 0.5in',
                '\\rectangle(x: -0.25in, y: 0.5in',
            );
            await b.wait(async () => (await state()).projection === offPage);
            await ready();
            await objectReady(true);
            objectGesture = await objectPoint(await keyOf('rectangle'));
            assert(
                await b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),r=f.getBoundingClientRect(),svg=f.contentDocument.querySelector('svg.page'),p=svg.getBoundingClientRect(),x=${JSON.stringify(objectGesture.start.x)};return x-r.x<p.left;})()`,
                ),
                'the point pressed stands left of the page, on the pasteboard',
            );
            await b.click(objectGesture.start.x, objectGesture.start.y);
            await b.wait(async () => (await subject()).startsWith('Rectangle'));
            await undoExact(imageCreated.source, true);
            await objectReady(true);
            // A line's end moves with its resize handle: its `to:`, in its own coordinates.
            await chooseForGrip(await keyOf('line'));
            objectGesture = await objectPoint(await keyOf('line'), true);
            await b.drag(objectGesture.start, objectGesture.end);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace(
                        'to: (x: -5in, y: 0in)',
                        'to: (x: -4.75in, y: 0.25in)',
                    ),
            );
            await ready();
            await undoExact(imageCreated.source, true);
            await objectReady(true);
            objectGesture = await objectPoint(await keyOf('line'));
            await b.click(objectGesture.start.x, objectGesture.start.y);
            await b.key('ArrowRight', ['Alt']);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace(
                        'to: (x: -5in, y: 0in)',
                        'to: (x: -4.98in, y: 0in)',
                    ),
            );
            await ready();
            await undoExact(imageCreated.source, true);
            await objectReady(true);
            // The Text tool reaches the objects (EDITOR_APP "One tool for text and objects"): no
            // guides, the three shapes' quiet handles, none chosen, and a click in the frame's text
            // places the caret.
            await click(hook('tool.text'));
            await b.wait(async () =>
                b.evaluate(
                    `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-publishing-object]')].every(e=>e.dataset.reach)`,
                ),
            );
            assert.deepEqual(
                JSON.parse(
                    await b.evaluate(
                        `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument;return JSON.stringify([...d.querySelectorAll('[data-publishing-object]')].map(e=>[e.getAttribute('aria-label').split('.')[0],!!e.dataset.reach,e.getAttribute('aria-pressed')]))})()`,
                    ),
                ),
                [
                    ['rectangle', true, 'false'],
                    ['Image', true, 'false'],
                    ['line', true, 'false'],
                ],
            );
            // The middle of the first page's first glyph, scrolled into view.
            const words = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).find(g=>g.page===0&&g.ink),svg=f.contentDocument.querySelectorAll('svg.page')[0],at=()=>{const p=svg.createSVGPoint();p.x=(g.ink[0]+g.ink[2])/2;p.y=(g.ink[1]+g.ink[3])/2;return p.matrixTransform(svg.getScreenCTM())};let q=at();if(q.y<40||q.y>f.clientHeight-40){w.scrollBy(0,q.y-f.clientHeight/2);q=at()}const r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y}})()`,
            );
            await b.click(words.x, words.y);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.selectionState()?.nativeSelection?.collapsed===true`,
                ),
            );
            await undoExact(imageBefore.source);
            assert.equal((await imageFacts()).length, 0);
            await click(hook('edit.redo'));
            await b.wait(async () => (await state()).source === imageCreated.source);
            await ready();
            // This test-only query does not queue behind the app's own: the host refuses it
            // with 409 while one of them holds its one slot, so it waits its turn.
            // Facts are of whole stories: they wait for the pages left pending to complete.
            const canonicalFacts = async () => {
                await b.wait(() =>
                    b.evaluate(
                        `!window.publishingPending?.size&&!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.pendingPages()`,
                    ),
                );
                return b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),owner=[...publishingRequests].reverse().find(r=>r.body?.writer&&r.body?.page)?.body;if(!owner||s.preview!=='current'||!s.artifact)throw Error('Current canonical query owner absent');let response;for(let i=0;i<400;i++){response=await fetch('layout-facts',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({writer:owner.writer,page:owner.page,document:s.document,revision:s.revision,publication:s.artifact.publication})});if(response.status!==409)break;await new Promise(r=>setTimeout(r,25));}if(!response.ok)throw Error(await response.text());const q=await response.json(),t=await(await fetch('state')).json();if(q.status||q.factsPublication!==s.artifact.publication||q.document!==s.document||q.revision!==s.revision||t.source!==s.source||t.steps!==s.steps||t.highWater!==s.highWater)throw Error('Canonical query changed source/history/association');return q.facts;})()`,
                );
            };
            stage = 'portable-project-save';
            const projectBefore = await state(),
                projectPaint = await imageFacts(),
                projectFacts = await canonicalFacts();
            await click(hook('file.save-project'));
            const projectPath = path.join(b.downloadDir, projectBefore.name + '-project');
            await b.wait(async () => {
                try {
                    return (await fs.stat(projectPath)).size > 0;
                } catch {
                    return false;
                }
            });
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('status.notice')}).textContent.includes("Downloaded the project")`,
                ),
            );
            const packageBytes = await fs.readFile(projectPath),
                project = await decodeProject(packageBytes);
            assert.deepEqual(
                project.entries.get('source.litryn'),
                Buffer.from(projectBefore.source, 'base64'),
            );
            // A placed image travels as a located project file.
            assert.deepEqual(
                project.assets.map((asset) => Buffer.from(asset.bytes).equals(png)),
                [true],
            );
            assert.equal(project.manifest.fonts.length, 4);
            assert.deepEqual(project.missing, []);
            const projectAfter = await state();
            assert.equal(projectAfter.source, projectBefore.source);
            assert.equal(projectAfter.revision, projectBefore.revision);
            assert.equal(projectAfter.steps, projectBefore.steps);
            assert(projectAfter.exported);
            assert(!projectAfter.saved);
            stage = 'portable-project-reopen';
            await b.files(hook('file.open-input'), [projectPath]);
            await b.wait(async () => (await state()).document !== projectBefore.document);
            let reopened = await state();
            assert.equal(reopened.source, projectBefore.source);
            assert.equal(reopened.steps, 0);
            assert(!reopened.trusted);
            assert(reopened.filesGeneration > 0, 'its image file came with it');
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            assert.equal(
                await canonicalFacts(),
                projectFacts,
                'exact canonical layout across resolved project Open',
            );
            assert.deepEqual(
                (await imageFacts()).map((p) => ({ href: p.href, geometry: p.tuple.slice(3) })),
                projectPaint.map((p) => ({ href: p.href, geometry: p.tuple.slice(3) })),
            );
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page').scrollIntoView({block:'start'})`,
            );
            const reopenedPoint = await captionEdge(0, false);
            await b.click(reopenedPoint.x, reopenedPoint.y);
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    projectBefore.projection.replace('Native text', 'ZNative text'),
            );
            await ready();
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await undoExact(projectBefore.source);
            if (route === 'wasm') {
                stage = 'resource-recovery-checkpoint';
                const beforeRecoveryEnable = await state();
                await click(hook('recovery.item'));
                await click(hook('recovery.enabled'));
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('recovery.status')}).textContent.startsWith("Recovery checkpoint") && [...document.querySelectorAll("[data-recovery-id]")].some(e=>e.textContent.includes("matching profile"))`,
                    ),
                );
                const recoveryId = await b.evaluate(
                    '[...document.querySelectorAll("[data-recovery-id]")].find(e=>e.textContent.includes("matching profile")).dataset.recoveryId',
                );
                const recoveryBefore = await state();
                for (const key of ['source', 'revision', 'steps', 'highWater'])
                    assert.equal(recoveryBefore[key], beforeRecoveryEnable[key]);
                stage = 'resource-recovery-reload';
                await b.navigate(await b.evaluate('location.href'), { acceptBeforeUnload: true });
                await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
                await ready();
                await installObservations();
                await b.evaluate('window.confirm=()=>true');
                await click(hook('recovery.item'));
                await b.wait(() =>
                    b.evaluate(`!!document.querySelector('[data-recovery-id="${recoveryId}"]')`),
                );
                await click(`[data-recovery-id="${recoveryId}"] button`);
                await b.wait(async () => (await state()).source === projectBefore.source);
                const recovered = await state();
                assert(!recovered.trusted);
                assert.equal(recovered.steps, 0);
                assert.equal(recovered.cursor, 0);
                assert(recovered.filesGeneration > 0, 'its image file came with it');
                assert(!recovered.saved);
                assert(!recovered.exported);
                await click(hook('recovery.item'));
                if (!(await state()).authorized) await click(hook('scripts.trust'));
                await b.wait(async () => (await state()).authorized);
                await ready();
                assert.deepEqual(
                    (await imageFacts()).map((p) => ({ href: p.href, geometry: p.tuple.slice(3) })),
                    projectPaint.map((p) => ({ href: p.href, geometry: p.tuple.slice(3) })),
                );
                await b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page').scrollIntoView({block:'start'})`,
                );
                const restoredPoint = await captionEdge(0, false);
                await b.click(restoredPoint.x, restoredPoint.y);
                await b.type('Z');
                await b.wait(
                    async () =>
                        (await state()).projection ===
                        projectBefore.projection.replace('Native text', 'ZNative text'),
                );
                await ready();
                assert(
                    await b.evaluate(
                        `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                    ),
                );
                await undoExact(projectBefore.source);
                console.log(
                    JSON.stringify({
                        resourceRecovery: true,
                        exactSource: true,
                        exactPng: true,
                        matchingProfile: true,
                        untrusted: true,
                        freshJournal: true,
                        currentNativeCaret: true,
                    }),
                );
            }
            // Declared-but-missing PNG refuses before replacement; exact source extraction
            // is a separate real download, never automatic migration or execution consent.
            stage = 'portable-project-missing-resource';
            const incomplete = new Map(project.entries);
            incomplete.delete(project.manifest.assets[0].path);
            const missingPath = path.join(b.downloadDir, 'Missing.litryn-project');
            await fs.writeFile(
                missingPath,
                await encodeProject(await readProjectEntries(incomplete)),
            );
            const refusedBefore = await state();
            await b.files(hook('file.open-input'), [missingPath]);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('status.notice')}).textContent.includes("not a Litryn project, or it is damaged")`,
                ),
            );
            const refusedAfter = await state();
            for (const key of ['document', 'revision', 'source', 'steps', 'highWater'])
                assert.equal(refusedAfter[key], refusedBefore[key]);
            await click(hook('project.extract-source'));
            await b.wait(async () => {
                try {
                    return (await fs.readFile(path.join(b.downloadDir, 'Missing.litryn'))).equals(
                        Buffer.from(projectBefore.source, 'base64'),
                    );
                } catch {
                    return false;
                }
            });
            await ready();
            stage = 'portable-project-omitted-fonts';
            const stripped = new Map(project.entries),
                manifest = JSON.parse(stripped.get('project.json'));
            for (const entry of [...manifest.fonts, ...manifest.licenses])
                stripped.delete(entry.path);
            manifest.fonts = [];
            manifest.licenses = [];
            stripped.set('project.json', Buffer.from(JSON.stringify(manifest, null, 2) + '\n'));
            const strippedPath = path.join(b.downloadDir, 'Absent-fonts.litryn-project');
            await fs.writeFile(
                strippedPath,
                await encodeProject(await readProjectEntries(stripped)),
            );
            await b.files(hook('file.open-input'), [strippedPath]);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('status.notice')}).textContent.includes("cannot be opened with this version of Litryn")`,
                ),
            );
            const profileRefused = await state();
            for (const key of ['document', 'revision', 'source', 'steps', 'highWater'])
                assert.equal(profileRefused[key], refusedBefore[key]);
            await ready();

            stage = 'editorial-gallery';
            const editorialSource = await fs.readFile('examples/field-notes.litryn', 'utf8');
            await click(hook('file.examples'));
            await examplesShown(b);
            const editorialSelector = await b.evaluate(
                `(()=>{const rows=[...document.querySelectorAll(${jsHook('examples.list', ' article')})],index=rows.findIndex(r=>r.querySelector('button')?.textContent==='Field Notes — four pages');if(index<0)throw Error('Missing editorial example');return ${jsHook('examples.list', ' article:nth-child(')}+(index+1)+') button';})()`,
            );
            await click(editorialSelector);
            await b.wait(async () => {
                const s = await state();
                return s.projection === editorialSource && s.trusted;
            });
            await ready();
            const editorialBefore = await state(),
                editorialFacts = await canonicalFacts();
            assert.equal(editorialBefore.steps, 0);
            assert(editorialBefore.filesGeneration > 0, 'its image file came with it');
            assert.equal(editorialBefore.selectedStory, null);
            const editorialPaint = await parentFacts();
            assert.equal(editorialPaint.pages, 4);
            assert.equal(editorialPaint.stories.length, 18);
            for (const [i, id] of ['cover', 'walk', 'measure', 'workshop'].entries()) {
                assert.equal(
                    editorialPaint.stories.find((s) => s.id === '@' + id + '/journal/folio').text,
                    String(i + 1),
                );
                assert.equal(
                    editorialPaint.stories.find((s) => s.id === '@' + id + '/journal/running').text,
                    'FIELD NOTES / 01',
                );
            }
            assert.equal((await imageFacts()).length, 1);
            stage = 'editorial-native-input';
            await click(hook('tool.text'));
            const articlePoint = await b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},text=h=>new TextDecoder().decode(Uint8Array.from(h.match(/../g)??[],x=>parseInt(x,16))),storyIndex=d.stories.findIndex(s=>text(s.id)==='article'),story=d.stories[storyIndex],target=d.stories.slice(0,storyIndex).reduce((sum,s)=>sum+s.targets,0);if(!story?.targets)throw Error('Missing article authority');const v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at)!==target||n(at+32)!==0||(n(at+80)&2))continue;if(n(at+8)!==1)throw Error('Article must start on second page');const svg=w.document.querySelectorAll('svg.page')[1];svg.scrollIntoView({block:'start'});const p=new w.DOMPoint(q(at+48)+(q(at+64)-q(at+48))*.2,(q(at+56)+q(at+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('Missing current article caret');})()`,
            );
            await b.click(articlePoint.x, articlePoint.y);
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    editorialSource.replace('{The river begins', '{ZThe river begins'),
            );
            await ready();
            assert.equal((await state()).cursor, 1);
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            await undoExact(editorialBefore.source);
            assert.equal(await canonicalFacts(), editorialFacts);
            stage = 'editorial-frame-reflow';
            await openProperties();
            await selectObject(b, 'article-open');
            await fill(fieldControl('frame.height'), '0.125in');
            await b.wait(
                async () =>
                    (await state()).revision !== editorialBefore.revision &&
                    (await state()).source !== editorialBefore.source,
            );
            await ready();
            assert.equal((await state()).cursor, 1);
            assert((await state()).projection.includes('width: 6.7in, height: 0.125in'));
            await openExport();
            await click(hook('export.preflight'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.preflight-blockers')}).textContent.includes("article: overset")`,
                ),
            );
            await closeSurface();
            await undoExact(editorialBefore.source);
            assert.equal(
                await canonicalFacts(),
                editorialFacts,
                'geometry Undo restores exact canonical scene',
            );
            stage = 'editorial-project';
            await click(hook('file.save-project'));
            const editorialPath = path.join(b.downloadDir, 'Field Notes.litryn-project');
            await b.wait(async () => {
                try {
                    return (await fs.stat(editorialPath)).size > 0;
                } catch {
                    return false;
                }
            });
            const editorialProject = await decodeProject(await fs.readFile(editorialPath));
            assert.deepEqual(
                editorialProject.entries.get('source.litryn'),
                Buffer.from(editorialSource),
            );
            // Its image's file travels at the path the image names.
            assert.deepEqual(
                editorialProject.assets.map(({ path: p, sha256 }) => [p, sha256]),
                [
                    [
                        'resources/river.png',
                        '29a7018abc5f0e74408871edfd56a50325dddab82f8aea8471f01075f64a87f7',
                    ],
                ],
            );
            await b.files(hook('file.open-input'), [editorialPath]);
            await b.wait(async () => (await state()).document !== editorialBefore.document);
            assert(!(await state()).trusted);
            assert.equal((await state()).steps, 0);
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            assert.equal(await canonicalFacts(), editorialFacts, 'four-page exact portable reopen');
            stage = 'editorial-preflight';
            await openExport();
            await click(hook('export.preflight'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.result')}).textContent.includes("0 blocking stories")`,
                ),
            );
            await closeSurface();
            if (route === 'wasm') {
                stage = 'editorial-recovery';
                await click(hook('recovery.item'));
                await b.wait(() =>
                    b.evaluate(`!!document.querySelector(${jsHook('recovery.enabled')})`),
                );
                assert.equal(
                    await b.evaluate(
                        `document.querySelector(${jsHook('recovery.enabled')}).checked`,
                    ),
                    false,
                    'recovery capture requires a fresh opt-in after reload',
                );
                await click(hook('recovery.enabled'));
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('recovery.status')}).textContent.startsWith('Recovery checkpoint')&&[...document.querySelectorAll('[data-recovery-id]')].some(e=>e.textContent.includes('Field Notes')&&e.textContent.includes('matching profile'))`,
                    ),
                );
                const id = await b.evaluate(
                    `[...document.querySelectorAll('[data-recovery-id]')].find(e=>e.textContent.includes('Field Notes')&&e.textContent.includes('matching profile')).dataset.recoveryId`,
                );
                await b.navigate(await b.evaluate('location.href'), { acceptBeforeUnload: true });
                await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
                await ready();
                await installObservations();
                await b.evaluate('window.confirm=()=>true');
                await click(hook('recovery.item'));
                await b.wait(() =>
                    b.evaluate(`!!document.querySelector('[data-recovery-id="${id}"]')`),
                );
                await click(`[data-recovery-id="${id}"] button`);
                await b.wait(async () => (await state()).source === editorialBefore.source);
                const recovered = await state();
                assert(!recovered.trusted);
                assert.equal(recovered.steps, 0);
                assert(recovered.filesGeneration > 0, 'its image file came with it');
                await click(hook('recovery.item'));
                if (!(await state()).authorized) await click(hook('scripts.trust'));
                await b.wait(async () => (await state()).authorized);
                await ready();
                assert.equal(
                    await canonicalFacts(),
                    editorialFacts,
                    'four-page recovered exact source/resources/profile, fresh trust and reader',
                );
            }
            console.log(
                JSON.stringify({
                    browser: b.version,
                    route,
                    fourPageEditorial: true,
                    editorialNativeInput: true,
                    editorialProjectReopen: true,
                    decorationNumbering: true,
                    sourceExact: true,
                    trust: true,
                    nativeInput: true,
                    currentCaret: true,
                    undo: true,
                    explicitComposerRepair: true,
                    paragraphLimitPreserved: true,
                    storySelection: true,
                    generatedReadOnly: true,
                    frameGeometry: true,
                    frameDuplicate: true,
                    frameThread: true,
                    frameDelete: true,
                    frameUndoExact: true,
                    blankTemplate: true,
                    paragraphScopeNativeInput: true,
                    paragraphScopeMetrics: true,
                    paragraphDeclaration: true,
                    paragraphDeclarationUndo: true,
                    textDeclaration: true,
                    missingFontRepair: true,
                    compositionDeclaration: true,
                    paragraphBreaks: true,
                    paragraphBreakNativeInput: true,
                    paragraphKeeps: true,
                    keepReflowNativeInput: true,
                    parentOverrideReset: true,
                    parentDetach: true,
                    parentRenumber: true,
                    parentReadOnly: true,
                    parentReorderNativeInput: true,
                    graphicExactSource: true,
                    graphicStacking: true,
                    graphicCreateDeleteUndo: true,
                    graphicNativeInput: true,
                    imageAcquisition: true,
                    imageExactNativeCropFit: true,
                    imageDecodedPixel: true,
                    imageDuplicateDeleteUndo: true,
                    refusalProblem: true,
                    imageNativeInput: true,
                    portableProjectExactSave: true,
                    portableProjectUntrustedOpen: true,
                    portableProjectNativeGeometry: true,
                    canonicalFactsExactReopen: true,
                    currentNativeProof: true,
                    preflightBlocksOverset: true,
                    proofPreservesSourceHistory: true,
                    missingProjectResourceRefusal: true,
                    profileFontInventoryRefusal: true,
                    projectSourceExtraction: true,
                    objectPointerTools: true,
                    objectKeyboardTools: true,
                    nativePageRulers: true,
                    hardBreakText: true,
                    hardBreakSelectedDeletion: true,
                    completePublicationPaint: true,
                    completePublicationNativeInput: true,
                    currentOverset: true,
                    unplacedStoryPreserved: true,
                    pointerFrameMoveResize: true,
                    keyboardFrameMoveResize: true,
                    osIme: 'UNRUN',
                }),
            );
        } catch (error) {
            console.error(
                JSON.stringify({
                    stage,
                    route,
                    state: await state().catch(() => null),
                    ui: await b
                        .evaluate(
                            `({gestures:window.publishingGestures,frameEvents:window.frameEvents,canvasSaid:window.canvasSaid,objectEvents:window.objectEvents,installedFormats:window.installedFormats,composer:document.querySelector(${jsHook('composer.choice')})?.value,active:document.activeElement?.id,notice:document.querySelector(${jsHook('status.notice')})?.textContent,query:document.querySelector(${jsHook('properties.query-error')})?.textContent,recovery:document.querySelector(${jsHook('recovery.status')})?.textContent,canvas:document.querySelector(${jsHook('canvas.error')})?.textContent,action:document.querySelector(${jsHook('properties.action-error')})?.textContent,proofError:document.querySelector(${jsHook('export.error')})?.textContent,proofResult:document.querySelector(${jsHook('export.result')})?.textContent,panelHidden:document.querySelector(${jsHook('properties.panel')})?.hidden,graphicControl:(()=>{const e=document.querySelector(${jsHook('properties.graphic')});return{key:e?.dataset.testKey,hidden:e?.hidden,graph:document.querySelector(${jsHook('properties.summary')})?.textContent};})(),requests:window.publishingRequests,pending:[...window.publishingPending],queue:(()=>{try{return JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).queue}catch{return null}})(),preflight:(()=>{const e=document.querySelector(${jsHook('export.preflight')});return{disabled:e?.disabled,busy:e?.getAttribute('aria-busy'),pendingPages:document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview?.pendingPages?.()??null}})(),diagnostics:document.querySelector(${jsHook('problems.diagnostics')})?.textContent?.slice(0,12000),preview:document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview?.observe()})`,
                        )
                        .catch(() => null),
                }),
            );
            throw error;
        }
    });
} finally {
    await app.close();
    await fs.rm(directory, { recursive: true });
}
