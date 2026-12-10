// The browser app reads each language's hyphenation patterns the first time its text hyphenates
// (TEXT_COMPOSITION "Packs on first use"), fetching the packs of the languages a document
// declares ahead of composing it: opening an English example fetches the English pack alone;
// choosing Danish in Properties › Composition while its pack cannot be fetched sets the text
// unhyphenated with a located warning (4042), without a reload; back online the engine asks again
// and the page renders with the Danish patterns. The Language list offers every language of the
// release by its name with what it gives, marking each held offline, and File › Keep All
// Languages Offline holds them all.
//
//   node tests/editor_language_packs_browser.mjs <worker> <browser> wasm
import path from 'node:path';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    check,
    clickExample,
    compositionReady,
    openComposition,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook } from './editor_hooks.mjs';

const [, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
check(route === 'wasm', 'Language packs are fetched on the browser-engine route');
const app = await launchBrowserEditor(path.resolve(process.env.LITRYN_BROWSER_ASSETS));
const packsAsked = () =>
    app.requested.filter((name) => name.endsWith('.hyph')).map((name) => name.split('.')[0]);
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
        // The page's state, as its own fetches reach the engine.
        const state = () => b.evaluate(`fetch('state').then((r) => r.json())`);
        const settled = async (test) => {
            let last;
            await b.wait(async () => {
                last = await state();
                return last.preview === 'current' && test(last);
            });
            return last;
        };
        await b.evaluate(`(() => { window.confirm = () => true; window.litrynLoaded = true; })()`);
        check((await state()).policies.hyphenation.length >= 2, 'The release lists its packs');
        check(!packsAsked().length, 'No pack is fetched before text needs one');

        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.examples'));
        await clickExample(b, 'English automatic breaks');
        const english = await settled((s) => s.usage?.automaticBreaks === 3);
        check(
            JSON.stringify([...new Set(packsAsked())]) === '["en-us"]',
            'Only the English pack is fetched for English text',
        );
        const original = english.revision;

        // Danish, its pack unreachable: set unhyphenated, warned where it stands.
        app.unreachable(/^da\./);
        await openComposition(b);
        const language = fieldControl('typography.language');
        await compositionReady(b, language);
        await b.clickElement(language);
        // The list is filled again, with its marks, each time the field is entered: every
        // language by its name and the tag it writes, with what it gives.
        const options = () =>
            b.evaluate(
                `Object.fromEntries([...document.getElementById(document.querySelector(${JSON.stringify(language)}).getAttribute('list')).options].map((o) => [o.value, o.label]))`,
            );
        let offered;
        await b.wait(async () => {
            offered = await options();
            return ['da', 'en', 'en-GB', 'de', 'ja', 'th'].every((tag) => tag in offered);
        });
        check(
            offered.de === 'German — de · hyphenation' &&
                offered['de-CH-1901'] ===
                    'German (Switzerland, 1901 spelling) — de-CH-1901 · hyphenation' &&
                offered.ja === 'Japanese — ja · no hyphenation' &&
                offered.th === 'Thai — th · no hyphenation · lines break between words' &&
                !('en-us' in offered),
            'The list offers each language by its name with what it gives',
        );
        await b.key('a', ['Control']);
        await b.type('da');
        await b.key('Enter');
        const offline = await settled(
            (s) => s.revision !== original && s.problems.some((p) => p.code === 4042),
        );
        check(
            offline.usage.automaticBreaks === 0 && !offline.problems.some((p) => p.code === 4041),
            'Danish without its pack is set unhyphenated with warning 4042, not 4041',
        );
        const danish = () => packsAsked().filter((tag) => tag === 'da').length;
        check(
            danish() === 2,
            'The Danish pack was fetched ahead of the composition, which then asked for it itself',
        );

        // Back online: the engine asks again and the page renders with Danish breaks.
        app.unreachable(null);
        await b.evaluate(`window.dispatchEvent(new Event('online'))`);
        const online = await settled(
            (s) => !s.problems.some((p) => p.code === 4042) && s.usage.unavailableLanguages === 0,
        );
        check(
            danish() === 3,
            'Once online the Danish pack was fetched ahead again, and the composition found it',
        );
        check(online.revision === offline.revision, 'Hyphenation arrives without a source change');
        check(await b.evaluate('window.litrynLoaded === true'), 'The page was not reloaded');

        // Held offline: the fetched packs are marked, then every pack after Keep All.
        const held = () => b.evaluate(`window.litrynLanguages.held()`);
        await b.wait(async () => (await held())?.held.includes('da.hyph'));
        await b.clickElement(language);
        await b.wait(() =>
            b.evaluate(
                `[...document.getElementById(document.querySelector(${JSON.stringify(language)}).getAttribute('list')).options].some((o) => o.value === 'da' && /held offline/.test(o.label))`,
            ),
        );
        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.keep-languages-offline'));
        // Every language's patterns and every script's word list.
        const all = [...online.policies.hyphenation, ...online.policies.words]
            .map((pack) => pack.name)
            .sort();
        await b.wait(async () => {
            const now = await held();
            return now?.keepAll && JSON.stringify([...now.held].sort()) === JSON.stringify(all);
        });
    });
    console.log(`PASS the browser app reads language packs on first use (${browser})`);
} finally {
    await app.close();
}
process.exit(0);
