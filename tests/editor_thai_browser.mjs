// Thai, Lao, Khmer and Burmese break between the words of their script's word list
// (docs/TEXT_COMPOSITION.md "Dictionary line breaking"), each list read the first time its text is
// composed: the browser engine fetches it then. A list that cannot be fetched leaves its text
// breaking only at spaces, warned once for its script (4066); back online, the engine asks again
// and the warning goes.
//
//   node tests/editor_thai_browser.mjs <worker> <browser> wasm
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { check, clickExample, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook } from './editor_hooks.mjs';

const [, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
check(route === 'wasm', 'Word lists are fetched by the browser engine');
const app = await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS);
const lists = () =>
    [...new Set(app.requested.filter((name) => name.endsWith('.words')))]
        .map((name) => name.split('.')[0])
        .sort();
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `performance.getEntriesByName('litryn-editable').length > 0`,
                );
            } catch {
                return false; // the page redirects once to its own path while loading
            }
        });
        const state = () => b.evaluate(`fetch('state').then((r) => r.json())`);
        // Composing first fetches the faces of four scripts and their word lists.
        const settled = async (test, tries = 4) => {
            let last;
            for (let i = 0; ; ++i) {
                try {
                    await b.wait(async () => {
                        last = await state();
                        return last.preview === 'current' && test(last);
                    });
                    return last;
                } catch (error) {
                    if (i + 1 >= tries) throw error;
                }
            }
        };
        await b.evaluate(`(() => { window.confirm = () => true; })()`);
        check(!lists().length, 'No word list is fetched before text needs one');

        // The Khmer list unreachable: Khmer breaks only at spaces, warned once.
        app.unreachable(/^khmr\./);
        const blank = (await state()).document;
        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.examples'));
        await clickExample(b, 'Thai line breaking');
        const offline = await settled(
            (s) => s.document !== blank && s.problems.some((p) => p.code === 4066),
        );
        check(
            offline.problems.filter((p) => p.code === 4066).length === 1 &&
                offline.problems.every((p) => p.code === 4066),
            `One warning, for Khmer: ${JSON.stringify(offline.problems)}`,
        );
        check(
            JSON.stringify(lists()) === '["khmr","laoo","mymr","thai"]',
            `Each script's list is asked for as its text is composed: ${lists()}`,
        );

        // Back online: the engine asks again, and the page renders with Khmer's words found.
        app.unreachable(null);
        await b.evaluate(`window.dispatchEvent(new Event('online'))`);
        await settled((s) => s.revision === offline.revision && !s.problems.length);
    });
    console.log(
        `PASS dictionary line breaking reads each script's word list on first use (${browser})`,
    );
} finally {
    await app.close();
}
process.exit(0);
