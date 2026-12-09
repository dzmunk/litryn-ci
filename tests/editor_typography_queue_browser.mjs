import { snapshotExpression } from './editor_snapshot_expression.mjs';
// A composition setting cannot cancel or overtake accepted visual continuation.
// Only response latency is perturbed; all text and settings use production routes.
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    check,
    commitChoice,
    compositionAt,
    compositionReady,
    openComposition,
    openSourcePane,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';
import { fieldControl, hook, jsHook } from './editor_hooks.mjs';
const [worker = 'build-editor-typography-native/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-typography-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('dependencies/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await openSourcePane(b);
        await click('.cm-content');
        await b.key('a', ['Control']);
        const inStory = (text) => storySource('', text);
        await b.type(inStory('Hello.'));
        const ready = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)};})()`,
            );
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello.') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        const point = await b.evaluate(
            `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,at=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(q(at+48)+(q(at+64)-q(at+48))*.2,(q(at+56)+q(at+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};})()`,
        );
        await b.click(point.x, point.y);
        await b.evaluate(
            `(()=>{const fetch=window.fetch.bind(window);let delayed=false;window.fetch=async(...args)=>{const reply=await fetch(...args);if(String(args[0])==='command'&&!delayed&&JSON.parse(args[1].body).kind==='visual'){delayed=true;await new Promise(resolve=>setTimeout(resolve,1500));}return reply;};})()`,
        );
        await b.type('X');
        // The continuation holds what is typed while the edit lands; the page keeps the keyboard.
        await b.wait(() =>
            b.evaluate(
                `window.litrynEditorFrame.continuing(document.querySelector(${jsHook('preview.frame')}).contentWindow)&&document.querySelector(${jsHook('preview.frame')}).contentDocument.activeElement?.id==='litryn-input'`,
            ),
        );
        await b.type('Y');
        await b.type('Z');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('XYZHello.') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        check(
            !(await b.evaluate(
                `document.querySelector(${jsHook('status.notice')}).textContent.includes("could not be placed")`,
            )),
            'No accepted text was moved to recovery',
        );
        const before = app.snapshot();
        await openComposition(b);
        await compositionAt(b, `${before.document}:${before.revision}`);
        const alignment = fieldControl('typography.alignment');
        await compositionReady(b, alignment);
        await b.evaluate(`document.querySelector(${JSON.stringify(alignment)}).value="1"`);
        await commitChoice(b, alignment);
        await b.wait(
            () =>
                app.snapshot().revision !== before.revision && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        check(
            app.snapshot().projection.includes('XYZHello.\n}') &&
                app.snapshot().cursor === before.cursor + 1,
            'Settings follows all accepted text as one shared history step',
        );
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().source === before.source && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                orderedText: 'XYZHello.',
                settingsOneStep: true,
                undoExact: true,
                osIme: 'UNRUN',
            }),
        );
    });
} finally {
    await app.close();
}
