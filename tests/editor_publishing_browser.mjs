import { snapshotExpression } from './editor_snapshot_expression.mjs';
// One real selected-story journey on either existing engine route.
import assert from 'node:assert/strict';
import os from 'node:os';
import path from 'node:path';
import fs from 'node:fs/promises';
import { decodeProject, encodeProject, readProjectEntries } from '../apps/editor/host/project.mjs';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser, queriesQuiet } from './editor_browser_driver.mjs';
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
const stories = await fs.readFile('examples/publishing-stories.litryn', 'utf8'),
    article =
        /\\story\(article,through:\[[^\]]*\]\)\{\\block\(composer:paragraph\)\{([^}\\]*)/.exec(
            stories,
        )[1],
    // A long article through unequal frames composes with the composer it declares.
    source = stories.replace(article, Array(4).fill(article).join(' ')),
    directory = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-publishing-browser-')),
    file = path.join(directory, 'publishing-stories.litryn');
await fs.writeFile(file, source);
const composedSource = source.replace(
    '{\\block(composer:paragraph){Across',
    '{\\block(composer:line){Across',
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
            if (!(await b.evaluate('document.querySelector("#publishing-panel").hidden')))
                await click('#publishing-toggle');
            await click('#publishing-toggle');
            if (!(await b.evaluate('document.querySelector("#publication-advanced").open')))
                await click('#publication-advanced>summary');
        };
        // Styles is a modal surface; reopen it for fresh native declarations.
        const openStyles = async () => {
            if (await b.evaluate('document.querySelector("#styles-dialog").open'))
                await click('#styles-close');
            await click('#styles-open');
        };
        const openExport = async () => {
            if (await b.evaluate('document.querySelector("#export-dialog").open'))
                await click('#export-close');
            await click('#export-open');
        };
        const closeSurface = async () =>
            click(
                (await b.evaluate('document.querySelector("#styles-dialog").open'))
                    ? '#styles-close'
                    : (await b.evaluate('document.querySelector("#export-dialog").open'))
                      ? '#export-close'
                      : '#publishing-close',
            );
        const choose = async (selector, _index, value) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            // Focus the real enabled select without opening its OS-owned popup. BiDi keys
            // target DOM focus; they do not operate Firefox's separate popup widget.
            await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e||e.matches(':disabled')||!e.getBoundingClientRect().height)throw Error('Select unavailable');e.focus();})()`,
            );
            await b.key('Home');
            // Where the option is now: the list grows as the schema does.
            const at = await b.evaluate(
                `[...document.querySelector(${JSON.stringify(selector)}).options].findIndex((o)=>o.value===${JSON.stringify(value)})`,
            );
            assert(at >= 0, `${selector} offers ${value}`);
            for (let n = 0; n < at; n++) await b.key('ArrowDown');
            await b.key('Tab');
            assert.equal(
                await b.evaluate(`document.querySelector(${JSON.stringify(selector)}).value`),
                value,
                'real keyboard selection before explicit submission',
            );
        };
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const installObservations = () =>
            b.evaluate(
                `(()=>{window.publishingGestures=[];const log=(event)=>{const t=event.target;if(t.closest?.('#publishing-panel')||t.id==='publishing-toggle'){publishingGestures.push({type:event.type,trusted:event.isTrusted,id:t.id,value:t.value,key:event.key,disabled:t.disabled,active:document.activeElement?.id});if(publishingGestures.length>64)publishingGestures.shift();}};for(const type of ['pointerdown','click','keydown','input','change','submit'])document.addEventListener(type,log,true);const original=window.fetch;window.publishingRequests=[];window.publishingPending=new Set();let sequence=0;window.fetch=async(...args)=>{const route=String(args[0]),id=++sequence,body=args[1]?.body?JSON.parse(args[1].body):null,log=(phase)=>{publishingRequests.push({id,route,phase,body,ms:performance.now()});if(publishingRequests.length>100)publishingRequests.shift();};if(route==='state')return original(...args);publishingPending.add(id);log('start');try{const response=await original(...args);if(route.endsWith('/update.bin')&&window.holdFrameUpdate){window.holdFrameUpdate=false;await new Promise(resolve=>window.releaseFrameUpdate=resolve);}if(route==='format-state'&&body.revision===window.holdFrameFormatRevision){window.holdFrameFormatRevision=null;window.frameFormatHeld={body};await new Promise(resolve=>window.releaseFrameFormat=resolve);}if(route==='format-state'){const json=response.json.bind(response);response.json=async()=>{const value=await json();log('body');if(body.wrapper===1)window.lastConsumedFormat={...body,ms:performance.now()};return value;};}return response;}finally{publishingPending.delete(id);log('complete');}};window.installedFormats=[];new MutationObserver(()=>{const reply=window.lastConsumedFormat,button=document.querySelector('[data-command=italic]');if(reply&&(button.title.includes('Ctrl/Cmd')||button.title.includes('Formatting unavailable'))){installedFormats.push({...reply,installedMs:performance.now()});if(installedFormats.length>32)installedFormats.shift();}}).observe(document.querySelector('[data-command=italic]'),{attributes:true,attributeFilter:['title','aria-pressed']});window.frameEvents=[];window.frameObserved=new WeakSet();})()`,
            );
        let stage = 'startup';
        try {
            await b.viewport(1440, 1000);
            await b.navigate(app.url);
            await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
            await ready();
            await b.evaluate('window.confirm=()=>true');
            stage = 'open';
            await b.files('#open-file', [file]);
            await b.wait(async () => (await state()).projection === source);
            assert.equal((await state()).trusted, false);
            await openProperties();
            await b.wait(() =>
                b.evaluate('document.querySelector("#publishing-story").options.length===3'),
            );
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-select").disabled'),
                true,
            );
            await closeSurface();
            await click('[data-command=trust]');
            await b.wait(async () => (await state()).trusted);

            await installObservations();
            stage = 'article-composes';
            await openProperties();
            await click('#publishing-select');
            await ready();
            const composes = await state();
            assert.equal(composes.source, Buffer.from(source).toString('base64'));
            assert.equal(composes.steps, 0);
            assert.equal(composes.usage.exhausted, 0);
            stage = 'explicit-composer-choice';
            await choose('#publishing-composer', 1, 'line');
            await b.wait(async () => (await state()).projection === composedSource);
            await closeSurface();
            await ready();
            const original = await state();
            assert.equal(original.selectedStory, 'article');
            assert.equal(original.steps, 1);
            // One composition: there is no Optimize control to offer.
            assert.equal(
                await b.evaluate('document.querySelector("[data-command=optimize]")'),
                null,
            );
            assert.equal(
                await b.evaluate(
                    'document.querySelector("#native-frame").contentDocument.querySelectorAll("svg.page").length',
                ),
                2,
            );
            stage = 'native-input';
            const point = await b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).find(g=>g.ink),svg=w.document.querySelectorAll('svg.page')[g.page],p=svg.createSVGPoint();p.x=g.ink[0]+(g.ink[2]-g.ink[0])/4;p.y=(g.ink[1]+g.ink[3])/2;const s=p.matrixTransform(svg.getScreenCTM()),fr=f.getBoundingClientRect();return{x:fr.x+s.x,y:fr.y+s.y};})()`,
            );
            await b.click(point.x, point.y);
            await b.wait(() =>
                b.evaluate(
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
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
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
            );
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === original.source);
            await ready();
            const select = async (index) => {
                await openProperties();
                await choose('#publishing-story', index, ['article', 'caption', 'note'][index]);
                await click('#publishing-select');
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
                    `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if((n(at+80)&2)||n(at+32)+(${after}?n(at+40):0)!==${position})continue;const left=q(at+48),right=q(at+64),svg=w.document.querySelectorAll('svg.page')[n(at+8)],p=new w.DOMPoint(left+(right-left)*(${after}?.8:.2),(q(at+56)+q(at+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('Missing native caption edge');})()`,
                );
            stage = 'named-story-style';
            const nativeCellHeight = () =>
                b.evaluate(
                    `(async()=>{const w=document.querySelector('#native-frame').contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if((n(at+80)&2)||n(at+32)!==0)continue;return String(v.getBigInt64(at+72,true)-v.getBigInt64(at+56,true));}throw Error('Missing native first character');})()`,
                );
            const oldHeight = BigInt(await nativeCellHeight());
            await openStyles();
            await choose('#publishing-style', 2, 'caption');
            await click('#publishing-style-apply');
            const styledSource = composedSource.replace(
                '{\\block(composer:line){A short',
                '{\\block(caption,composer:line){A short',
            );
            await b.wait(async () => (await state()).projection === styledSource);
            await closeSurface();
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
            await openStyles();
            await choose('#publishing-declaration', 1, 'caption');
            await choose('#publishing-declaration-field', 20, 'composition-align');
            await choose('#publishing-declaration-alignment', 0, 'start');
            await click('#publishing-declaration-apply');
            const startAligned = styledSource.replace(
                '\\style(caption, for: \\caption, ',
                '\\style(caption, for: \\caption, align:start, ',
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
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
            );
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).projection === startAligned);
            await ready();
            await click('[data-command=undo]');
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
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
            );
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).projection === styledSource);
            await ready();
            await click('[data-command=undo]');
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
                    'document.querySelector("#native-frame").contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false',
                ),
            );
            await openStyles();
            await choose('#publishing-style', 2, 'caption');
            await click('#publishing-style-selection');
            const rangedSource = composedSource.replace(
                '{A short ',
                String.raw`{\format(caption){A short} `,
            );
            await b.wait(async () => (await state()).projection === rangedSource);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 1);
            const rangedHeight = BigInt(await nativeCellHeight());
            assert(
                rangedHeight > oldHeight && rangedHeight < newHeight,
                'inline style changes font metrics without applying story paragraph leading',
            );
            await click('[data-command=undo]');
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
                    composedSource.replace(String.raw`\newline{}Its`, String.raw`\newline{}ZIts`),
            );
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 1);
            await click('[data-command=undo]');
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
                    'document.querySelector("#native-frame").contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false',
                ),
            );
            await b.key('Backspace');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(String.raw`\newline{}Its`, String.raw`\newline{}ts`),
            );
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 1);
            await click('[data-command=undo]');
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
                    'document.querySelector("#native-frame").contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false',
                ),
            );
            await b.key('Backspace');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace(String.raw`.\newline{}I`, ''),
            );
            await ready();
            assert.equal((await state()).cursor, caption.cursor + 1);
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === caption.source);
            await ready();
            stage = 'generated';
            await select(2);
            assert.equal((await state()).selectedStory, 'note');
            assert.equal(
                await b.evaluate(
                    'document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
                null,
            );
            assert.equal((await state()).source, original.source);
            stage = 'return';
            await select(0);
            assert.equal((await state()).selectedStory, 'article');
            assert.equal((await state()).source, original.source);
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-action-error").textContent'),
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
            // A positive frame gesture starts after the source graph and formatting
            // owner have installed their results. Order graph completion before transfer
            // so adoption actually starts that query; it can otherwise be suppressed by
            // the concurrent graph query. The separate held-query case checks refusal.
            const releaseCanvasUpdate = async () => {
                const revision = (await state()).revision;
                await b.wait(() =>
                    b.evaluate(
                        `!!window.releaseFrameUpdate&&publishingRequests.some(r=>r.route==='publishing-state'&&r.phase==='complete'&&r.body.revision===${JSON.stringify(revision)})&&!document.querySelector('#publishing-frame-controls').disabled`,
                    ),
                );
                await b.evaluate('releaseFrameUpdate()');
            };
            const undoExact = async (bytes, canvas = false) => {
                if (canvas)
                    await b.evaluate(
                        '(window.releaseFrameUpdate=null,window.holdFrameUpdate=true)',
                    );
                await click('[data-command=undo]');
                await b.wait(async () => (await state()).source === bytes);
                if (canvas) await releaseCanvasUpdate();
                await ready();
            };
            stage = 'frame-resize';
            await openProperties();
            await choose('#publishing-frame', 0, 'lead');
            await fill('#publishing-width', '3.5');
            await click('#publishing-frame-apply');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace('width:3in', 'width:3.5in'),
            );
            await closeSurface();
            await ready();
            assert.equal((await state()).selectedStory, 'article');
            await undoExact(original.source);
            stage = 'frame-duplicate';
            await openProperties();
            await choose('#publishing-frame', 0, 'lead');
            await fill('#publishing-new-id', 'extra');
            await click('#publishing-frame-create');
            await b.wait(async () => /\\frame\(\s*extra,/.test((await state()).projection));
            await closeSurface();
            await ready();
            const created = await state();
            assert.equal(
                created.projection.match(/Across the quiet workshop/g).length,
                source.match(/Across the quiet workshop/g).length,
                'frame duplication never duplicates story text',
            );
            stage = 'frame-thread';
            await openProperties();
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-frame-controls").disabled'),
            );
            await fill('#publishing-order', 'extra, lead, continued');
            await click('#publishing-frame-thread');
            await b.wait(async () => (await state()).revision !== created.revision);
            await closeSurface();
            await ready();
            assert.notEqual((await state()).source, created.source);
            await undoExact(created.source);
            stage = 'frame-delete';
            await openProperties();
            await choose('#publishing-frame', 1, 'extra');
            await fill('#publishing-columns', '0'); // Invalid Create-only field must not block Delete.
            await click('#publishing-frame-delete');
            await b.wait(async () => !/\\frame\(\s*extra,/.test((await state()).projection));
            await closeSurface();
            await ready();
            await undoExact(created.source);
            await undoExact(original.source);
            assert.equal((await state()).selectedStory, 'article');
            stage = 'complete-publication';
            await openProperties();
            await click('#publishing-canvas');
            await closeSurface();
            await ready();
            const complete = await state();
            assert.equal(complete.selectedStory, null);
            assert.equal(complete.compositionView, 'Publication');
            assert.equal(complete.source, original.source);
            assert.equal(
                await b.evaluate('document.querySelector("[data-command=optimize]")'),
                null,
            );
            assert.equal(
                await b.evaluate(
                    'document.querySelector("#native-frame").contentDocument.querySelectorAll("svg.page").length',
                ),
                2,
            );
            stage = 'page-order';
            // A page moves with its whole body.
            const opening = /\\page\(opening,[^]*?\n\}/.exec(composedSource)[0],
                continuation = /\\page\(continuation,[^]*?\n\}/.exec(composedSource)[0];
            const reorderedSource = composedSource
                .replace(opening, 'TEMP_PAGE_RECORD')
                .replace(continuation, opening)
                .replace('TEMP_PAGE_RECORD', continuation);
            await b.evaluate(
                'window.beforePageMove=document.querySelector("#native-frame").contentWindow.litrynPreview',
            );
            await openProperties();
            await choose('#publishing-page-order', 0, 'opening');
            assert(await b.evaluate('document.querySelector("#publishing-page-earlier").disabled'));
            await click('#publishing-page-later');
            await b.wait(async () => (await state()).projection === reorderedSource);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, complete.cursor + 1);
            assert.equal(
                await b.evaluate('window.beforePageMove.isActive()'),
                false,
                'old page mapping has no current authority',
            );
            await openProperties();
            await b.wait(() =>
                b.evaluate(
                    '!document.querySelector("#publishing-page-order").matches(":disabled")',
                ),
            );
            assert.deepEqual(
                await b.evaluate(
                    'Array.from(document.querySelector("#publishing-page-order").options,o=>o.value)',
                ),
                ['continuation', 'opening'],
            );
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-page-order").value'),
                'opening',
                'selection follows stable page ID',
            );
            assert(await b.evaluate('document.querySelector("#publishing-page-later").disabled'));
            await closeSurface();
            stage = 'complete-caption-input';
            // Resolve the caption's global target from its native story scope. Its local
            // logical zero is distinct from the article's logical zero.
            const fullPoint =
                await b.evaluate(`(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,d=await ${snapshotExpression('w')};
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
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
            );
            await undoExact(Buffer.from(reorderedSource).toString('base64'));
            await undoExact(complete.source);
            stage = 'current-story-capacity';
            await openProperties();
            await choose('#publishing-story', 0, 'article');
            await choose('#publishing-frame', 1, 'continued');
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#publishing-capacity").textContent.includes("0 overset")&&document.querySelector("#publishing-capacity").textContent.includes("current native")',
                ),
            );
            await b.evaluate(
                'window.previousCapacityReader=document.querySelector("#native-frame").contentWindow.litrynPreview',
            );
            await fill('#publishing-height', '0.125');
            await click('#publishing-frame-apply');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace('width:5in,height:6in', 'width:5in,height:0.125in'),
            );
            await ready();
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#publishing-capacity").textContent.includes("1 overset")&&document.querySelector("#publishing-story-status").textContent.includes("article: overset")',
                ),
            );
            assert.equal(
                await b.evaluate('window.previousCapacityReader.publishing()'),
                null,
                'retired publication cannot report current capacity',
            );
            assert.equal((await state()).cursor, complete.cursor + 1);
            const blockedProof = await state();
            await openExport();
            await click('#publishing-preflight');
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#publishing-proof-result").textContent.includes("blocking stories")&&document.querySelector("#publishing-preflight-stories").textContent.includes("article: overset")',
                ),
            );
            await click('#publishing-proof-pdf');
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#publishing-proof-error").textContent.includes("refused")',
                ),
            );
            const afterBlockedProof = await state();
            assert.equal(afterBlockedProof.source, blockedProof.source);
            assert.equal(afterBlockedProof.highWater, blockedProof.highWater);
            assert.equal(afterBlockedProof.cursor, blockedProof.cursor);
            await click('#export-close');
            await click('#publishing-refresh');
            await click('#export-open');
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-proof-controls").disabled'),
            );
            assert(
                (
                    await b.evaluate(
                        'document.querySelector("#publishing-proof-error").textContent',
                    )
                ).includes('refused'),
                'routine graph refresh preserves proof refusal',
            );
            await closeSurface();
            await undoExact(complete.source);
            stage = 'unplaced-story-preservation';
            await openProperties();
            await choose('#publishing-story', 1, 'caption');
            await choose('#publishing-frame', 0, 'caption-box');
            await click('#publishing-frame-delete');
            await b.wait(async () => !(await state()).projection.includes('\\frame(caption-box'));
            await ready();
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#publishing-story-status").textContent.includes("caption: unplaced; story retained")',
                ),
            );
            assert((await state()).projection.includes('A short ' + String.raw`\emph{caption}`));
            assert.equal((await state()).cursor, complete.cursor + 1);
            await closeSurface();
            await click('#publishing-frame-tool');
            await undoExact(complete.source, true);
            stage = 'canvas-frame-move';
            const canvasReady = (drained = true) =>
                b.wait(() =>
                    b.evaluate(
                        `(()=>{const d=JSON.parse(document.querySelector('#diagnostics').textContent);return document.querySelector('#native-frame').contentDocument.querySelectorAll('[data-publishing-frame]').length===4&&(!${drained}||(installedFormats.some(r=>r.document===d.document&&r.revision===d.revision&&!r.visual)&&publishingPending.size===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)&&d.queue.pendingCommands===0));})()`,
                    ),
                );
            await canvasReady();
            const framePoint = async (resize = false) =>
                b.evaluate(
                    `(()=>{const f=document.querySelector('#native-frame'),d=f.contentDocument,g=d.querySelector('[data-publishing-frame="lead"]'),e=g.querySelector(${JSON.stringify(resize ? '[data-publishing-resize]' : 'rect')}),svg=g.ownerSVGElement;if(!frameObserved.has(d)){frameObserved.add(d);for(const type of ['pointerdown','pointermove','pointerup'])d.addEventListener(type,event=>{if(event.target.closest?.('[data-publishing-frame]')&&frameEvents.length<100)frameEvents.push({type,trusted:event.isTrusted,ms:performance.now(),pending:[...publishingPending],publication:f.contentWindow.litrynPreview?.identity,installed:installedFormats.at(-1)});},true);}e.scrollIntoView({block:'center'});const x=Number(e.getAttribute('x'))+(${resize}?.05:.5),y=Number(e.getAttribute('y'))+(${resize}?.05:.5),m=svg.getScreenCTM(),r=f.getBoundingClientRect(),point=(x,y)=>{const p=svg.createSVGPoint();p.x=x;p.y=y;const q=p.matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y};};return{start:point(x,y),end:point(x+.25,y+.25)};})()`,
                );
            let gesture = await framePoint();
            await b.drag(gesture.start, gesture.end);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace('x:1in,y:1in,width:3in', 'x:1.25in,y:1.25in,width:3in'),
            );
            await ready();
            assert.equal((await state()).cursor, complete.cursor + 1);
            await undoExact(complete.source, true);
            await canvasReady();
            stage = 'canvas-frame-resize';
            gesture = await framePoint(true);
            await b.drag(gesture.start, gesture.end);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace('width:3in,height:1in', 'width:3.25in,height:1.25in'),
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
            const undoRevision = String(BigInt((await state()).revision) + 1n);
            await b.evaluate(
                `(()=>{(window.releaseFrameUpdate=null,window.holdFrameUpdate=true);window.holdFrameFormatRevision=${JSON.stringify(undoRevision)};})()`,
            );
            await click('[data-command=undo]');
            await b.wait(
                async () =>
                    (await state()).source === complete.source &&
                    (await state()).revision === undoRevision,
            );
            // Complete the source graph before allowing adoption, so its status callback
            // cannot suppress the separate source-selection query being investigated.
            await b.wait(() =>
                b.evaluate(
                    `!!window.releaseFrameUpdate&&publishingRequests.some(r=>r.route==='publishing-state'&&r.phase==='complete'&&r.body.revision===${JSON.stringify(undoRevision)})&&!document.querySelector('#publishing-frame-controls').disabled`,
                ),
            );
            await b.evaluate('releaseFrameUpdate()');
            await ready();
            await canvasReady(false);
            stage = 'canvas-held-format-query';
            await b.wait(() => b.evaluate('!!window.frameFormatHeld'));
            const held = await state();
            assert.equal(await b.evaluate('frameFormatHeld.body.revision'), held.revision);
            gesture = await framePoint();
            await b.click(gesture.start.x, gesture.start.y);
            // The press on the handle left standing waits for the query, shown busy on the frame:
            // it is neither refused nor applied meanwhile.
            const lead = `document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-frame="lead"]')`;
            assert.equal(await b.evaluate(`${lead}.getAttribute('aria-busy')`), 'true');
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-canvas-error").textContent'),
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
                    revision: held.revision,
                    publication: held.artifact.publication,
                    query: await b.evaluate('frameFormatHeld.body'),
                    feedback: await b.evaluate(
                        'document.querySelector("#publishing-canvas-error").textContent',
                    ),
                }),
            );
            await b.evaluate('releaseFrameFormat()');
            await b.wait(() => b.evaluate('publishingPending.size===0'));
            await canvasReady();
            // Once the query ends the same graph is current again and takes the press: the frame
            // is selected and focused, nothing moved, and nothing is reported.
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const g=${lead};return !g.hasAttribute('aria-busy')&&g.getAttribute('aria-pressed')==='true'&&g.ownerDocument.activeElement===g})()`,
                ),
            );
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-canvas-error").textContent'),
                '',
            );
            assert.equal((await state()).source, held.source);
            assert.equal((await state()).cursor, held.cursor);
            stage = 'canvas-frame-keyboard';
            gesture = await framePoint();
            await b.click(gesture.start.x, gesture.start.y);
            await b.evaluate('(window.releaseFrameUpdate=null,window.holdFrameUpdate=true)');
            await b.key('ArrowRight');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace('x:1in,y:1in,width:3in', 'x:1.015625in,y:1in,width:3in'),
            );
            await releaseCanvasUpdate();
            await ready();
            await canvasReady();
            // Fresh frame controls preserve focused keyboard intent across adoption.
            await b.key('ArrowRight');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace('x:1in,y:1in,width:3in', 'x:1.03125in,y:1in,width:3in'),
            );
            await ready();
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).cursor === complete.cursor + 1);
            await ready();
            await undoExact(complete.source, true);
            await canvasReady();
            gesture = await framePoint();
            await b.click(gesture.start.x, gesture.start.y);
            await b.key('ArrowRight', ['Alt', 'Shift']);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    composedSource.replace('width:3in,height:1in', 'width:3.125in,height:1in'),
            );
            await ready();
            await undoExact(complete.source);
            await click('#publishing-text-tool');
            assert.equal(
                await b.evaluate(
                    'document.querySelector("#native-frame").contentDocument.querySelectorAll("[data-publishing-frame]").length',
                ),
                0,
            );
            stage = 'blank-template';
            const blankFile = path.resolve('examples/publishing-blank.litryn'),
                blankSource = await fs.readFile(blankFile, 'utf8');
            await b.files('#open-file', [blankFile]);
            await b.wait(async () => (await state()).projection === blankSource);
            assert.equal((await state()).trusted, false);
            assert.equal((await state()).steps, 0);
            // A script-free document is already authorized, with no Trust control to offer.
            if (!(await state()).authorized) await click('[data-command=trust]');
            await b.wait(async () => (await state()).authorized);
            await openProperties();
            await b.wait(() =>
                b.evaluate('document.querySelector("#publishing-story").value==="story"'),
            );
            await click('#publishing-select');
            await closeSurface();
            await ready();
            const blank = await state();
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const f=document.querySelector('#native-frame'),p=f.contentWindow.litrynPreview,c=f.contentDocument.querySelector('[data-native-edit="caret"]');return p.isActive()&&p.selectionState().nativeSelection&&p.commandSelection(p.publication)&&c?.getBoundingClientRect().height>0;})()`,
                ),
            );
            const blankPoint = await b.evaluate(
                `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,d=await ${snapshotExpression('w')},bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296;if(n(120)!==1)throw Error('Expected one native blank cell');const at=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,left=q(at+48),right=q(at+64),top=q(at+56),bottom=q(at+72),svg=w.document.querySelectorAll('svg.page')[n(at+8)],p=new w.DOMPoint(left+(right-left)/4,(top+bottom)/2).matrixTransform(svg.getScreenCTM()),fr=f.getBoundingClientRect(),caret=w.document.querySelector('[data-native-edit="caret"]').getBoundingClientRect();return{x:fr.x+p.x,y:fr.y+p.y,native:{left,right,top,bottom},caret:{x:caret.x,y:caret.y,width:caret.width,height:caret.height}};})()`,
            );
            console.log(JSON.stringify({ stage: 'blank-native-point', point: blankPoint }));
            stage = 'blank-native-pointer';
            await b.click(blankPoint.x, blankPoint.y);
            await b.wait(() =>
                b.evaluate(
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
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
                await click('[data-command=undo]');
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
            const paragraphFile = path.resolve('examples/publishing-paragraphs.litryn'),
                paragraphSource = await fs.readFile(paragraphFile, 'utf8');
            await b.files('#open-file', [paragraphFile]);
            await b.wait(async () => (await state()).projection === paragraphSource);
            assert.equal((await state()).trusted, false);
            assert.equal((await state()).steps, 0);
            if (!(await state()).authorized) await click('[data-command=trust]');
            await b.wait(async () => (await state()).authorized);
            await ready();
            const paragraphOriginal = await state();
            stage = 'current-native-proof';
            await openExport();
            await click('#publishing-preflight');
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#publishing-proof-result").textContent.includes("0 blocking stories")',
                ),
            );
            const stem = paragraphOriginal.name.replace(/\.litryn$/, '');
            for (const [id, name, prefix] of [
                ['publishing-proof-pdf', stem + '.pdf', '%PDF-1.7'],
                ['publishing-proof-svg', stem + '-1.svg', '<svg xml'],
            ]) {
                await click('#' + id);
                await b.wait(() =>
                    b.evaluate(
                        'document.querySelector("#publishing-proof-result").textContent.includes("download requested")&&!document.querySelector("#publishing-proof-controls").disabled',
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
                        'document.querySelector("#publishing-proof-error").textContent',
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

            const paragraphHeights = () =>
                b.evaluate(
                    `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;return [0,15,32].map(position=>{for(let i=0;i<n(120);i++){const at=base+i*96;if(!(n(at+80)&2)&&n(at+32)===position)return String(v.getBigInt64(at+72,true)-v.getBigInt64(at+56,true));}throw Error('Missing scoped paragraph cell '+position);});})()`,
                );
            assert.deepEqual(await paragraphHeights(), ['954437177', '1550960412', '954437177']);
            await b.evaluate(
                `(()=>{window.proofInputEvents=[];const f=document.querySelector('#native-frame'),d=f.contentDocument;for(const type of ['pointerdown','pointerup','keydown','keyup','beforeinput','input','focusin','focusout'])d.addEventListener(type,e=>{if(proofInputEvents.length<32)proofInputEvents.push({type,key:e.key,inputType:e.inputType,data:e.data,trusted:e.isTrusted,x:e.clientX,y:e.clientY,target:e.target.id,active:d.activeElement?.id,focused:d.hasFocus()});},true);})()`,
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
                    `(()=>{const f=document.querySelector('#native-frame'),d=f.contentDocument,r=f.getBoundingClientRect(),x=${paragraphPoint.x},y=${paragraphPoint.y};return{point:{x,y},outer:document.elementFromPoint(x,y)?.id,inner:d.elementFromPoint(x-r.x,y-r.y)?.outerHTML?.slice(0,200),outerActive:document.activeElement?.id,outerFocused:document.hasFocus(),innerActive:d.activeElement?.id,innerFocused:d.hasFocus(),preview:f.contentWindow.litrynPreview.observe(),events:proofInputEvents};})()`,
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
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.deepEqual(await paragraphHeights(), ['954437177', '1550960412', '954437177']);

            stage = 'native-paragraph-style';
            {
                const a = await captionEdge(0, false),
                    z = await captionEdge(15, true);
                await b.drag(a, z);
            }
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#native-frame").contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false',
                ),
            );
            await openStyles();
            await choose('#publishing-style', 2, 'caption');
            await click('#publishing-style-paragraph');
            const paragraphApplied = paragraphSource.replace(
                'Body paragraph.\n',
                '\\block(caption){Body paragraph.\n}',
            );
            await b.wait(async () => (await state()).projection === paragraphApplied);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            assert.deepEqual(await paragraphHeights(), ['1550960412', '1550960412', '954437177']);
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.deepEqual(await paragraphHeights(), ['954437177', '1550960412', '954437177']);
            stage = 'replace-paragraph-style';
            const paragraphBeforeReplace = await state();
            {
                const a = await captionEdge(15, false),
                    z = await captionEdge(32, true);
                await b.drag(a, z);
            }
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#native-frame").contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false',
                ),
            );
            await openStyles();
            await choose('#publishing-style', 2, 'caption');
            await click('#publishing-style-paragraph');
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=JSON.parse(document.querySelector('#diagnostics').textContent);return publishingRequests.some(r=>r.phase==='complete'&&r.body?.kind==='paragraph-style'&&r.body?.style==='caption'&&r.body?.revision===${JSON.stringify(paragraphBeforeReplace.revision)})&&!d.queue.busy&&d.queue.pendingCommands===0;})()`,
                ),
            );
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-action-error").textContent'),
                '',
            );
            assert.equal((await state()).projection, paragraphSource);
            assert.equal((await state()).cursor, paragraphOriginal.cursor);
            await closeSurface();
            await ready();
            {
                const a = await captionEdge(15, false),
                    z = await captionEdge(32, true);
                await b.drag(a, z);
            }
            await openStyles();
            await choose('#publishing-style', 1, 'body');
            await queriesQuiet(b);
            await click('#publishing-style-paragraph');
            const paragraphReplaced = paragraphSource.replace(
                String.raw`\block(caption){Styled paragraph.}`,
                String.raw`\block(body){Styled paragraph.}`,
            );
            await b.wait(async () => (await state()).projection === paragraphReplaced);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            assert.deepEqual(await paragraphHeights(), ['954437177', '954437177', '954437177']);
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.deepEqual(await paragraphHeights(), ['954437177', '1550960412', '954437177']);
            assert.deepEqual(b.errors, []);
            stage = 'edit-paragraph-declaration';
            await openStyles();
            await choose('#publishing-declaration', 1, 'caption');
            await choose('#publishing-declaration-field', 0, 'leading');
            await fill('#publishing-declaration-length', '32');
            await click('#publishing-declaration-apply');
            const declarationSource = paragraphSource.replace('leading:26pt', 'leading:4in / 9');
            await b.wait(async () => (await state()).projection === declarationSource);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            assert.deepEqual(await paragraphHeights(), ['954437177', '1908874354', '954437177']);
            const declared = await state();
            await openStyles();
            await click('#publishing-declaration-apply');
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=JSON.parse(document.querySelector('#diagnostics').textContent);return publishingRequests.some(r=>r.phase==='complete'&&r.body?.kind==='style-paragraph'&&r.body?.revision===${JSON.stringify(declared.revision)})&&!d.queue.busy&&d.queue.pendingCommands===0;})()`,
                ),
            );
            assert.equal((await state()).revision, declared.revision);
            assert.equal((await state()).cursor, declared.cursor);
            await click('#publishing-declaration-inherit');
            const inheritedSource = paragraphSource.replace('leading:26pt,', '');
            await b.wait(async () => (await state()).projection === inheritedSource);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 2);
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === declared.source);
            await ready();
            assert.deepEqual(await paragraphHeights(), ['954437177', '1908874354', '954437177']);
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.deepEqual(await paragraphHeights(), ['954437177', '1550960412', '954437177']);
            stage = 'edit-text-declaration';
            const scopedWidth = () =>
                b.evaluate(
                    `(async()=>{const w=document.querySelector('#native-frame').contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(!(n(at+80)&2)&&n(at+32)===15)return String(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true));}throw Error('Missing caption glyph width');})()`,
                );
            const originalWidth = await scopedWidth();
            await openStyles();
            await choose('#publishing-declaration', 1, 'caption');
            await choose('#publishing-declaration-field', 5, 'font-size');
            await fill('#publishing-declaration-length', '24');
            await click('#publishing-declaration-apply');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    paragraphSource.replace('font-size:18pt', 'font-size:1in / 3'),
            );
            await closeSurface();
            await ready();
            assert(BigInt(await scopedWidth()) > BigInt(originalWidth));
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.equal(await scopedWidth(), originalWidth);
            stage = 'text-declaration-resource-repair';
            await openStyles();
            await choose('#publishing-declaration-field', 4, 'font-family');
            await fill('#publishing-declaration-text', 'Unavailable Litryn font');
            await click('#publishing-declaration-apply');
            const missingFont = paragraphSource.replace(
                '\\style(caption, for: \\caption, ',
                '\\style(caption, for: \\caption, font-family:"Unavailable Litryn font", ',
            );
            await b.wait(async () => {
                const s = await state();
                return s.projection === missingFont && s.renderStatus !== 0;
            });
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 1);
            assert.equal(
                await b.evaluate(
                    'document.querySelector("#native-frame").contentWindow?.litrynPreview?.isActive()??false',
                ),
                false,
            );
            await fill('#publishing-declaration-text', 'Tinos');
            await click('#publishing-declaration-apply');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    paragraphSource.replace(
                        '\\style(caption, for: \\caption, ',
                        '\\style(caption, for: \\caption, font-family:"Tinos", ',
                    ),
            );
            await closeSurface();
            await ready();
            assert.equal(await scopedWidth(), originalWidth);
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 2);
            await click('[data-command=undo]');
            await b.wait(async () => {
                const s = await state();
                return s.projection === missingFont && s.renderStatus !== 0;
            });
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.equal(await scopedWidth(), originalWidth);

            stage = 'edit-composition-declaration';
            await openStyles();
            await choose('#publishing-declaration', 0, 'body');
            await choose('#publishing-declaration-field', 10, 'composition-word-spacing.max');
            await fill('#publishing-declaration-number', '120');
            await click('#publishing-declaration-apply');
            const compositionSource = paragraphSource.replace(
                '\\style(body, ',
                '\\style(body, word-spacing:(max:120%), ',
            );
            await b.wait(async () => (await state()).projection === compositionSource);
            await closeSurface();
            await ready();
            const compositionDeclared = await state();
            assert.equal(compositionDeclared.cursor, paragraphOriginal.cursor + 1);
            await openStyles();
            await click('#publishing-declaration-apply');
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=JSON.parse(document.querySelector('#diagnostics').textContent);return publishingRequests.some(r=>r.phase==='complete'&&r.body?.kind==='style-composition'&&r.body?.revision===${JSON.stringify(compositionDeclared.revision)})&&!d.queue.busy&&d.queue.pendingCommands===0;})()`,
                ),
            );
            assert.equal((await state()).revision, compositionDeclared.revision);
            assert.equal((await state()).cursor, compositionDeclared.cursor);
            await click('#publishing-declaration-inherit');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    paragraphSource.replace('\\style(body, ', '\\style(body, word-spacing:(), '),
            );
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, paragraphOriginal.cursor + 2);
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === compositionDeclared.source);
            await ready();
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === paragraphOriginal.source);
            await ready();
            assert.deepEqual(b.errors, []);

            stage = 'paragraph-break-declaration';
            const paragraphCells = () =>
                b.evaluate(
                    `(async()=>{const w=document.querySelector('#native-frame').contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;return [0,15,32].map(position=>{for(let i=0;i<n(120);i++){const at=base+i*96;if(!(n(at+80)&2)&&n(at+32)===position)return{page:n(at+8),left:String(v.getBigInt64(at+48,true)),top:String(v.getBigInt64(at+56,true))};}throw Error('Missing current paragraph cell '+position);});})()`,
                );
            const originalCells = await paragraphCells();
            for (const [index, value, page, left, minimumTop] of [
                [1, 'column', 0, 4, 1],
                [2, 'frame', 0, 1, 4],
                [3, 'page', 1, 1, 1],
            ]) {
                stage = `paragraph-break-${value}`;
                await openStyles();
                await choose('#publishing-declaration', 1, 'caption');
                await choose('#publishing-declaration-field', 19, 'break-before');
                await choose('#publishing-declaration-break', index, value);
                await click('#publishing-declaration-apply');
                const broken = paragraphSource.replace(
                    '\\style(caption, for: \\caption, ',
                    `\\style(caption, for: \\caption, break-before:${value}, `,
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
                // LANGUAGE_12 §7: space-before is dropped at a column's or frame's top and kept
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
                    `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,r=f.getBoundingClientRect(),y=${JSON.stringify(beforeScroll.y)}-r.y;const before={pointY:y,height:w.innerHeight,scrollY:w.scrollY};w.scrollBy({top:y-w.innerHeight/2,behavior:'instant'});await new Promise(resolve=>w.requestAnimationFrame(()=>resolve()));return before;})()`,
                );
                const point = await captionEdge(15, false);
                const hit = await b.evaluate(
                    `(()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,r=f.getBoundingClientRect(),x=${JSON.stringify(point.x)},y=${JSON.stringify(point.y)},target=w.document.elementFromPoint(x-r.x,y-r.y);return{outer:document.elementFromPoint(x,y)===f,inside:x>=r.x&&x<r.right&&y>=r.y&&y<r.bottom,page:[...w.document.querySelectorAll('svg.page')].indexOf(target?.closest('svg.page')),target:target?.tagName};})()`,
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
                await click('[data-command=undo]');
                await b.wait(async () => (await state()).source === changed.source);
                await ready();
                await click('[data-command=undo]');
                await b.wait(async () => (await state()).source === paragraphOriginal.source);
                await ready();
                assert.deepEqual(await paragraphCells(), originalCells);
            }
            stage = 'paragraph-keeps-open';
            const keepFile = path.resolve('examples/publishing-keeps.litryn'),
                keepSource = await fs.readFile(keepFile, 'utf8');
            await b.files('#open-file', [keepFile]);
            await b.wait(async () => (await state()).projection === keepSource);
            assert.equal((await state()).trusted, false);
            assert.equal((await state()).steps, 0);
            if (!(await state()).authorized) await click('[data-command=trust]');
            await b.wait(async () => (await state()).authorized);
            await ready();
            const keepOriginal = await state();
            const firstNativeCell = () =>
                b.evaluate(
                    `(async()=>{const w=document.querySelector('#native-frame').contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(!(n(at+80)&2)&&n(at+32)===0)return {page:n(at+8),left:String(v.getBigInt64(at+48,true)),top:String(v.getBigInt64(at+56,true))};}throw Error('Missing current first cell');})()`,
                );
            for (const [field, index, story, storyIndex, value, y] of [
                ['orphans', 22, 'split', 0, 8, 2],
                ['widows', 23, 'split', 0, 8, 2],
                ['keep-with-next', 21, 'chain', 1, true, 6],
            ]) {
                stage = `paragraph-keep-${field}`;
                await openProperties();
                await choose('#publishing-story', storyIndex, story);
                await click('#publishing-select');
                await closeSurface();
                await ready();
                const originalCell = await firstNativeCell();
                assert.equal(originalCell.left, '4294967296');
                await openStyles();
                await choose('#publishing-declaration', 0, 'body');
                await choose('#publishing-declaration-field', index, field);
                if (field === 'keep-with-next') {
                    if (
                        !(await b.evaluate(
                            'document.querySelector("#publishing-declaration-boolean").checked',
                        ))
                    )
                        await click('#publishing-declaration-boolean');
                } else await fill('#publishing-declaration-number', String(value));
                await click('#publishing-declaration-apply');
                const changedSource = keepSource.replace(
                    `${field}:${value === true ? 'false' : 0}`,
                    `${field}:${value}`,
                );
                await b.wait(async () => (await state()).projection === changedSource);
                await closeSurface();
                await ready();
                const changed = await state(),
                    cell = await firstNativeCell();
                assert.equal(changed.cursor, keepOriginal.cursor + 1);
                assert.equal(cell.page, 0);
                assert.equal(cell.left, '8589934592');
                assert.equal(cell.top, String(BigInt(y) * 4294967296n));
                const beforeScroll = await captionEdge(0, false);
                await b.evaluate(
                    `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,r=f.getBoundingClientRect();w.scrollBy({top:${JSON.stringify(beforeScroll.y)}-r.y-w.innerHeight/2,behavior:'instant'});await new Promise(resolve=>w.requestAnimationFrame(resolve));})()`,
                );
                const point = await captionEdge(0, false);
                assert(
                    await b.evaluate(
                        `(()=>{const f=document.querySelector('#native-frame'),r=f.getBoundingClientRect(),x=${JSON.stringify(point.x)},y=${JSON.stringify(point.y)};return document.elementFromPoint(x,y)===f&&!!f.contentWindow.document.elementFromPoint(x-r.x,y-r.y)?.closest('svg.page');})()`,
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
                        '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                    ),
                );
                await click('[data-command=undo]');
                await b.wait(async () => (await state()).source === changed.source);
                await ready();
                await openStyles();
                await click('#publishing-declaration-inherit');
                const inherited =
                    field === 'keep-with-next'
                        ? keepSource.replace(',keep-with-next:false', '')
                        : keepSource.replace(`${field}:0,`, '');
                await b.wait(async () => (await state()).projection === inherited);
                await closeSurface();
                await ready();
                assert.deepEqual(await firstNativeCell(), originalCell);
                await click('[data-command=undo]');
                await b.wait(async () => (await state()).source === changed.source);
                await ready();
                assert.deepEqual(await firstNativeCell(), cell);
                await click('[data-command=undo]');
                await b.wait(async () => (await state()).source === keepOriginal.source);
                await ready();
                assert.deepEqual(await firstNativeCell(), originalCell);
            }

            stage = 'decorations-open';
            const parentFile = path.resolve('examples/decorations.litryn'),
                parentSource = await fs.readFile(parentFile, 'utf8');
            await b.files('#open-file', [parentFile]);
            await b.wait(async () => (await state()).projection === parentSource);
            assert(!(await state()).trusted);
            assert.equal((await state()).steps, 0);
            if (!(await state()).authorized) await click('[data-command=trust]');
            await b.wait(async () => (await state()).authorized);
            await ready();
            const parentOriginal = await state();
            const parentFacts = () =>
                b.evaluate(
                    `(async()=>{const w=document.querySelector('#native-frame').contentWindow,d=await ${snapshotExpression('w')},text=h=>new TextDecoder('utf-8',{fatal:true}).decode(Uint8Array.from(h.match(/../g)??[],x=>parseInt(x,16)));return{pages:w.document.querySelectorAll('svg.page').length,stories:d.stories.map(s=>({id:text(s.id),text:text(s.text),targets:s.targets}))};})()`,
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
            await openProperties();
            await choose('#publishing-decorations-owner', 1, 'continuation');
            await choose('#publishing-decorations-artwork', 1, 'band');
            await b.evaluate(
                'window.parentOldReader=document.querySelector("#native-frame").contentWindow.litrynPreview',
            );
            await click('#publishing-decorations-add');
            const continuationPage =
                '\\page(continuation,width:8in,height:10in,decorations:[editorial])';
            const banded = parentSource.replace(
                continuationPage,
                '\\page(continuation,width:8in,height:10in,decorations:[editorial, band])',
            );
            await b.wait(async () => (await state()).projection === banded);
            await closeSurface();
            await ready();
            assert.equal((await state()).cursor, parentOriginal.cursor + 1);
            assert(!(await b.evaluate('parentOldReader.isActive()')));
            facts = await parentFacts();
            // The band has no text: the same repeated texts, all read-only.
            assert.equal(facts.stories.length, 5);
            assert(facts.stories.slice(1).every((s) => !s.targets));
            await openProperties();
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-decorations-controls").disabled'),
            );
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-decorations-owner").value'),
                'continuation',
            );
            assert.match(
                await b.evaluate(
                    'document.querySelector("#publishing-decorations-current").textContent',
                ),
                /editorial, band/,
            );
            stage = 'decorations-remove';
            await click('#publishing-decorations-remove');
            await b.wait(async () => (await state()).projection === parentSource);
            await click('#publishing-decorations-remove');
            const cleared = parentSource.replace(
                continuationPage,
                '\\page(continuation,width:8in,height:10in,decorations:[])',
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
            await openProperties();
            await choose('#publishing-page-order', 0, 'opening');
            await click('#publishing-page-later');
            // A page moves with the body that orders its objects.
            const p2 = '\\page(continuation,width:8in,height:10in,decorations:[editorial])',
                p1 = parentSource.slice(
                    parentSource.indexOf('\\page(opening,'),
                    parentSource.indexOf('}\n' + p2) + 1,
                );
            const parentMoved = parentSource
                .replace(p1, 'PAGE_RECORD')
                .replace(p2, p1)
                .replace('PAGE_RECORD', p2);
            await b.wait(async () => (await state()).projection === parentMoved);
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
            const beforeParentScroll = await captionEdge(0, false);
            await b.evaluate(
                `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,r=f.getBoundingClientRect();w.scrollBy({top:${JSON.stringify(beforeParentScroll.y)}-r.y-w.innerHeight/2,behavior:'instant'});await new Promise(resolve=>w.requestAnimationFrame(resolve));})()`,
            );
            const parentPoint = await captionEdge(0, false);
            assert(
                await b.evaluate(
                    `(()=>{const f=document.querySelector('#native-frame'),r=f.getBoundingClientRect(),x=${JSON.stringify(parentPoint.x)},y=${JSON.stringify(parentPoint.y)};return document.elementFromPoint(x,y)===f&&!!f.contentDocument.elementFromPoint(x-r.x,y-r.y)?.closest('svg.page');})()`,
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
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
            );
            await undoExact(Buffer.from(parentMoved).toString('base64'));
            await undoExact(parentOriginal.source);
            assert.equal((await state()).cursor, 0);
            stage = 'graphics-open';
            const graphicFile = path.resolve('examples/publishing-graphics.litryn'),
                graphicSource = await fs.readFile(graphicFile, 'utf8');
            await b.files('#open-file', [graphicFile]);
            await b.wait(async () => (await state()).projection === graphicSource);
            assert(!(await state()).trusted);
            if (!(await state()).authorized) await click('[data-command=trust]');
            await b.wait(async () => (await state()).authorized);
            await ready();
            const graphicOriginal = await state();
            const graphicFacts = () =>
                b.evaluate(
                    `(()=>{const d=document.querySelector('#native-frame').contentDocument;return [...d.querySelectorAll('svg.page')].map(svg=>[...svg.querySelectorAll('path[data-graphic]')].map(p=>({tuple:p.getAttribute('data-graphic'),fill:p.getAttribute('fill'),stroke:p.getAttribute('stroke'),order:[...p.parentNode.children].indexOf(p),glyph:[...p.parentNode.children].findIndex(n=>n.matches('foreignObject[data-glyphs]'))})));})()`,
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
            await openProperties();
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-graphic-controls").disabled'),
            );
            // A drawn shape has no id: the list names it by kind and its `#N`, as read here.
            const optionOf = (label) =>
                b.evaluate(
                    `[...document.querySelector('#publishing-graphic').options].find((o)=>o.textContent.startsWith(${JSON.stringify(label)})).value`,
                );
            await choose('#publishing-graphic', 0, await optionOf('Rectangle'));
            await fill('#publishing-graphic-x', '3/4');
            await click('#publishing-graphic-apply');
            const graphicChanged = graphicSource.replace(
                '\\rectangle(x:0.5in',
                '\\rectangle(x:0.75in',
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
            await openProperties();
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-graphic-apply").disabled'),
            );
            const beforeNoop = await state();
            console.log(
                JSON.stringify({
                    stage: 'graphic-noop-control',
                    route,
                    ui: await b.evaluate(
                        `(()=>{const e=document.querySelector('#publishing-graphic-apply');return{hidden:document.querySelector('#publishing-panel').hidden,disabled:e.disabled,matchesDisabled:e.matches(':disabled'),height:e.getBoundingClientRect().height,fieldset:document.querySelector('#publishing-graphic-controls').disabled,graph:document.querySelector('#publishing-summary').textContent,gestures:publishingGestures.slice(-8)};})()`,
                    ),
                }),
            );
            await click('#publishing-graphic-apply');
            await b.wait(
                async () => BigInt((await state()).highWater) > BigInt(beforeNoop.highWater),
            );
            assert.equal((await state()).source, beforeNoop.source);
            assert.equal((await state()).cursor, 1);
            stage = 'graphic-create-delete';
            // A new shape is written with no id; it is the one key the list did not have.
            const keysBefore = await b.evaluate(
                `[...document.querySelector('#publishing-graphic').options].map((o)=>o.value)`,
            );
            await choose('#publishing-graphic-page', 1, 'second');
            await click('#publishing-graphic-create');
            await b.wait(async () => (await state()).cursor === 2);
            await closeSurface();
            await ready();
            const graphicCreated = await state();
            graphicPaint = await graphicFacts();
            assert.equal(graphicPaint[1].length, 2);
            await openProperties();
            await b.wait(() =>
                b.evaluate('document.querySelector("#publishing-graphic").options.length===3'),
            );
            const copy = await b.evaluate(
                `[...document.querySelector('#publishing-graphic').options].map((o)=>o.value).find((v)=>!${JSON.stringify(keysBefore)}.includes(v))`,
            );
            assert.match(copy, /^#[0-9]+$/);
            await choose('#publishing-graphic', 2, copy);
            await click('#publishing-graphic-delete');
            await b.wait(async () => (await state()).cursor === 3);
            await closeSurface();
            await ready();
            assert.equal((await graphicFacts())[1].length, 1);
            await undoExact(graphicCreated.source);
            await undoExact(beforeNoop.source);
            await undoExact(graphicOriginal.source);
            stage = 'graphic-native-input';
            await b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),svg=f.contentDocument.querySelector('svg.page');svg.scrollIntoView({block:'start'});})()`,
            );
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
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
            );
            await undoExact(graphicOriginal.source);
            stage = 'image-acquisition';
            await openProperties();
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-image-controls").disabled'),
            );
            const imageBefore = await state();
            await b.files('#publishing-image-file', [
                path.resolve('examples/resources/gradient.png'),
            ]);
            assert.equal(
                (await state()).source,
                imageBefore.source,
                'choosing a file alone never mutates source',
            );
            // A new image has no id. x, y and a width: the height follows the picture's
            // proportions.
            for (const [field, value] of Object.entries({
                x: '1',
                y: '2',
                width: '4',
                height: '',
            }))
                await fill('#publishing-image-' + field, value);
            await click('#publishing-image-create');
            await b.wait(async () => (await state()).cursor === 1);
            await closeSurface();
            await ready();
            const imageCreated = await state();
            assert(imageCreated.authorized);
            assert.equal(imageCreated.steps, 1);
            const imageFacts = () =>
                b.evaluate(
                    `(()=>{const d=document.querySelector('#native-frame').contentDocument;return [...d.querySelectorAll('svg[data-image]')].map(e=>({tuple:e.getAttribute('data-image').split(' '),href:(u=>u.tagName==='use'?d.getElementById(u.getAttribute('href').slice(1)).querySelector('image').getAttribute('href'):u.getAttribute('href'))(e.firstElementChild),width:e.getBoundingClientRect().width,height:e.getBoundingClientRect().height}));})()`,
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
                `(async()=>{const w=document.querySelector('#native-frame').contentWindow,d=w.document,i=new w.Image();i.src=d.getElementById(d.querySelector('svg[data-image] > use').getAttribute('href').slice(1)).querySelector('image').getAttribute('href');await i.decode();const c=d.createElement('canvas');c.width=8;c.height=6;const ctx=c.getContext('2d');ctx.drawImage(i,0,0);return {width:i.naturalWidth,height:i.naturalHeight,pixel:[...ctx.getImageData(2,1,1,1).data]};})()`,
            );
            assert.deepEqual(pixel, { width: 8, height: 6, pixel: [60, 40, 90, 255] });
            stage = 'image-fit-and-refusal';
            await openProperties();
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-image-apply").disabled'),
            );
            assert.equal(
                await b.evaluate('document.querySelector("#publishing-image-file").value'),
                '',
            );
            // Fitting is a group's: a new group wraps the image, its box the rectangle the image
            // fills, so nothing moves.
            await choose('#publishing-image-fit', 2, 'cover');
            await click('#publishing-image-fit-apply');
            await b.wait(async () => (await state()).cursor === 2);
            await closeSurface();
            await ready();
            const imageCovered = await state();
            assert.match(
                Buffer.from(imageCovered.source, 'base64').toString(),
                /\\group\(x: 1in, y: 2in, width: 4in, height: 3in, fit: cover\)\{/,
            );
            imagePaint = await imageFacts();
            // Native paint states the image in its group's coordinates, whole, at 0, 0.
            assert.deepEqual(
                imagePaint[0].tuple.slice(3),
                Array(3).fill(['0', '0', '17179869184', '12884901888']).flat(),
            );
            await openProperties();
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-image-apply").disabled'),
            );
            const beforeImageNoop = await state();
            await click('#publishing-image-apply');
            await b.wait(
                async () => BigInt((await state()).highWater) > BigInt(beforeImageNoop.highWater),
            );
            assert.equal((await state()).source, imageCovered.source);
            assert.equal((await state()).cursor, 2);
            // Width and height together are a box, which is a group's: the form refuses, and
            // nothing commits.
            await fill('#publishing-image-height', '3');
            const beforeImageRefusal = await state();
            await click('#publishing-image-apply');
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#publishing-action-error").textContent.includes("width or height, not both")',
                ),
            );
            assert.equal((await state()).source, imageCovered.source);
            assert.equal((await state()).cursor, 2);
            assert.equal((await state()).highWater, beforeImageRefusal.highWater);
            await click('#publishing-refresh');
            await b.wait(() =>
                b.evaluate('!document.querySelector("#publishing-image-apply").disabled'),
            );
            assert.match(
                await b.evaluate('document.querySelector("#publishing-action-error").textContent'),
                /width or height, not both/,
            );
            stage = 'image-duplicate-delete';
            await fill('#publishing-image-height', '');
            await choose('#publishing-image-page', 1, 'second');
            await click('#publishing-image-create');
            await b.wait(async () => (await state()).cursor === 3);
            await closeSurface();
            await ready();
            const imageDuplicate = await state();
            assert.equal((await imageFacts()).length, 2);
            await openProperties();
            await b.wait(() =>
                b.evaluate('document.querySelector("#publishing-image").options.length===2'),
            );
            // The copy has no id either: it is the second image, keyed `#N`, on page second.
            const imageCopy = await b.evaluate(
                `document.querySelector('#publishing-image').options[1].value`,
            );
            assert.match(imageCopy, /^#[0-9]+$/);
            await choose('#publishing-image', 1, imageCopy);
            assert.equal(
                await b.evaluate(`document.querySelector('#publishing-image-page').value`),
                'second',
            );
            await click('#publishing-image-delete');
            await b.wait(async () => (await state()).cursor === 4);
            await closeSurface();
            await ready();
            assert.equal((await imageFacts()).length, 1);
            await undoExact(imageDuplicate.source);
            assert.equal((await imageFacts()).length, 2);
            await undoExact(imageCovered.source);
            await undoExact(imageCreated.source);
            stage = 'image-native-input';
            await b.evaluate(
                `document.querySelector('#native-frame').contentDocument.querySelector('svg.page').scrollIntoView({block:'start'})`,
            );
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
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
            );
            await undoExact(imageCreated.source);
            stage = 'image-canvas-controls';
            await click('#publishing-frame-tool');
            const objectReady = (formats = false) =>
                b.wait(() =>
                    b.evaluate(
                        `(()=>{const d=JSON.parse(document.querySelector('#diagnostics').textContent),root=document.querySelector('#native-frame').contentDocument;return root.querySelector('[data-publishing-object^="#"]')&&root.querySelectorAll('[data-publishing-guides]').length===2&&(!${formats}||installedFormats.some(r=>r.document===d.document&&r.revision===d.revision&&!r.visual))&&publishingPending.size===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)&&d.queue.pendingCommands===0;})()`,
                    ),
                );
            const objectPoint = (id, resize = false) =>
                b.evaluate(
                    `(()=>{const f=document.querySelector('#native-frame'),d=f.contentDocument,g=d.querySelector('[data-publishing-object="'+${JSON.stringify(id)}+'"]'),e=g.querySelector(${JSON.stringify(resize ? '[data-publishing-resize]' : 'rect')}),svg=g.ownerSVGElement;if(!window.objectObserved)window.objectObserved=new WeakSet();if(!objectObserved.has(d)){objectObserved.add(d);for(const type of ['pointerdown','pointerup'])d.addEventListener(type,event=>{if(event.target.closest?.('[data-publishing-object]')){window.objectEvents||=[];objectEvents.push({type,trusted:event.isTrusted,id:event.target.closest('[data-publishing-object]').dataset.publishingObject,ms:performance.now(),pending:[...publishingPending],queue:JSON.parse(document.querySelector('#diagnostics').textContent).queue,publication:f.contentWindow.litrynPreview?.identity,installed:installedFormats.at(-1)});if(objectEvents.length>32)objectEvents.shift();}},true);}e.scrollIntoView({block:'center'});const x=Number(e.getAttribute('x'))+Math.min(.15,Number(e.getAttribute('width'))/2),y=Number(e.getAttribute('y'))+Math.min(.15,Number(e.getAttribute('height'))/2),m=svg.getScreenCTM(),r=f.getBoundingClientRect(),point=(x,y)=>{const p=svg.createSVGPoint();p.x=x;p.y=y;const q=p.matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y};};return{start:point(x,y),end:point(x+.25,y+.25)};})()`,
                );
            await objectReady();
            // The image has no id: the canvas keys it by its node, `#N`, and labels it Image.
            const photo = await b.evaluate(
                `document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-object][aria-label^="Image"]').dataset.publishingObject`,
            );
            const oldGeometry = 'x: 1in, y: 2in, width: 4in';
            assert(imageCreated.projection.includes(oldGeometry));
            let objectGesture = await objectPoint(photo);
            await b.drag(objectGesture.start, objectGesture.end);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace(
                        oldGeometry,
                        'x: 1.25in, y: 2.25in, width: 4in',
                    ),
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
            await b.drag(objectGesture.start, objectGesture.end);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace(
                        oldGeometry,
                        // One side: the height follows.
                        'x: 1in, y: 2in, width: 4.25in',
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
                    imageCreated.projection.replace(oldGeometry, 'x: 1in, y: 2in, width: 4.125in'),
            );
            await ready();
            await undoExact(imageCreated.source, true);
            await objectReady(true);
            stage = 'graphic-canvas-controls';
            // Drawn shapes and the image have no id: each handle is told by what it is.
            const keyOf = (kind) =>
                b.evaluate(
                    `document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-object][aria-label^=${JSON.stringify(kind)}]').dataset.publishingObject`,
                );
            objectGesture = await objectPoint(await keyOf('rectangle'));
            await b.drag(objectGesture.start, objectGesture.end);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace(
                        '\\rectangle(x:0.5in,y:0.5in',
                        '\\rectangle(x:0.75in,y:0.75in',
                    ),
            );
            await ready();
            await undoExact(imageCreated.source, true);
            await objectReady(true);
            // A line's end moves with its resize handle: its `to:`, in its own coordinates.
            objectGesture = await objectPoint(await keyOf('line'), true);
            await b.drag(objectGesture.start, objectGesture.end);
            await b.wait(
                async () =>
                    (await state()).projection ===
                    imageCreated.projection.replace('to:(x:-5in,y:0in)', 'to:(x:-4.75in,y:0.25in)'),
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
                        'to:(x:-5in,y:0in)',
                        'to:(x:-4.984375in,y:0in)',
                    ),
            );
            await ready();
            await undoExact(imageCreated.source, true);
            await objectReady(true);
            await click('#publishing-text-tool');
            assert.equal(
                await b.evaluate(
                    'document.querySelector("#native-frame").contentDocument.querySelectorAll("[data-publishing-object],[data-publishing-guides]").length',
                ),
                0,
            );
            await undoExact(imageBefore.source);
            assert.equal((await imageFacts()).length, 0);
            await click('[data-command=redo]');
            await b.wait(async () => (await state()).source === imageCreated.source);
            await ready();
            // This test-only query does not queue behind the app's own: the host refuses it
            // with 409 while one of them holds its one slot, so it waits its turn.
            const canonicalFacts = async () => {
                await b.wait(() => b.evaluate('!window.publishingPending?.size'));
                return b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),owner=[...publishingRequests].reverse().find(r=>r.body?.writer&&r.body?.page)?.body;if(!owner||s.preview!=='current'||!s.artifact)throw Error('Current canonical query owner absent');let response;for(let i=0;i<400;i++){response=await fetch('layout-facts',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({writer:owner.writer,page:owner.page,document:s.document,revision:s.revision,publication:s.artifact.publication})});if(response.status!==409)break;await new Promise(r=>setTimeout(r,25));}if(!response.ok)throw Error(await response.text());const q=await response.json();if(q.status||q.factsPublication!==s.artifact.publication||q.source!==s.source||q.steps!==s.steps||q.highWater!==s.highWater)throw Error('Canonical query changed source/history/association');return q.facts;})()`,
                );
            };
            stage = 'portable-project-save';
            const projectBefore = await state(),
                projectPaint = await imageFacts(),
                projectFacts = await canonicalFacts();
            await click('[data-command=save-project]');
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
                    'document.querySelector("#notice").textContent.includes("Project download requested")',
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
            await b.files('#open-file', [projectPath]);
            await b.wait(async () => (await state()).document !== projectBefore.document);
            let reopened = await state();
            assert.equal(reopened.source, projectBefore.source);
            assert.equal(reopened.steps, 0);
            assert(!reopened.trusted);
            assert(reopened.filesGeneration > 0, 'its image file came with it');
            if (!(await state()).authorized) await click('[data-command=trust]');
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
                `document.querySelector('#native-frame').contentDocument.querySelector('svg.page').scrollIntoView({block:'start'})`,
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
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
            );
            await undoExact(projectBefore.source);
            if (route === 'wasm') {
                stage = 'resource-recovery-checkpoint';
                const beforeRecoveryEnable = await state();
                await click('#local-recovery summary');
                await click('#recovery-enabled');
                await b.wait(() =>
                    b.evaluate(
                        'document.querySelector("#recovery-status").textContent.startsWith("Recovery checkpoint") && [...document.querySelectorAll("[data-recovery-id]")].some(e=>e.textContent.includes("matching profile"))',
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
                await click('#local-recovery summary');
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
                await click('#local-recovery summary');
                if (!(await state()).authorized) await click('[data-command=trust]');
                await ready();
                assert.deepEqual(
                    (await imageFacts()).map((p) => ({ href: p.href, geometry: p.tuple.slice(3) })),
                    projectPaint.map((p) => ({ href: p.href, geometry: p.tuple.slice(3) })),
                );
                await b.evaluate(
                    `document.querySelector('#native-frame').contentDocument.querySelector('svg.page').scrollIntoView({block:'start'})`,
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
                        '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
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
            await b.files('#open-file', [missingPath]);
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#notice").textContent.includes("missing required entries")',
                ),
            );
            const refusedAfter = await state();
            for (const key of ['document', 'revision', 'source', 'steps', 'highWater'])
                assert.equal(refusedAfter[key], refusedBefore[key]);
            await click('#project-extract-source');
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
            await b.files('#open-file', [strippedPath]);
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#notice").textContent.includes("profile dependency inventory")',
                ),
            );
            const profileRefused = await state();
            for (const key of ['document', 'revision', 'source', 'steps', 'highWater'])
                assert.equal(profileRefused[key], refusedBefore[key]);
            await ready();

            stage = 'editorial-gallery';
            const editorialSource = await fs.readFile('examples/field-notes.litryn', 'utf8');
            await click('[data-command=examples]');
            const editorialSelector = await b.evaluate(
                `(()=>{const rows=[...document.querySelectorAll('#example-list article')],index=rows.findIndex(r=>r.querySelector('button')?.textContent==='Field Notes — four pages');if(index<0)throw Error('Missing editorial example');return '#example-list article:nth-child('+(index+1)+') button';})()`,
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
            const articlePoint = await b.evaluate(
                `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,d=await ${snapshotExpression('w')},text=h=>new TextDecoder().decode(Uint8Array.from(h.match(/../g)??[],x=>parseInt(x,16))),storyIndex=d.stories.findIndex(s=>text(s.id)==='article'),story=d.stories[storyIndex],target=d.stories.slice(0,storyIndex).reduce((sum,s)=>sum+s.targets,0);if(!story?.targets)throw Error('Missing article authority');const v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at)!==target||n(at+32)!==0||(n(at+80)&2))continue;if(n(at+8)!==1)throw Error('Article must start on second page');const svg=w.document.querySelectorAll('svg.page')[1];svg.scrollIntoView({block:'start'});const p=new w.DOMPoint(q(at+48)+(q(at+64)-q(at+48))*.2,(q(at+56)+q(at+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('Missing current article caret');})()`,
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
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
            );
            await undoExact(editorialBefore.source);
            assert.equal(await canonicalFacts(), editorialFacts);
            stage = 'editorial-frame-reflow';
            await openProperties();
            await choose('#publishing-story', 4, 'article');
            await choose('#publishing-frame', 0, 'article-open');
            await fill('#publishing-height', '1/8');
            await click('#publishing-frame-apply');
            await b.wait(
                async () =>
                    (await state()).revision !== editorialBefore.revision &&
                    (await state()).source !== editorialBefore.source,
            );
            await ready();
            assert.equal((await state()).cursor, 1);
            assert((await state()).projection.includes('width:6.7in,height:0.125in'));
            await openExport();
            await click('#publishing-preflight');
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#publishing-preflight-stories").textContent.includes("article: overset")',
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
            await click('[data-command=save-project]');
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
            await b.files('#open-file', [editorialPath]);
            await b.wait(async () => (await state()).document !== editorialBefore.document);
            assert(!(await state()).trusted);
            assert.equal((await state()).steps, 0);
            if (!(await state()).authorized) await click('[data-command=trust]');
            await ready();
            assert.equal(await canonicalFacts(), editorialFacts, 'four-page exact portable reopen');
            stage = 'editorial-preflight';
            await openExport();
            await click('#publishing-preflight');
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#publishing-proof-result").textContent.includes("0 blocking stories")',
                ),
            );
            await closeSurface();
            if (route === 'wasm') {
                stage = 'editorial-recovery';
                await click('#local-recovery summary');
                assert.equal(
                    await b.evaluate('document.querySelector("#recovery-enabled").checked'),
                    false,
                    'recovery capture requires a fresh opt-in after reload',
                );
                await click('#recovery-enabled');
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector('#recovery-status').textContent.startsWith('Recovery checkpoint')&&[...document.querySelectorAll('[data-recovery-id]')].some(e=>e.textContent.includes('Field Notes')&&e.textContent.includes('matching profile'))`,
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
                await click('#local-recovery summary');
                await b.wait(() =>
                    b.evaluate(`!!document.querySelector('[data-recovery-id="${id}"]')`),
                );
                await click(`[data-recovery-id="${id}"] button`);
                await b.wait(async () => (await state()).source === editorialBefore.source);
                const recovered = await state();
                assert(!recovered.trusted);
                assert.equal(recovered.steps, 0);
                assert(recovered.filesGeneration > 0, 'its image file came with it');
                await click('#local-recovery summary');
                if (!(await state()).authorized) await click('[data-command=trust]');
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
                    imageRefusal: true,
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
                            `({gestures:window.publishingGestures,frameEvents:window.frameEvents,objectEvents:window.objectEvents,installedFormats:window.installedFormats,composer:document.querySelector('#publishing-composer')?.value,active:document.activeElement?.id,notice:document.querySelector('#notice')?.textContent,query:document.querySelector('#publishing-query-error')?.textContent,recovery:document.querySelector('#recovery-status')?.textContent,canvas:document.querySelector('#publishing-canvas-error')?.textContent,action:document.querySelector('#publishing-action-error')?.textContent,proofError:document.querySelector('#publishing-proof-error')?.textContent,proofResult:document.querySelector('#publishing-proof-result')?.textContent,panelHidden:document.querySelector('#publishing-panel')?.hidden,graphicControl:(()=>{const e=document.querySelector('#publishing-graphic-apply');return{disabled:e?.disabled,matchesDisabled:e?.matches(':disabled'),height:e?.getBoundingClientRect().height,fieldset:document.querySelector('#publishing-graphic-controls')?.disabled,graph:document.querySelector('#publishing-summary')?.textContent};})(),requests:window.publishingRequests,pending:[...window.publishingPending],diagnostics:document.querySelector('#diagnostics')?.textContent?.slice(0,12000),preview:document.querySelector('#native-frame')?.contentWindow?.litrynPreview?.observe()})`,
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
