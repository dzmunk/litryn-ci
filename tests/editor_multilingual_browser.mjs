// The browser app sets each script in its family (LANGUAGE "Selection"): opening the Multilingual
// text example fetches Source Serif 4 and Noto Serif Thai, which its list names, and the release
// fallback families its text needs, and no other, and composes with no problem; Dependencies lists
// each fallback family with the characters it sets, and not the families the list names; Edit
// Style's Font family writes a list from commas; Han text whose language names no region is warned
// of (4067), and the warning goes when the language is back.
//
//   node tests/editor_multilingual_browser.mjs <worker> <browser> wasm
import fs from 'node:fs';
import path from 'node:path';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    check,
    clickExample,
    closeEditStyle,
    openEditStyle,
    resetStyleField,
    setStyleField,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

const [, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
check(route === 'wasm', 'Fallback faces are fetched on the browser-engine route');
const app = await launchBrowserEditor(path.resolve(process.env.LITRYN_BROWSER_ASSETS));
const manifests = ['catalogue', 'fallback'].map(
    (name) => JSON.parse(fs.readFileSync(`dependencies/fonts/${name}.json`, 'utf8')).families,
);
// The faces fetched, by the served file's stem (`catalogue-NotoSerifThai-Variable`).
const facesAsked = () => [
    ...new Set(
        app.requested
            .filter((name) => name.startsWith('catalogue-') && !name.endsWith('.txt'))
            .map((name) => name.split('.')[0]),
    ),
];
const stems = (...families) => [
    ...new Set(
        manifests
            .flat()
            .filter((family) => families.includes(family.family))
            .flatMap((family) =>
                family.faces.map((face) => 'catalogue-' + face.file.split('.')[0]),
            ),
    ),
];
const same = (a, b) => JSON.stringify([...a].sort()) === JSON.stringify([...b].sort());
const fallback = [
    'Noto Serif Armenian',
    'Noto Serif Georgian',
    'Noto Serif Hebrew',
    'Noto Sans Arabic',
    'Noto Serif Devanagari',
    'Noto Serif CJK',
];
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
        // Composing first fetches the faces, the CJK collection 57 MB: up to a minute.
        const settled = async (test, tries = 8) => {
            let last;
            for (let i = 0; ; ++i) {
                try {
                    await b.wait(async () => {
                        last = await state();
                        return test(last);
                    });
                    return last;
                } catch (error) {
                    if (i + 1 >= tries) throw error;
                }
            }
        };
        const source = () => b.evaluate(`fetch('source').then((r) => r.text())`);
        check(!facesAsked().length, 'No face is fetched before the text needs one');

        // Opening an example over the starter document asks to discard it.
        await b.evaluate(`(() => { window.confirm = () => true; })()`);
        const blank = (await state()).document;
        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.examples'));
        await clickExample(b, 'Multilingual text');
        const started = Date.now();
        const opened = await settled(
            (s) => s.document !== blank && s.preview === 'current' && s.phase === 0,
        );
        const seconds = (Date.now() - started) / 1000;
        check(
            same(facesAsked(), stems('Source Serif 4', 'Noto Serif Thai', ...fallback)),
            `The listed families and the fallback the text needs are fetched, and no other: ${facesAsked()}`,
        );
        check(!opened.problems.length, 'The example composes with no problem');
        console.log(`multilingual example composed in ${seconds.toFixed(1)} s, faces fetched`);

        // Dependencies lists each fallback family with the characters it sets.
        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.dependencies'));
        const rows = async () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('dependencies.list', ' [data-fallback]')})].map((r) => [r.dataset.fallback, r.querySelector('p').textContent])`,
            );
        await b.wait(async () => (await rows()).length === fallback.length);
        const listed = await rows();
        check(
            same(
                listed.map(([family]) => family),
                fallback,
            ) && listed.every(([, text]) => /^Sets \d+ characters? /.test(text)),
            `Dependencies lists each fallback family and what it sets: ${JSON.stringify(listed)}`,
        );
        check(
            listed.find(([family]) => family === 'Noto Serif Hebrew')[1].includes('ולםש'),
            'The Hebrew row names its characters',
        );
        await b.evaluate(`document.querySelector(${jsHook('dependencies.close')}).click()`);

        // Font family writes a list from commas, one edit, in the document's style.
        await openEditStyle(b, '#document');
        await setStyleField(b, 'font-family', 'Literata, Noto Serif Thai');
        const listedEdit = await settled(
            (s) => s.revision !== opened.revision && s.preview === 'current' && s.phase === 0,
        );
        check(
            /\\document\(font-family: \["Literata", "Noto Serif Thai"\]/.test(await source()) &&
                !listedEdit.problems.length,
            'Font family writes the list, and the text composes in it',
        );

        // Han text whose language names no region is warned of (4067), until it has one again.
        await openEditStyle(b, 'traditional');
        await resetStyleField(b, 'language');
        const warned = await settled(
            (s) =>
                s.revision !== listedEdit.revision &&
                s.preview === 'current' &&
                s.problems.some((p) => p.code === 4067),
        );
        await setStyleField(b, 'language', 'zh-Hant');
        await settled(
            (s) =>
                s.revision !== warned.revision &&
                s.preview === 'current' &&
                !s.problems.some((p) => p.code === 4067),
        );
        await closeEditStyle(b);
    });
} finally {
    await app.close();
}
console.log('multilingual journey: passed');
