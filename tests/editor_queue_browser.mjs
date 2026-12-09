import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, chooseSplit } from './editor_browser_driver.mjs';
import { caretToStoryEnd, storySource } from './story_fixture.mjs';

const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('tests/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await chooseSplit(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        await click('.cm-content');
        await b.key('a', ['Control']);
        const inStory = (text) => storySource('', text);
        await b.type(inStory('Hello world.'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(() =>
            b.evaluate('document.querySelector("iframe").contentWindow.litrynPreview?.isActive()'),
        );
        check(
            await b.evaluate(
                '(()=>{const w=document.querySelector("iframe").contentWindow,p=w.litrynPreview,layers=w.document.querySelectorAll("#document svg.page foreignObject[data-glyphs] > canvas"),first=p&&w.litrynPreviewInstallation.diagnostic(p.publication,0,0);return layers.length>0&&!!first&&/^g[0-9]+$/.test(first.outline)&&first.fields.length===15;})()',
            ),
            'right pane paints actual native outlines',
        );
        // Perturb real response timing only. All input remains trusted and all edits
        // still go through the actual production endpoint/native worker.
        await b.evaluate(
            `(()=>{const original=window.fetch.bind(window);window.delayedRequests=[];window.fetch=async(...args)=>{const body=typeof args[1]?.body==='string'?JSON.parse(args[1].body):null;const response=await original(...args);if(body?.kind||String(args[0])==='render'){delayedRequests.push({route:String(args[0]),kind:body?.kind,sequence:body?.sequence});await new Promise(resolve=>setTimeout(resolve,350));}return response;};})()`,
        );
        await b.evaluate(
            `(()=>{window.__statusWrites=0;const observer=new MutationObserver(records=>window.__statusWrites+=records.length);for(const id of ['save-state','connection-state','preview-state'])observer.observe(document.getElementById(id),{childList:true,subtree:true});})()`,
        );
        await click('.cm-content');
        await caretToStoryEnd(b, inStory('Hello world.'));
        for (const letter of 'abcdef') await b.type(letter);
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.abcdef') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(() =>
            b.evaluate('document.querySelector("iframe").contentWindow.litrynPreview?.isActive()'),
        );
        const requests = await b.evaluate('delayedRequests.filter(r=>r.kind==="source").length');
        check(
            requests < 6,
            'Unsent contiguous source typing is coalesced without changing exact text',
        );
        for (let i = 0; i < 6; i++) await b.key('Backspace');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.') &&
                app.snapshot().preview === 'current',
        );
        for (const letter of 'abcdef') await b.type(letter);
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.abcdef') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(() =>
            b.evaluate('document.querySelector("iframe").contentWindow.litrynPreview?.isActive()'),
        );
        check(
            await b.evaluate('window.__statusWrites===0'),
            'Held source typing/deletion keeps unsaved and connection labels steady without repeated DOM writes',
        );
        const rootPoint = await b.evaluate(
            `(async()=>{const f=document.querySelector('iframe'),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),at=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;if(!n(120))throw Error('No direct root cells');const x=Number(v.getBigInt64(at+48,true))/4294967296+(Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296)*0.2,y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};})()`,
        );
        await b.click(rootPoint.x, rootPoint.y);
        await b.wait(() =>
            b.evaluate(
                '!!document.querySelector("iframe").contentWindow.litrynPreview?.observe().nativeSelection',
            ),
        );
        await b.evaluate(
            `(()=>{const w=document.querySelector('iframe').contentWindow;w.__events=[];for(const t of ['focus','keydown','beforeinput','input'])w.addEventListener(t,e=>w.__events.push({t,trusted:e.isTrusted,type:e.inputType,data:e.data,key:e.key,cancelable:e.cancelable,composing:e.isComposing,hasFocus:w.document.hasFocus(),focus:w.document.activeElement?.outerHTML.slice(0,120)}),true);})()`,
        );
        await b.evaluate(
            `(()=>{window.__continuationEvents=[];const s=document.querySelector('[aria-label="Pending committed document input"]');for(const t of ['focus','blur','beforeinput','input','keydown'])s.addEventListener(t,e=>__continuationEvents.push({type:t,data:e.data,inputType:e.inputType,focus:document.activeElement===s,trusted:e.isTrusted,documentFocus:document.hasFocus()}));s.editContext?.addEventListener('textupdate',e=>__continuationEvents.push({type:'textupdate',text:e.text,from:e.updateRangeStart,to:e.updateRangeEnd,focus:document.activeElement===s,trusted:e.isTrusted,documentFocus:document.hasFocus()}));})()`,
        );
        const viewportBefore = await b.evaluate(
            `(()=>{const f=document.querySelector('iframe'),r=f.getBoundingClientRect(),p=f.contentDocument.querySelector('svg.page').getBoundingClientRect();return {top:r.top,height:r.height,pageTop:p.top,scroll:f.contentWindow.scrollY};})()`,
        );
        await b.evaluate(
            `(()=>{window.viewportChanges=[];const capture=()=>{const r=document.querySelector('#native-frame').getBoundingClientRect();viewportChanges.push({top:r.top,height:r.height,warning:!document.querySelector('#stale-banner').hidden,spinner:!document.querySelector('#preview-progress').hidden});};window.viewportObserver=new MutationObserver(capture);for(const id of ['stale-banner','preview-progress'])viewportObserver.observe(document.getElementById(id),{attributes:true});capture();})()`,
        );
        await b.type('X');
        await b.wait(() => app.snapshot().projection === inStory('XHello world.abcdef'));
        await click('.cm-content');
        await caretToStoryEnd(b, inStory('XHello world.abcdef'));
        await b.type('!');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('XHello world.abcdef!') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(() =>
            b.evaluate('document.querySelector("iframe").contentWindow.litrynPreview?.isActive()'),
        );
        check(
            (await b.evaluate('document.querySelector(".cm-content").textContent')) ===
                inStory('XHello world.abcdef!').replaceAll('\n', ''),
            'Native acknowledgement preserves newer source draft',
        );
        check(
            !(await b.evaluate(
                'document.querySelector("footer").textContent.includes("Disconnected")',
            )),
            'Disjoint pane switch stays synchronized',
        );
        const changes = await b.evaluate(
            '(()=>{viewportObserver.disconnect();return viewportChanges;})()',
        );
        check(
            changes.every(
                (r) => r.top === viewportBefore.top && r.height === viewportBefore.height,
            ),
            'Updating/stale warning preserves the native viewport throughout typing',
        );
        check(
            changes.some((r) => r.spinner),
            'Routine synchronization shows the status-bar spinner',
        );
        check(
            changes.every((r) => !r.warning),
            'Ordinary typing never flashes a render-error warning',
        );
        await b.screenshot(`/tmp/litryn-editor-delayed-${b.firefox ? 'firefox' : 'chrome'}.png`);
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                source: app.snapshot().projection,
                revision: app.snapshot().revision,
                history: app.snapshot().steps,
                delayedSourceTyping: true,
                sourceCommandsForSixCharacters: requests,
                visualThenPendingSource: true,
                nativeOutlines: true,
            }),
        );
    });
} finally {
    await app.close();
}
