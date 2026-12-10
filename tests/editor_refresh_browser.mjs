import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, openSourcePane } from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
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
        await click('.cm-content');
        await b.key('a', ['Control']);
        const inStory = (text) => `\\paginate(text){${text}}\n`;
        await b.type(inStory('Hello world.'));
        // The preview is current when it shows the session's revision: a click's reply can
        // arrive after an older publication already reads as current.
        const current = async () => {
            await b.wait(() => app.snapshot().preview === 'current');
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;return !!p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)};})()`,
                ),
            );
        };
        const history = async (command) => {
            const revision = app.snapshot().revision;
            await click({ undo: hook('edit.undo'), redo: hook('edit.redo') }[command]);
            await b.wait(() => app.snapshot().revision !== revision);
            await current();
        };
        await current();
        await click(hook('view.fit-width'));
        await b.evaluate(`document.querySelector(${jsHook('view.zoom')}).focus()`);
        await b.key('Home');
        for (let i = 0; i < 8; i++) await b.key('ArrowDown');
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('view.zoom')}).value==="2"`),
        );
        await b.evaluate(
            `(()=>{window.__deletionShades=[];window.__scales=[];window.__progress=[];window.__statusLabels=[];const labels=()=>[${jsHook('status.save-state')},${jsHook('session.state')},${jsHook('preview.state')}].map(s=>document.querySelector(s).textContent);const labelObserver=new MutationObserver(()=>window.__statusLabels.push(labels()));for(const s of [${jsHook('status.save-state')},${jsHook('session.state')},${jsHook('preview.state')}])labelObserver.observe(document.querySelector(s),{childList:true,subtree:true});const indicator=document.querySelector(${jsHook('preview.progress')});new MutationObserver(()=>window.__progress.push(indicator.hidden)).observe(indicator,{attributes:true,attributeFilter:['hidden']});const observe=()=>{const f=document.querySelector(${jsHook('preview.frame')}),svg=f?.contentDocument?.querySelector('svg.page');if(f?.contentDocument)window.__deletionShades.push(f.contentDocument.querySelectorAll('[data-native-edit=range]').length);if(svg)window.__scales.push(svg.getBoundingClientRect().width/svg.width.baseVal.value);requestAnimationFrame(observe);};observe();})()`,
        );
        const edge = async (position, after) =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+32)+(${after}?n(at+40):0)!==${position})continue;const x=Number(v.getBigInt64(at+48,true))/4294967296+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296*(${after}?0.8:0.2),y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('No native edge');})()`,
            );
        // A source caret at the story's final Text boundary has AFTER_PREVIOUS affinity.
        await click('.cm-content');
        await caretAtOffset(b, inStory('Hello world.').indexOf('}'));
        await click(hook('selection.reveal-document'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection`,
            ),
        );
        check(
            !(await b.evaluate(
                `document.querySelector(${jsHook('status.notice')}).textContent.includes("No unique")`,
            )),
            'Exact source end reveals its real native stop',
        );

        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection`,
            ),
        );
        await b.key('Enter');
        try {
            await b.wait(
                () => app.snapshot().projection === inStory('Hello world.\n\n\\blankline{}'),
            );
        } catch (error) {
            console.log(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    notice: await b.evaluate(
                        `document.querySelector(${jsHook('status.notice')}).textContent`,
                    ),
                    native: await b.evaluate(
                        `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe()`,
                    ),
                }),
            );
            throw error;
        }
        await current();
        await b.type('Next');
        await b.wait(() => app.snapshot().projection === inStory('Hello world.\n\nNext'));
        await current();
        // Real input while native renders are deliberately delayed, a render request's and the
        // render a typed command's exchange carries. Structural intentions must remain ordered
        // behind literal input, with fresh stops.
        await b.evaluate(`(${installExchangeHold.toString()})()`);
        await b.evaluate(
            `(()=>{const send=window.fetch.bind(window);window.__exchangeHold=()=>new Promise(resolve=>setTimeout(resolve,120));window.fetch=async(...args)=>{const result=await send(...args);if(String(args[0])==='render')await new Promise(resolve=>setTimeout(resolve,120));return result;};})()`,
        );
        for (const letter of 'abcdef') await b.type(letter);
        for (let i = 0; i < 6; i++) await b.key('Backspace');
        await b.type('Z');
        try {
            await b.wait(() => app.snapshot().projection === inStory('Hello world.\n\nNextZ'));
            await current();
        } catch (e) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    notice: await b.evaluate(
                        `document.querySelector(${jsHook('status.notice')}).textContent`,
                    ),
                    native: await b.evaluate(
                        `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe()`,
                    ),
                }),
            );
            throw e;
        }
        check(
            await b.evaluate('window.__deletionShades.every(n=>n===0)'),
            'Collapsed deletion never flashes a selection highlight',
        );
        check(
            await b.evaluate('window.__statusLabels.length===0'),
            'Dirty/connection/preview labels do not redraw for each visual keystroke or deletion',
        );
        check(
            await b.evaluate(`!!document.querySelector(("footer "+${jsHook('preview.progress')}))`),
            'Activity stays in the bottom status bar',
        );
        check(
            await b.evaluate('window.__progress.filter(hidden=>!hidden).length<=1'),
            'Continuous input uses one steady activity indication',
        );
        check(
            await b.evaluate(
                'window.__scales.length>0&&window.__scales.every(n=>Math.abs(n-2)<0.01)',
            ),
            'Every visible publication has selected zoom before its first paint',
        );
        await history('undo');
        await history('redo');
        check(
            await b.evaluate('window.__scales.every(n=>Math.abs(n-2)<0.01)'),
            'Undo/Redo does not reset zoom',
        );
        await b.drag(await edge(6, false), await edge(11, true));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false`,
            ),
        );
        check(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll("[data-native-edit=range]").length>0`,
            ),
            'Same-line native selection remains visible after typing and history',
        );
        await b.screenshot(`/tmp/litryn-editor-refresh-${b.firefox ? 'firefox' : 'chrome'}.png`);
        console.log(
            JSON.stringify({
                browser: b.version,
                source: app.snapshot().projection,
                zoomStable: true,
                enter: true,
            }),
        );
    });
} finally {
    await app.close();
}
