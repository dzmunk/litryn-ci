// Trusted source Find/Replace UI; all replacements use the production source route.
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, openSourcePane } from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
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
        const original = app.snapshot().projection,
            inStory = (text) => original.replace('{\n\n}', `{\n${text}\n}`),
            source = inStory('alpha Alpha alphabet alpha');
        await click('.cm-content');
        await caretAtOffset(b, original.indexOf('{\n\n}') + 2);
        await b.type('alpha Alpha alphabet alpha');
        await b.wait(
            () => app.snapshot().projection === source && app.snapshot().preview === 'current',
        );
        const before = app.snapshot();
        await b.key('f', ['Control']);
        check(
            (await b.evaluate(
                `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane`,
            )) === 'open',
            'Find keeps the source pane beside the page',
        );
        await b.type('alpha');
        const count = () =>
            b.evaluate(`document.querySelector(${jsHook('search.count')}).textContent`);
        check((await count()) === '4 matches', 'Case-insensitive literal match count');
        await b.key('Enter');
        check((await count()) === '1 of 4', 'Enter selects next wrapped match');
        await b.key('Enter', ['Shift']);
        check((await count()) === '4 of 4', 'Shift Enter selects previous wrapped match');
        await click(hook('search.match-case'));
        check((await count()) === '3 of 3', 'Case toggle preserves exact current match');
        await click(hook('search.whole-word'));
        check((await count()) === '2 of 2', 'Whole-word toggle excludes alphabet');
        await click(hook('search.text'));
        await b.key('a', ['Control']);
        await b.type('missing');
        check((await count()) === 'No matches', 'Missing query is explicit');
        check(
            await b.evaluate(`document.querySelector(${jsHook('search.next')}).disabled`),
            'No-match navigation disabled',
        );
        await b.key('a', ['Control']);
        await b.type('alpha');
        check(
            app.snapshot().revision === before.revision &&
                app.snapshot().steps === before.steps &&
                app.snapshot().highWater === before.highWater,
            'Find performs no source/history commands',
        );
        await click(`${hook('search.panel')} summary`);
        await click(hook('search.replacement'));
        await b.type('omega');
        await b.screenshot(`/tmp/litryn-editor-find-${b.firefox ? 'firefox' : 'chrome'}.png`);
        await click(hook('search.replace-all'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('omega Alpha alphabet omega') &&
                app.snapshot().preview === 'current',
        );
        check(app.snapshot().steps === before.steps + 1, 'Replace all is one native history step');
        await click(hook('search.close'));
        check(
            await b.evaluate(`!document.querySelector(${jsHook('search.panel')})`),
            'Close removes panel',
        );
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().projection === source && app.snapshot().preview === 'current',
        );
        await b.key('f', ['Control']);
        await b.viewport(720, 450);
        check(
            await b.evaluate('document.documentElement.scrollWidth<=innerWidth'),
            'Search fits narrow source pane',
        );
        await b.key('Escape');
        check(
            await b.evaluate(`!document.querySelector(${jsHook('search.panel')})`),
            'Escape closes panel and returns to source',
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                find: true,
                matchCount: true,
                caseWord: true,
                replaceAllSharedUndo: true,
                narrow: true,
            }),
        );
    });
} finally {
    await app.close();
}
