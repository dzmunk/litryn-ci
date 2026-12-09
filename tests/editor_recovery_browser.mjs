import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, chooseSplit } from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';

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
        const shown = (text) => JSON.stringify(inStory(text).replaceAll('\n', ''));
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
        const before = app.snapshot();
        await b.type('日');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('日Hello world.') &&
                app.snapshot().preview === 'outdated',
        );
        await b.wait(() =>
            b.evaluate('!document.querySelector("iframe").contentWindow.litrynPreview.isActive()'),
        );
        check(
            BigInt(app.snapshot().revision) === BigInt(before.revision) + 1n &&
                app.snapshot().cursor === before.cursor + 1,
            'Missing-font visual commit retains exactly one history step',
        );
        const committed = app.snapshot();
        await b.evaluate(
            `(()=>{const original=window.fetch;window.retryRenderDone=false;window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='render'){await response.clone().arrayBuffer();window.retryRenderDone=true;}return response;};})()`,
        );
        await click('[data-command=render]');
        await b.wait(() =>
            b.evaluate(
                'window.retryRenderDone&&document.querySelector("#document-pane").getAttribute("aria-busy")==="false"&&!document.querySelector("[data-command=undo]").disabled',
            ),
        );
        check(
            app.snapshot().revision === committed.revision &&
                app.snapshot().cursor === committed.cursor &&
                app.snapshot().projection === committed.projection,
            'Retry retains source/history without recommit',
        );
        await click('[data-command=undo]');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector("[data-command=redo]").disabled&&document.querySelector(".cm-content").textContent===${shown('Hello world.')}`,
            ),
        );
        await click('[data-command=redo]');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('日Hello world.') &&
                app.snapshot().preview === 'outdated',
        );
        // Host commitment precedes the source-widget acknowledgement. Repair the
        // displayed new source, not an overlapping draft against the old widget.
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(".cm-content").textContent===${shown('日Hello world.')}`,
            ),
        );
        await click('.cm-content');
        await b.key('Home', ['Control']);
        await b.key('ArrowDown');
        await b.key('Home');
        await b.key('Delete');
        try {
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('Hello world.') &&
                    app.snapshot().preview === 'current',
            );
        } catch (error) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    ui: await b.evaluate(
                        `({source:document.querySelector('.cm-content').textContent,notice:document.querySelector('#notice').textContent,status:document.querySelector('#connection-state').textContent,focus:document.activeElement?.outerHTML.slice(0,120),selection:window.getSelection().toString()})`,
                    ),
                }),
            );
            throw error;
        }
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                committedRevision: committed.revision,
                committedSource: committed.projection,
                retryNoRecommit: true,
                undoRedoWhileFontFailure: true,
                sourceRepair: true,
                finalRevision: app.snapshot().revision,
            }),
        );
    });
} finally {
    await app.close();
}
