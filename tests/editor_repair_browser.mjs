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
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${JSON.stringify(selector)}).disabled`),
            );
            await b.clickElement(selector);
        };
        await click('.cm-content');
        await b.key('a', ['Control']);
        const inStory = (text) => storySource('', text);
        await b.type(inStory('Hello \\strong{world}.'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello \\strong{world}.') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(() =>
            b.evaluate('document.querySelector("iframe").contentWindow.litrynPreview?.isActive()'),
        );
        await b.evaluate('void(window.__sourceDOM=document.querySelector(".cm-content"))');
        await caretToStoryEnd(b, inStory('Hello \\strong{world}.'));
        await b.key('ArrowLeft');
        await b.key('Backspace');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello \\strong{world.') &&
                app.snapshot().preview === 'outdated' &&
                app.snapshot().problems.length > 0,
        );
        await b.wait(() =>
            b.evaluate('!document.querySelector("iframe").contentWindow.litrynPreview.isActive()'),
        );
        check(
            await b.evaluate(
                '[...document.querySelector("iframe").contentDocument.querySelectorAll("svg.page foreignObject[data-glyphs] > canvas")].some(c=>c.getContext("2d").getImageData(0,0,c.width,c.height).data.some((v,i)=>i%4===3&&v>0))',
            ),
            'last good paint retained without authority',
        );
        await click('#problems-button');
        await b.screenshot(
            '/tmp/litryn-editor-problems-' + (b.firefox ? 'firefox' : 'chrome') + '.png',
        );
        const broken = app.snapshot().revision;
        await click('[data-command=undo]');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello \\strong{world}.') &&
                app.snapshot().preview === 'current',
        );
        await click('[data-command=redo]');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello \\strong{world.') &&
                app.snapshot().preview === 'outdated',
        );
        await b.wait(() => b.evaluate('document.activeElement.closest(".cm-editor")!==null'));
        await b.type('}');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello \\strong{world}.') &&
                app.snapshot().preview === 'current',
        );
        check(!app.snapshot().problems.length, 'repaired source clears current diagnostics');
        // A warning never blocks (LANGUAGE_12 §12): the preview stays current, and the problem
        // list shows it apart from errors.
        const repaired = app.snapshot().projection;
        // A line of its own first: Enter inside the options would accept a completion.
        await b.key('Home', ['Control']);
        await b.key('Enter');
        await b.key('ArrowUp');
        await b.type('\\style(spare, font-size: 14pt)');
        const warned = '\\style(spare, font-size: 14pt)\n' + repaired;
        await b.wait(
            () =>
                app.snapshot().projection === warned &&
                app.snapshot().preview === 'current' &&
                app.snapshot().problems.some((p) => p.code === 4002),
        );
        await b.wait(() =>
            b.evaluate(
                `/Problems · 1 warning$/.test(document.querySelector('#problems-button').textContent)`,
            ),
        );
        const listed = await b.evaluate(
            `[...document.querySelectorAll('#problem-list button[data-severity="warning"]')].map((e)=>e.textContent)`,
        );
        check(
            listed.length === 1 && /^Warning: No text uses this style/.test(listed[0]),
            JSON.stringify(listed),
        );
        // Typing may take an Undo step a key (Firefox types key by key); each leaves the source exact.
        for (let step = 0; step < 80 && app.snapshot().projection !== repaired; ++step) {
            const before = app.snapshot().projection;
            await click('[data-command=undo]');
            await b.wait(() => app.snapshot().projection !== before);
        }
        await b.wait(
            () =>
                app.snapshot().projection === repaired &&
                app.snapshot().preview === 'current' &&
                !app.snapshot().problems.length,
        );
        check(
            await b.evaluate('window.__sourceDOM===document.querySelector(".cm-content")'),
            'source editor remains mounted',
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                brokenRevision: broken,
                repairedRevision: app.snapshot().revision,
                undoRedoWhileBroken: true,
                source: app.snapshot().projection,
                exactRepair: true,
            }),
        );
    });
} finally {
    await app.close();
}
