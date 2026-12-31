import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    closeSourcePane,
    awaitPublication,
} from './editor_browser_driver.mjs';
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
        await awaitPublication(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        const initial = {
            revision: app.snapshot().revision,
            publication: app.snapshot().publication,
            steps: app.snapshot().steps,
        };
        const snap = async (name) =>
            b.screenshot(
                `/tmp/litryn-editor-shell-${b.firefox ? 'firefox' : 'chrome'}-${name}.png`,
            );
        const fits = () =>
            b.evaluate(
                `document.documentElement.scrollWidth<=innerWidth&&document.querySelector(${jsHook('workspace.main')}).getBoundingClientRect().height>100`,
            );
        check(await fits(), 'Desktop layout fits');
        await snap('1440');
        // A document opens at Fit Page, and its page stays whole in its pane as Source closes and
        // opens and the window changes.
        const wholePage = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument,p=d.querySelector('svg.page'),[w,h]=['width','height'].map((side)=>Number(p.getAttribute(side))),fit=Math.min((f.clientWidth-48)/w,(f.clientHeight-48)/h),shown=p.getBoundingClientRect().width/w;return{fits:Math.abs(shown-fit)<0.002&&d.documentElement.scrollWidth<=f.clientWidth,shown,fit,list:document.querySelector(${jsHook('view.zoom')}).value}})()`,
            );
        const staysWhole = async (when) => {
            await b.wait(async () => (await wholePage()).fits).catch(() => {});
            const now = await wholePage();
            check(now.fits && now.list === 'page', `${when}: ${JSON.stringify(now)}`);
        };
        await staysWhole('The page is whole beside Source');
        // The menu and the live Source pane follow the same per-workspace choice.
        const toggleWrap = async () => {
            await click(hook('menu.view'));
            await click(hook('view.wrap-source'));
        };
        const wraps = async (expected) => {
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector('.cm-content').cmTile.root.view.lineWrapping===${expected}`,
                ),
            );
            await click(hook('menu.view'));
            const checked = await b.evaluate(
                `document.querySelector(${jsHook('view.wrap-source')}).getAttribute('aria-checked')`,
            );
            check(checked === String(expected), 'Wrap Lines in Source reports the current choice');
            await b.key('Escape');
        };
        await wraps(true);
        await toggleWrap();
        await wraps(false);
        await click(hook('view.workspace-write'));
        await openSourcePane(b); // Write opens with the page alone.
        await wraps(true);
        await click(hook('view.workspace-design'));
        await wraps(false);
        await toggleWrap();
        await wraps(true);
        await closeSourcePane(b);
        await staysWhole('The page is whole with Source closed');
        await b.viewport(1100, 700);
        await staysWhole('The page is whole in a smaller window');
        await openSourcePane(b);
        await staysWhole('The page is whole beside Source in a smaller window');
        await b.viewport(1440, 900);
        await staysWhole('The page is whole in the first window again');
        // At 1280 wide the Text toolbar's Size and Leading show their whole values and the
        // Properties summary keeps its words.
        await b.viewport(1280, 800);
        const whole = (field) =>
            `(()=>{const f=document.querySelector(${field});const i=f?.matches('input')?f:f?.querySelector('input');if(!i||!i.getClientRects().length)return null;const s=getComputedStyle(i),c=document.createElement('canvas').getContext('2d');c.font=s.font;const text=i.value||i.placeholder;return text?c.measureText(text).width<=i.clientWidth-parseFloat(s.paddingLeft)-parseFloat(s.paddingRight)+0.5:null})()`;
        for (const [name, field] of [
            ['Size', jsHook('toolbar.size')],
            ['Leading', jsHook('toolbar.leading')],
        ]) {
            await b.wait(async () => (await b.evaluate(whole(field))) !== null);
            check(
                await b.evaluate(whole(field)),
                `The Text toolbar's ${name} value shows whole at 1280`,
            );
        }
        const summary = `(()=>{const e=document.querySelector(${jsHook('properties.summary')});return !e||!e.getClientRects().length||e.scrollWidth<=e.clientWidth})()`;
        check(await b.evaluate(summary), 'The Properties summary keeps its words at 1280');
        await b.viewport(1440, 900);
        await click(hook('view.splitter'));
        await b.key('ArrowRight');
        check(
            (await b.evaluate(
                `document.querySelector(${jsHook('view.splitter')}).getAttribute("aria-valuenow")`,
            )) === '47',
            'Keyboard splitter moves two percent',
        );
        await openSourcePane(b);
        await b.evaluate(`document.querySelector('.cm-content').focus()`);
        const keyboardIn = () =>
            b.evaluate(
                `document.activeElement===document.querySelector(${jsHook('preview.frame')})?'page':document.querySelector('.cm-content').contains(document.activeElement)?'source':'elsewhere'`,
            );
        await b.key('F6');
        check((await keyboardIn()) === 'page', 'F6 moves the keyboard to the page');
        await snap('document');
        await b.key('F6');
        check((await keyboardIn()) === 'source', 'F6 returns the keyboard to the source pane');
        await closeSourcePane(b);
        await b.key('F6');
        check(
            (await b.evaluate(
                `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane`,
            )) === 'open' && (await keyboardIn()) === 'source',
            'F6 opens a closed source pane',
        );
        await b.key('f', ['Control']);
        check(
            await b.evaluate(`!!document.querySelector(${jsHook('search.panel')})`),
            'Source Find opens',
        );
        await b.key('Escape');
        await snap('source');
        await openSourcePane(b);
        await b.viewport(1024, 768);
        check(await fits(), '1024 layout fits');
        await snap('1024');
        const pageWidthNow = () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector("svg.page").getBoundingClientRect().width`,
            );
        await click(hook('view.fit-width'));
        await b.evaluate(`document.querySelector(${jsHook('view.zoom')}).focus()`);
        await b.key('Home');
        // Down the list to 100%, then to 200%: each key is one zoom.
        const zoomTo = async (value) => {
            for (
                let i = 0;
                i < 12 &&
                (await b.evaluate(`document.querySelector(${jsHook('view.zoom')}).value`)) !==
                    value;
                i++
            )
                await b.key('ArrowDown');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('view.zoom')}).value===${JSON.stringify(value)}`,
                ),
            );
        };
        // The page's width once a zoom has painted: the same in two frames.
        const settledWidth = async () => {
            let last = -1,
                width = 0;
            await b.wait(async () => {
                width = await pageWidthNow();
                const same = width > 0 && width === last;
                last = width;
                return same;
            });
            return width;
        };
        await zoomTo('1');
        const pageWidth = await settledWidth();
        await zoomTo('2');
        const zoomed = await settledWidth();
        check(
            Math.abs(zoomed - pageWidth * 2) < 1,
            `Document 200% zoom scales native viewport only: ${pageWidth} at 100%, ${zoomed} at 200%`,
        );
        await snap('document-200-percent');
        check(await fits(), 'Document zoom keeps shell usable');
        await click(hook('view.fit-width'));
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('view.zoom')}).value==="width"`),
        );
        const fitted = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentDocument.querySelector('svg.page').getBoundingClientRect().width;return Math.abs(w-(f.clientWidth-48))<1;})()`,
            );
        check(await fitted(), 'Fit width replaces fixed 200% zoom and reports automatic mode');
        await click(hook('view.splitter'));
        await b.key('ArrowRight');
        await b.wait(fitted);
        await b.viewport(1440, 900);
        await b.wait(fitted);
        await closeSourcePane(b);
        await b.wait(fitted);
        await openSourcePane(b);
        await b.wait(fitted);
        await click(hook('view.fit-width'));
        await b.evaluate(`document.querySelector(${jsHook('view.zoom')}).focus()`);
        await b.key('Home');
        await zoomTo('1');
        check(
            await b.evaluate(
                `document.querySelector(${jsHook('view.fit-width')}).getAttribute("aria-pressed")==="false"`,
            ),
            'Fixed zoom exits fit-width mode',
        );
        await b.viewport(1024, 768);
        check(
            Math.abs(
                (await b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector("svg.page").getBoundingClientRect().width`,
                )) - pageWidth,
            ) < 1,
            'Fixed 100% stays fixed after resize',
        );
        console.log(
            'UNRUN: browser-chrome 200% UI zoom; injected content key events do not activate browser chrome zoom. Narrow viewport and document zoom are separate tested controls.',
        );
        await b.viewport(720, 450);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane==="open"&&document.querySelector(${jsHook('preview.pane')}).getBoundingClientRect().width===0`,
            ),
        );
        check(await fits(), 'Narrow single pane fits');
        await snap('narrow');
        await closeSourcePane(b);
        check(await fits(), 'Narrow document fits');
        check(
            await b.evaluate(`(()=>{
            const rail=document.querySelector(${jsHook('tool.palette')}).getBoundingClientRect();
            const tools=[...document.querySelector(${jsHook('tool.palette')}).querySelectorAll('button')].map(e=>e.getBoundingClientRect());
            return new Set(tools.map(t=>t.left)).size===2 && tools.every(t=>t.width>0 && t.top>=rail.top && t.bottom<=rail.bottom);
        })()`),
            'A short canvas shows every tool in two columns',
        );
        await snap('narrow-document');
        await click(hook('about.open'));
        check(
            await b.evaluate(`document.querySelector(${jsHook('about.dialog')}).open`),
            'About dialog opens',
        );
        await b.key('Escape');
        check(
            app.snapshot().revision === initial.revision && app.snapshot().steps === initial.steps,
            'Viewport and shell controls perform zero source/history work',
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                keyboardSplitter: true,
                paneFocus: true,
                find: true,
                viewportOnly: true,
                screenshots: 7,
            }),
        );
    });
} finally {
    await app.close();
}
