import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    awaitPublication,
} from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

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
        await click('.cm-content');
        await b.key('a', ['Control']);
        const inStory = (text) => storySource('', text);
        const unheld = '\uE800';
        const absent = '\\include("absent.litryn")';
        const shown = (source) => JSON.stringify(source.replaceAll('\n', ''));
        // Undo, or Redo, pressed until the text is `source`: each takes a word of what was typed.
        const press = async (button, source) => {
            for (let i = 0; i < 9 && app.snapshot().projection !== source; ++i) {
                const { revision } = app.snapshot();
                await b.reveal(button);
                await b.wait(() =>
                    b.evaluate(`!document.querySelector(${JSON.stringify(button)}).disabled`),
                );
                await b.clickElement(button);
                await b.wait(() => app.snapshot().revision !== revision);
            }
        };
        await b.type(inStory('Hello world.'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.') &&
                app.snapshot().preview === 'current',
        );
        await awaitPublication(b);
        check(
            await b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview,layers=w.document.querySelectorAll("#document svg.page foreignObject[data-glyphs] canvas"),first=p&&w.litrynPreviewInstallation.diagnostic(p.publication,0,0);return layers.length>0&&!!first&&/^g[0-9]+$/.test(first.outline)&&first.fields.length===15;})()`,
            ),
            'right pane paints actual native outlines',
        );
        // Perturb real response timing only. All input remains trusted and all edits
        // still go through the actual production endpoint/native worker.
        const rootPoint = await b.evaluate(
            `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),at=136+n(64)*64+(n(128)?n(72)*56:0)+n(96)*104+n(104)*8;if(!n(120))throw Error('No direct root cells');const x=Number(v.getBigInt64(at+48,true))/4294967296+(Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296)*0.2,y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};})()`,
        );
        await b.click(rootPoint.x, rootPoint.y);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection`,
            ),
        );
        await b.evaluate(
            `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;w.__events=[];for(const t of ['focus','keydown','beforeinput','input'])w.addEventListener(t,e=>w.__events.push({t,trusted:e.isTrusted,type:e.inputType,data:e.data,key:e.key,cancelable:e.cancelable,composing:e.isComposing,hasFocus:w.document.hasFocus(),focus:w.document.activeElement?.outerHTML.slice(0,120)}),true);})()`,
        );
        // A private-use character no listed family and no release fallback face holds: a box stands
        // for it, told as a missing font. (U+E800 lies past WebDriver's own key codes, U+E000 to
        // U+E05D.)
        const before = app.snapshot();
        await b.type(unheld);
        await b.wait(
            () =>
                app.snapshot().projection === inStory(unheld + 'Hello world.') &&
                app.snapshot().preview === 'current',
        );
        await awaitPublication(b);
        const told = app.snapshot();
        check(
            BigInt(told.revision) === BigInt(before.revision) + 1n &&
                told.cursor === before.cursor + 1 &&
                told.problems.map((problem) => problem.code).join() === '3421',
            `A character no font holds is one history step, told once: ${JSON.stringify(told.problems)}`,
        );
        await click(hook('edit.undo'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.') &&
                app.snapshot().preview === 'current' &&
                !app.snapshot().problems.length,
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(".cm-content").textContent===${shown(inStory('Hello world.'))}`,
            ),
        );
        // A document that names a file there is not cannot be set.
        await click('.cm-content');
        await b.key('End', ['Control']);
        await b.type(absent);
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.') + absent &&
                app.snapshot().preview === 'outdated',
        );
        // Not a wait for the current page: the outdated page retires.
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.isActive()`,
            ),
        );
        const committed = app.snapshot();
        await b.evaluate(
            `(()=>{const original=window.fetch;window.retryRenderDone=false;window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='render'){await response.clone().arrayBuffer();window.retryRenderDone=true;}return response;};})()`,
        );
        await click(hook('preview.retry'));
        await b.wait(() =>
            b.evaluate(
                `window.retryRenderDone&&document.querySelector(${jsHook('preview.pane')}).getAttribute("aria-busy")==="false"&&!document.querySelector(${jsHook('menu-bar.undo')}).disabled`,
            ),
        );
        check(
            app.snapshot().revision === committed.revision &&
                app.snapshot().cursor === committed.cursor &&
                app.snapshot().projection === committed.projection,
            'Retry retains source/history without recommit',
        );
        await press(hook('edit.undo'), inStory('Hello world.'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${jsHook('menu-bar.redo')}).disabled&&document.querySelector(".cm-content").textContent===${shown(inStory('Hello world.'))}`,
            ),
        );
        await press(hook('edit.redo'), inStory('Hello world.') + absent);
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.') + absent &&
                app.snapshot().preview === 'outdated',
        );
        // Host commitment precedes the source-widget acknowledgement. Repair the
        // displayed new source, not an overlapping draft against the old widget.
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(".cm-content").textContent===${shown(inStory('Hello world.') + absent)}`,
            ),
        );
        await click('.cm-content');
        await b.key('End', ['Control']);
        await b.key('Home', ['Shift']);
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
                        `({source:document.querySelector('.cm-content').textContent,notice:document.querySelector(${jsHook('status.notice')}).textContent,status:document.querySelector(${jsHook('session.state')}).textContent,focus:document.activeElement?.outerHTML.slice(0,120),selection:window.getSelection().toString()})`,
                    ),
                }),
            );
            throw error;
        }
        // Han text Tinos lacks is set in the release fallback's CJK face, standing in for the
        // listed family: its face value carries that role (bits 56 and up), and the page installs
        // and paints it with its own outline.
        await b.key('Home', ['Control']);
        await b.key('ArrowDown');
        await b.type('日');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('日Hello world.') &&
                app.snapshot().preview === 'current',
        );
        // Not a wait for the current page: the earlier publication, still shown.
        // Until the new publication installs, the page shows the earlier one, without the face.
        await b.wait(() =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview;if(!p?.isActive())return false;for(let i=0;;i++){const d=w.litrynPreviewInstallation.diagnostic(p.publication,0,i);if(!d)return false;if(BigInt(d.fields[1])>>56n)return /^g[0-9]+(v[0-9]+)?$/.test(d.outline);}})()`,
            ),
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                committedRevision: committed.revision,
                committedSource: committed.projection,
                retryNoRecommit: true,
                undoRedoWhileOutdated: true,
                sourceRepair: true,
                faceStandingIn: true,
                finalRevision: app.snapshot().revision,
            }),
        );
    });
} finally {
    await app.close();
}
