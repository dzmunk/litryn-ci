import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, chooseSplit } from './editor_browser_driver.mjs';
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
        await b.wait(() =>
            b.evaluate('document.querySelector("iframe").contentWindow.litrynPreview?.isActive()'),
        );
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
                'document.documentElement.scrollWidth<=innerWidth&&document.querySelector("#workspace").getBoundingClientRect().height>100',
            );
        check(await fits(), 'Desktop layout fits');
        await snap('1440');
        await click('#splitter');
        await b.key('ArrowRight');
        check(
            (await b.evaluate(
                'document.querySelector("#splitter").getAttribute("aria-valuenow")',
            )) === '47',
            'Keyboard splitter moves two percent',
        );
        await click('[data-mode=source]');
        await b.key('F6');
        check(
            (await b.evaluate('document.querySelector("#workspace").dataset.mode')) === 'document',
            'F6 reveals hidden document pane',
        );
        await snap('document');
        await b.key('F6');
        check(
            (await b.evaluate('document.querySelector("#workspace").dataset.mode')) === 'source',
            'F6 reveals source pane',
        );
        await b.key('f', ['Control']);
        check(await b.evaluate('!!document.querySelector(".cm-search")'), 'Source Find opens');
        await b.key('Escape');
        await snap('source');
        await click('[data-mode=split]');
        await b.viewport(1024, 768);
        check(await fits(), '1024 layout fits');
        await snap('1024');
        const pageWidth = await b.evaluate(
            'document.querySelector("iframe").contentDocument.querySelector("svg.page").getBoundingClientRect().width',
        );
        await click('[data-command=fit]');
        await b.evaluate('document.querySelector("#zoom").focus()');
        await b.key('Home');
        for (let i = 0; i < 6; i++) await b.key('ArrowDown');

        await b.wait(() => b.evaluate('document.querySelector("#zoom").value==="2"'));
        const zoomed = await b.evaluate(
            'document.querySelector("iframe").contentDocument.querySelector("svg.page").getBoundingClientRect().width',
        );
        check(
            Math.abs(zoomed - pageWidth * 2) < 1,
            'Document 200% zoom scales native viewport only',
        );
        await snap('document-200-percent');
        check(await fits(), 'Document zoom keeps shell usable');
        await click('[data-command=fit]');
        await b.wait(() => b.evaluate('document.querySelector("#zoom").value==="fit"'));
        const fitted = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector('iframe'),w=f.contentDocument.querySelector('svg.page').getBoundingClientRect().width;return Math.abs(w-(f.clientWidth-48))<1;})()`,
            );
        check(await fitted(), 'Fit width replaces fixed 200% zoom and reports automatic mode');
        await click('#splitter');
        await b.key('ArrowRight');
        await b.wait(fitted);
        await b.viewport(1440, 900);
        await b.wait(fitted);
        await click('[data-mode=document]');
        await b.wait(fitted);
        await click('[data-mode=split]');
        await b.wait(fitted);
        await click('[data-command=fit]');
        await b.evaluate('document.querySelector("#zoom").focus()');
        await b.key('Home');
        for (let i = 0; i < 3; i++) await b.key('ArrowDown');
        await b.wait(() => b.evaluate('document.querySelector("#zoom").value==="1"'));
        check(
            await b.evaluate(
                'document.querySelector("[data-command=fit]").getAttribute("aria-pressed")==="false"',
            ),
            'Fixed zoom exits fit-width mode',
        );
        await b.viewport(1024, 768);
        check(
            Math.abs(
                (await b.evaluate(
                    'document.querySelector("iframe").contentDocument.querySelector("svg.page").getBoundingClientRect().width',
                )) - pageWidth,
            ) < 1,
            'Fixed 100% stays fixed after resize',
        );
        console.log(
            'UNRUN: browser-chrome 200% UI zoom; injected content key events do not activate browser chrome zoom. Narrow viewport and document zoom are separate tested controls.',
        );
        await b.viewport(720, 450);
        await b.wait(() =>
            b.evaluate('document.querySelector("#workspace").dataset.mode==="source"'),
        );
        check(await fits(), 'Narrow single pane fits');
        await snap('narrow');
        await click('[data-mode=document]');
        check(await fits(), 'Narrow document fits');
        await snap('narrow-document');
        await click('[data-command=about]');
        check(await b.evaluate('document.querySelector("#about").open'), 'About dialog opens');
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
