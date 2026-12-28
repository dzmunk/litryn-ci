import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    awaitPublication,
} from './editor_browser_driver.mjs';
import { caretToStoryEnd, storySource } from './story_fixture.mjs';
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
        await awaitPublication(b);
        await b.evaluate('void(window.__sourceDOM=document.querySelector(".cm-content"))');
        await caretToStoryEnd(b, inStory('Hello \\strong{world}.'));
        await b.key('ArrowLeft');
        await b.key('Backspace');
        // The unclosed body closes at its paragraph's end and stands in (LANGUAGE "Problems and
        // their stand-ins"): the revision publishes, current, with the problem listed (1) and no
        // banner; the page paints it and stays active.
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello \\strong{world.') &&
                app.snapshot().preview === 'current' &&
                app.snapshot().problems.some((p) => p.code === 1),
        );
        await awaitPublication(b);
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('preview.stale')}).hidden`));
        check(
            await b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll("svg.page foreignObject[data-glyphs] canvas")].some(c=>c.getContext("2d").getImageData(0,0,c.width,c.height).data.some((v,i)=>i%4===3&&v>0))`,
            ),
            'the revision with a problem paints',
        );
        await click(hook('problems.toggle'));
        // The list holds the problem alone, and never says it has none. It names the object it is
        // about, whose closing brace \strong took, and says what is wrong and what the page shows
        // until it is repaired.
        await b.wait(() =>
            b.evaluate(
                `(()=>{const l=document.querySelector(${jsHook('problems.list')});return l.querySelectorAll(${jsHook('problem.item')}).length===1&&!l.textContent.includes('No current problems')})()`,
            ),
        );
        const said = await b.evaluate(
            `document.querySelector(${jsHook('problems.list', ` ${hook('problem.item')}`)}).textContent`,
        );
        check(
            said.startsWith('Text flow') &&
                said.includes('This is incomplete') &&
                said.includes('The page reads it as if it closed here.'),
            `the problem says what it is about and what stands: ${said}`,
        );
        await b.screenshot(
            '/tmp/litryn-editor-problems-' + (b.firefox ? 'firefox' : 'chrome') + '.png',
        );
        const broken = app.snapshot().revision;
        await click(hook('edit.undo'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello \\strong{world}.') &&
                app.snapshot().preview === 'current',
        );
        await click(hook('edit.redo'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello \\strong{world.') &&
                app.snapshot().preview === 'current' &&
                app.snapshot().problems.some((p) => p.code === 1),
        );
        // Redo puts the caret where it removed the brace, in the source pane; Edit › Redo never
        // took focus from it, so wait for the caret itself, not for focus.
        await b.wait(() =>
            b.evaluate(
                '(()=>{const s=getSelection();return document.activeElement.closest(".cm-editor")!==null&&s.isCollapsed&&!!s.anchorNode?.textContent.slice(0,s.anchorOffset).endsWith("world")})()',
            ),
        );
        await b.type('}');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello \\strong{world}.') &&
                app.snapshot().preview === 'current',
        );
        check(!app.snapshot().problems.length, 'repaired source clears current diagnostics');
        // A warning never blocks (LANGUAGE §12): the preview stays current, and the problem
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
                `/^1 warning$/.test(document.querySelector(${jsHook('problems.toggle')}).textContent)`,
            ),
        );
        const listed = await b.evaluate(
            `[...document.querySelectorAll(${jsHook('problems.list', ` ${hook('problem.item')}[data-severity="warning"]`)})].map((e)=>e.textContent)`,
        );
        check(
            listed.length === 1 &&
                listed[0].startsWith('Warning Style spare Line 1') &&
                listed[0].includes('No text or object uses this style'),
            JSON.stringify(listed),
        );
        // Typing may take an Undo step a key (Firefox types key by key); each leaves the source exact.
        for (let step = 0; step < 80 && app.snapshot().projection !== repaired; ++step) {
            const before = app.snapshot().projection;
            await click(hook('edit.undo'));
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
