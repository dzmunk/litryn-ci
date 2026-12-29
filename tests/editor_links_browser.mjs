// Links as a word processor makes them (EDITING "Links"): Ctrl+K over words of two paragraphs, one
// of them marked, asks for the address in the editor's dialog and links the words of each, a web
// address known without its scheme; the next letter stands behind the last link, and the links are
// one Undo and one Redo. In a link the same key shows that link's target to be changed, and Remove
// Link of the Insert menu leaves its words as they were. What is neither an address nor an id
// writes nothing: the dialog shows it again and says what to enter. In Source the words selected are
// linked too, the keyboard back there and the caret behind the link. Every other byte stays as it
// was.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitPublication,
    awaitShownPage,
    openSourcePane,
    sourceTextPoint,
    withEditorBrowser,
    wordPlaces,
} from './editor_browser_driver.mjs';
import { hook, jsFieldControl, jsHook } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
              ),
          });
const words = ['Start', 'One', 'two', 'three.', 'Four', 'five.'];
const holding = (
    text,
) => String.raw`\document(width: 6in, height: 5in, margin: 0.5in, font-size: 14pt)
\paginate(story){
-- the target
\heading(start){Start}

${text}
}
`;
const source = holding('One \\emph{two} three.\n\nFour five.');
const address = '\\link("https://www.example.org")';
const linked = holding(`One ${address}{\\emph{two} three.}\n\n${address}{Four} five.`);
const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const bytes = async () => {
            const read = `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return (await r.json()).source})()`;
            return Buffer.from(await b.evaluate(read), 'base64').toString();
        };
        const notice = () =>
            b.evaluate(`document.querySelector(${jsHook('status.notice')})?.textContent ?? ''`);
        const until = async (expected) => {
            await b
                .wait(async () => (await bytes()) === expected)
                .catch(async (error) => {
                    throw Error(
                        `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}, notice ${JSON.stringify(await notice())}`,
                    );
                });
            await awaitPublication(b);
        };
        const collapsed = (wanted) =>
            b.wait(
                async () =>
                    (await b.evaluate(
                        `${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection?.collapsed`,
                    )) === wanted,
            );
        const caretIn = async (word) => {
            const { start } = (await wordPlaces(b, words))[word];
            await b.click(start.x, start.y);
            await collapsed(true);
        };
        const target = `document.querySelector(${jsFieldControl('ask.value')})`;
        const asks = `!!document.querySelector(${jsHook('ask.dialog')})?.open`;
        /** Ctrl+K, its dialog showing `shown`, answered with `typed`. */
        const link = async (shown, typed) => {
            await b.key('k', [ctrl]);
            await b.wait(() => b.evaluate(asks));
            assert.equal(
                await b.evaluate(`${target}.value`),
                shown,
                `${stage}: the dialog's first value`,
            );
            await b.key('a', [ctrl]);
            await b.type(typed);
            await b.key('Enter');
        };

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await awaitShownPage(b);
        await b.evaluate('window.confirm=()=>true');
        const file = path.join(b.downloadDir, 'links.litryn');
        await fs.writeFile(file, source);
        await b.files(hook('file.open-input'), [file]);
        await until(source);

        stage = 'words of two paragraphs, one of them marked, linked by Ctrl+K';
        const places = await wordPlaces(b, words);
        await b.drag(places.two.start, places.Four.end);
        await collapsed(false);
        await link('https://', 'www.example.org');
        await until(linked);
        await collapsed(true);
        await b.type('x');
        await until(linked.replace('{Four}', '{Four}x'));
        await b.key('z', [ctrl]);
        await until(linked);
        await b.key('z', [ctrl]);
        await until(source);
        await b.key('y', [ctrl]);
        await until(linked);

        stage = 'in a link Ctrl+K shows its address and changes that link alone';
        await caretIn('Four');
        await link('https://www.example.org', 'start');
        const both = holding(`One ${address}{\\emph{two} three.}\n\n\\link(start){Four} five.`);
        await until(both);

        stage = 'what is no address and no id writes nothing and is shown again with what to enter';
        await caretIn('Four');
        await link('start', 'example.org/page');
        await b.wait(() => b.evaluate(`${asks}&&${target}.matches('[aria-invalid]')`));
        const again = await b.evaluate(
            `({value:${target}.value,why:document.getElementById(${target}.getAttribute('aria-describedby')).textContent})`,
        );
        assert.equal(again.value, 'example.org/page', 'what was typed is not lost');
        assert.ok(again.why.includes('https://example.org'), again.why);
        assert.equal(await bytes(), both, 'the document is as it was');
        await b.key('Escape');
        await b.wait(async () => !(await b.evaluate(asks)));

        stage = 'Remove Link of the Insert menu leaves the words, their mark and all';
        await caretIn('three.');
        await b.clickElement(hook('menu.insert'));
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('menu.remove-link')}).disabled`),
        );
        await b.clickElement(hook('menu.remove-link'));
        await until(holding('One \\emph{two} three.\n\n\\link(start){Four} five.'));

        stage = 'words selected in Source are linked, and the next letter comes behind the link';
        await openSourcePane(b);
        await b.clickAt(sourceTextPoint('five.'));
        for (let i = 0; i < 4; ++i) await b.key('ArrowRight', ['Shift']);
        await link('https://', 'mail@example.org');
        const mail = '\\link("mailto:mail@example.org"){five}';
        await until(holding(`One \\emph{two} three.\n\n\\link(start){Four} ${mail}.`));
        await b.wait(() =>
            b.evaluate(`document.querySelector('.cm-content').contains(document.activeElement)`),
        );
        await b.type('x');
        await until(holding(`One \\emph{two} three.\n\n\\link(start){Four} ${mail}x.`));

        assert.deepEqual(b.errors, []);
        console.log(
            `PASS words of two paragraphs linked from the page, one link's target changed, one taken away, a word linked in Source: exact bytes, one Undo and one Redo; what is no address refused with what to enter (${route}, ${browser})`,
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
