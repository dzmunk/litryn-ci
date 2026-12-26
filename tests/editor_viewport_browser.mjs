import { snapshotExpression } from './editor_snapshot_expression.mjs';
// Native caret visibility through viewport changes and retired-frame handoff.
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    closeSourcePane,
    awaitPublication,
} from './editor_browser_driver.mjs';
import { atStoryEnd, caretToStoryEnd, storySource } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { installExchangeHold } from './editor_exchange_hold.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('dependencies/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await openSourcePane(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        const source = storySource(
            '\\style(basic, font-family: "Tinos", font-size: 12pt)\n\\document(style: basic)\n',
            Array(30).fill('Alpha beta.').join('\n\n'),
            {
                pages: 'height:3in,margin:0.5in',
            },
        );
        await click('.cm-content');
        await b.key('a', ['Control']);
        await b.type(source);
        const current = () => awaitPublication(b);
        await b.wait(
            () => app.snapshot().projection === source && app.snapshot().preview === 'current',
        );
        await current();
        await closeSourcePane(b);
        await b.type('x');
        check(
            app.snapshot().projection === source,
            'Document mode without a native caret never types into hidden source',
        );
        await openSourcePane(b);
        await click('.cm-content');
        await caretToStoryEnd(b, source);
        await click(hook('selection.reveal-document'));
        await b
            .wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection`,
                ),
            )
            .catch(async (error) => {
                const notice = await b.evaluate(
                    `[document.querySelector(${jsHook('status.notice')}).textContent,document.activeElement?.className,JSON.stringify(document.querySelector('.cm-content').cmTile.root.view.state.selection.main)]`,
                );
                throw Error(`${error.message}: reveal left ${JSON.stringify(notice)}`);
            });
        // Inside the frame's viewport, to half a pixel: a page wider than the frame scrolls by
        // fractions of a pixel, and the caret revealed at an edge stands flush with it.
        const visible = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),c=f.contentDocument.querySelector('[data-native-edit=caret]');if(!c)return false;const r=c.getBoundingClientRect();return r.top>=-0.5&&r.bottom<=f.clientHeight+0.5&&r.left>=-0.5&&r.right<=f.clientWidth+0.5;})()`,
            );
        // The view follows in the frame after the caret is placed.
        await b.wait(visible).catch(() => {
            throw Error('Revealing a later-page caret scrolls its actual native outline into view');
        });
        // A selection's stops are its publication's own: every page exact first, so no completion
        // of pending pages (PUBLISHING "Pending pages") brings another publication meanwhile. The
        // completion keeps the caret's place in the text and the selection shown, as the zoom does.
        const places = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState();return JSON.stringify([p.places?.map(({target,logical,after})=>[target,logical,after]),p.nativeSelection?.collapsed])})()`,
            );
        const placed = await places();
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.pendingPages()`,
            ),
        );
        check(
            (await places()) === placed,
            'The completion of pending pages keeps the caret where it stands in the text',
        );
        const before = app.snapshot(),
            selection = await b.evaluate(
                `JSON.stringify(document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection)`,
            );
        await click(hook('view.fit-width'));
        await b.evaluate(`document.querySelector(${jsHook('view.zoom')}).focus()`);
        await b.key('Home');
        for (let i = 0; i < 8; i++) await b.key('ArrowDown');
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('view.zoom')}).value==="2"`),
        );
        if (!(await visible()))
            console.error(
                await b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow;return {rect:f.contentDocument.querySelector('[data-native-edit=caret]').getBoundingClientRect().toJSON(),height:f.clientHeight,width:f.clientWidth,scroll:[w.scrollX,w.scrollY],selection:w.litrynPreview.observe().nativeSelection};})()`,
                ),
            );
        check(await visible(), 'Zoom keeps the native caret inside the viewport');
        await b.key('Enter');
        check(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.activeElement?.getAttribute("aria-label")==="Committed native text input"`,
            ),
            'Accepted zoom returns typing focus',
        );
        await click(hook('view.fit-width'));
        check(await visible(), 'Fit width keeps the native caret inside the viewport');
        check(
            (await b.evaluate(
                `JSON.stringify(document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection)`,
            )) === selection,
            'Viewport operations keep exact native selection',
        );
        check(
            (await places()) === placed,
            'Viewport operations keep the caret where it stands in the text',
        );
        check(
            app.snapshot().revision === before.revision &&
                app.snapshot().publication === before.publication &&
                app.snapshot().highWater === before.highWater,
            'Zoom and fit perform zero native session commands',
        );
        for (const open of [false, true]) {
            await (open ? openSourcePane(b) : closeSourcePane(b));
            check(
                await b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentDocument.activeElement?.getAttribute("aria-label")==="Committed native text input"`,
                ),
                'View switch restores native typing focus',
            );
            check(await visible(), 'View switch keeps caret visible');
        }
        // Click the current caret, leaving the pointer over the document throughout input.
        const point = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),r=f.getBoundingClientRect(),c=f.contentDocument.querySelector('[data-native-edit=caret]').getBoundingClientRect();return{x:r.x+c.left+c.width/2-0.5,y:r.y+c.top+c.height/2};})()`,
        );
        await b.move(point.x, point.y);
        await b.click(point.x, point.y);
        // Renders arrive late: a render request's, and the one a typed command's exchange carries.
        await b.evaluate(`(${installExchangeHold.toString()})()`);
        // Not a wait for the current page: what the page shows, recorded.
        await b.evaluate(
            `(()=>{window.__caretFrames=[];window.__typingObserved=false;window.__exchangeHold=()=>new Promise(r=>setTimeout(r,160));document.querySelector(${jsHook('preview.frame')}).contentDocument.addEventListener('beforeinput',()=>{window.__typingObserved=true;},{capture:true,once:true});const send=fetch.bind(window);window.fetch=async(...args)=>{if(String(args[0])==='command'&&JSON.parse(args[1].body).kind==='visual')window.__typingObserved=true;const result=await send(...args);if(String(args[0])==='render')await new Promise(r=>setTimeout(r,160));return result;};const sample=()=>{const f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;if(p&&window.__typingObserved){const active=p.isActive();window.__caretFrames.push({active,caret:!!f.contentDocument.querySelector('[data-native-edit=caret]'),authorized:!!p.commandSelection(p.publication),page:!!f.contentDocument.querySelector('svg.page'),hostCursor:getComputedStyle(document.querySelector(${jsHook('preview.pane')})).cursor,cursor:f.contentWindow.getComputedStyle(f.contentDocument.querySelector('svg.page')).cursor});}requestAnimationFrame(sample);};sample();})()`,
        );
        for (const letter of 'XYZ') await b.type(letter);
        try {
            await b.wait(() => app.snapshot().projection === atStoryEnd(source, 'XYZ'));
        } catch (error) {
            console.error(
                JSON.stringify({
                    sourceTail: app.snapshot().projection.slice(-120),
                    expectedTail: atStoryEnd(source, 'XYZ').slice(-120),
                    ui: await b.evaluate(
                        `({notice:document.querySelector(${jsHook('status.notice')}).textContent,focus:document.activeElement?.id,observed:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe()})`,
                    ),
                    errors: b.errors,
                }),
            );
            throw error;
        }
        await current();
        const frames = await b.evaluate('window.__caretFrames');
        check(
            frames.some((f) => !f.active),
            'Witness includes retired paint during delayed rendering',
        );
        check(
            frames.every((f) => f.page && f.caret),
            'Stationary-pointer typing never removes page/caret paint between publications',
        );
        check(
            frames.every((f) => f.cursor !== 'none' && f.hostCursor !== 'none'),
            'Typing never explicitly hides the mouse pointer',
        );
        await b.move(point.x + 3, point.y);
        await b.wait(() =>
            b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('preview.frame')}).contentDocument.documentElement).cursor!=="none"`,
            ),
        );
        check(
            frames.every((f) => f.active || !f.authorized),
            'Retained caret paint never retains stale editing authority',
        );
        const wrapped = ' word'.repeat(48);
        await b.type(wrapped);
        try {
            // Not a wait for the current page: the page's own paragraphs.
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.isActive()&&document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().paragraphs.at(-1)===${JSON.stringify('Alpha beta.XYZ' + wrapped)}`,
                ),
            );
        } catch (error) {
            console.error(
                JSON.stringify({
                    tail: app.snapshot().projection.slice(-800),
                    notice: await b.evaluate(
                        `document.querySelector(${jsHook('status.notice')}).textContent`,
                    ),
                    last: await b.evaluate(
                        `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().paragraphs.at(-1)`,
                    ),
                }),
            );
            throw error;
        }
        await current();
        check(await visible(), 'Fresh caret stays visible after typing reflows across lines/pages');
        // Pages the typing left pending complete once the session is quiet (PUBLISHING "Pending
        // pages"); the caret move is measured after.
        await b.wait(async () =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;return !!p&&!p.pendingPages()&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)}&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
            ),
        );
        // The page's frame map arrives after it is shown and paints the caret in its frame: the
        // count below is of the caret move's staging alone.
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().framesKnown`,
            ),
        );
        const beforeArrow = app.snapshot();
        await b.evaluate(
            `(()=>{const doc=document.querySelector(${jsHook('preview.frame')}).contentDocument;window.__fragments=[];window.__restoreFragment=()=>{doc.createDocumentFragment=original;};const original=doc.createDocumentFragment;doc.createDocumentFragment=function(){window.__fragments.push(String(Error().stack).split('\\n').slice(1,8).join(' < '));return original.call(this);};})()`,
        );
        await b.key('ArrowLeft');
        // Each page staged, with the code that staged it: what a failure reports.
        const staged = await b.evaluate('window.__fragments');
        check(
            staged.length === 1,
            `A caret move stages one page, not every document page: ${staged.length} staged, by ${JSON.stringify(staged)}`,
        );
        await b.evaluate('window.__restoreFragment()');
        check(
            app.snapshot().revision === beforeArrow.revision &&
                app.snapshot().highWater === beforeArrow.highWater,
            'Caret movement performs no native source/session command',
        );
        // Not a wait for the current page: the page that owns the display.
        const isolated = await b.evaluate(`(async()=>{
  const preview=document.querySelector(${jsHook('preview.frame')}).contentWindow;
  const snapshot=(await ${snapshotExpression('preview')});
  const packet=preview.litrynFlatPacket(snapshot.native);
  const selection=preview.litrynPreview.observe().nativeSelection;
  const [a,b]=await Promise.all([window.litrynEditorFrame.createInspectionEngine(),window.litrynEditorFrame.createInspectionEngine()]);
  if(a!==b)throw Error('Reader module not shared');
  const generations=[];
  for(let k=0;k<2;k++){const ptr=a._malloc(packet.length);a.HEAPU8.set(packet,ptr);if(a._litryn_inspection_load(ptr,packet.length))throw Error('Packet load');a._free(ptr);generations.push(a._litryn_inspection_generation());}
  const [first,second]=generations;
  if(first===second)throw Error('Generation reused');
  const large=a._malloc(40*1024*1024);if(!large)throw Error('Growth allocation');a._free(large);
  a._litryn_inspection_retire(first);
  if(a._litryn_edit_range(first,selection.anchor,selection.focus)===0||a._litryn_edit_range(second,selection.anchor,selection.focus)!==0)throw Error('Retirement crossed generations');
  a._litryn_inspection_retire(second);
  if(!preview.litrynPreview.isActive())throw Error('Display owner retired');
  return performance.getEntriesByType('resource').filter(e=>/inspection\\.(mjs|wasm)$/.test(e.name)).map(e=>e.name);
 })()`);
        check(
            isolated.length === 2,
            'Reader code/module fetched once, one reader module whose generations grow and retire independently',
        );
        await b.screenshot(`/tmp/litryn-editor-viewport-${b.firefox ? 'firefox' : 'chrome'}.png`);
        console.log(
            JSON.stringify({
                browser: b.version,
                zoomCaret: true,
                fitCaret: true,
                steadyCaret: true,
                retiredFrames: frames.filter((f) => !f.active).length,
            }),
        );
    });
} finally {
    await app.close();
}
