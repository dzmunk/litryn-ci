import { headingJourney } from './editor_heading_journey.mjs';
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
        const clicks = [];
        const click = async (selector) => {
            await b.reveal(selector);
            clicks.push({
                selector,
                cursor: app.snapshot().cursor,
                revision: app.snapshot().revision,
                disabled: await b.evaluate(
                    `!!document.querySelector(${JSON.stringify(selector)}).disabled`,
                ),
            });
            if (clicks.length > 16) clicks.shift();
            await b.clickElement(selector);
        };
        await b.wait(() =>
            b.evaluate(
                '!!document.querySelector("iframe").contentWindow.litrynPreview?.observe().nativeSelection',
            ),
        );
        const starter = app.snapshot().projection;
        check(starter.includes('\\paginate(text){}'), 'New holds an empty paginate and no marker');
        await b.key('F6');
        await b.type('Z');
        await b.wait(
            () =>
                app.snapshot().projection === starter.replace('{}', '{Z}') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(() => b.evaluate('!document.querySelector("[data-command=undo]").disabled'));
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().cursor === 0 && app.snapshot().preview === 'current');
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
        const steps = app.snapshot().cursor;
        for (let i = steps; i > 0; i--) {
            // Undo is disabled while the previous step's publication is composed.
            await b.wait(() =>
                b.evaluate('!document.querySelector("[data-command=undo]").disabled'),
            );
            await click('[data-command=undo]');
            // Typed one character per step, intermediate sources need not compose.
            await b.wait(() => app.snapshot().cursor === i - 1);
        }
        await b.wait(() => app.snapshot().preview === 'current');
        check(app.snapshot().projection === starter, 'Undo restores the exact starter');
        try {
            for (let i = 0; i < steps; i++) {
                await b.wait(() =>
                    b.evaluate('!document.querySelector("[data-command=redo]").disabled'),
                );
                await click('[data-command=redo]');
                await b.wait(() => app.snapshot().cursor === i + 1);
            }
            await b.wait(() => app.snapshot().preview === 'current');
        } catch (error) {
            const s = app.snapshot();
            console.error(
                JSON.stringify({
                    phase: 'source-redo',
                    document: s.document,
                    revision: s.revision,
                    cursor: s.cursor,
                    preview: s.preview,
                    clicks,
                    ui: await b.evaluate(
                        `({busy:document.querySelector('#document-pane').getAttribute('aria-busy'),diagnostics:document.querySelector('#diagnostic-data')?.textContent.slice(0,8000),identity:document.querySelector('iframe').contentWindow.litrynPreview?.identity,active:document.querySelector('iframe').contentWindow.litrynPreview?.isActive()})`,
                    ),
                }),
            );
            await b.screenshot(
                `/tmp/litryn-source-redo-failure-${b.firefox ? 'firefox' : 'chrome'}.png`,
            );
            throw error;
        }
        check(
            app.snapshot().projection === inStory('Hello world.'),
            'Redo restores exact typed source',
        );
        await b.wait(() =>
            b.evaluate('document.querySelector("iframe").contentWindow.litrynPreview?.isActive()'),
        );
        const storyPoint = await b.evaluate(
            `(async()=>{const f=document.querySelector('iframe'),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),at=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;if(!n(120))throw Error('No direct story cells');const x=Number(v.getBigInt64(at+48,true))/4294967296+(Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296)*0.2,y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};})()`,
        );
        await b.click(storyPoint.x, storyPoint.y);
        await b.wait(() =>
            b.evaluate(
                '!!document.querySelector("iframe").contentWindow.litrynPreview?.observe().nativeSelection',
            ),
        );
        await b.evaluate(
            `(()=>{const w=document.querySelector('iframe').contentWindow;w.__events=[];for(const t of ['focus','keydown','beforeinput','input'])w.addEventListener(t,e=>w.__events.push({t,trusted:e.isTrusted,type:e.inputType,data:e.data,key:e.key,cancelable:e.cancelable,composing:e.isComposing,hasFocus:w.document.hasFocus(),focus:w.document.activeElement?.outerHTML.slice(0,120)}),true);})()`,
        );
        await b.type('X');
        try {
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('XHello world.') &&
                    app.snapshot().preview === 'current',
            );
        } catch (e) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    browser: await b.evaluate(
                        `({events:document.querySelector('iframe').contentWindow.__events,status:document.querySelector('footer')?.textContent,observe:document.querySelector('iframe').contentWindow.litrynPreview?.observe()})`,
                    ),
                }),
            );
            throw e;
        }
        await b.wait(() =>
            b.evaluate(
                '!!document.querySelector("iframe").contentWindow.litrynPreview?.observe().nativeSelection',
            ),
        );
        await b.type('Y');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('XYHello world.') &&
                app.snapshot().preview === 'current',
        );
        await b.screenshot(`/tmp/litryn-editor-source-${b.firefox ? 'firefox' : 'chrome'}.png`);
        await headingJourney(
            b,
            async () => app.snapshot(),
            click,
            async () => {
                await b.wait(() => app.snapshot().preview === 'current');
                await b.wait(() =>
                    b.evaluate(
                        'document.querySelector("#native-frame").contentWindow.litrynPreview?.isActive()',
                    ),
                );
            },
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                source: app.snapshot().projection,
                revision: app.snapshot().revision,
                history: app.snapshot().steps,
                sourceUndoRedo: true,
                nativeOutlines: true,
            }),
        );
    });
} finally {
    await app.close();
}
