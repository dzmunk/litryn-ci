// The page does everything (EDITOR_APP "Commands at the caret"): each structure the Insert menu
// and its keys make is inserted from the caret on the page, right after a key typed there, with
// no refusal and no wait asked of the person. The command waits for the typed key to land and
// acts at the revision it lands on; the text typed and the structure are both in the source, the
// caret is back on the page, and Undo restores the bytes.
// argv: worker, browser, route (native or wasm).
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    sourceTextPoint,
    answerAsks,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
const source = String.raw`\style(basic,font-family:"Tinos",font-size:12pt,language:"en-us")
\document(style:basic)
\paginate(text,width:5in,margin:(top:0.5in,bottom:0.5in)){
First paragraph has words.

Second paragraph.
}
`;
// Each insert: its menu item (or keys), what is typed right after it, and what the source then holds
// round the typed Q.
const INSERTS = [
    [
        'heading by key',
        { keys: ['1', ['Control', 'Alt']] },
        /\\heading\{First paragraph has words\.Q\}/,
    ],
    [
        'list',
        { item: hook('insert.list') },
        /\\list\{\n  \\item\{First paragraph has words\.Q\}\n\}/,
    ],
    [
        'numbered list',
        { item: hook('insert.numbered-list') },
        /\\list\(kind: numbered\)\{\n  \\item\{First/,
    ],
    ['quote', { item: hook('insert.quote') }, /\\quote\{First paragraph has words\.Q\}/],
    ['footnote by key', { keys: ['f', ['Control', 'Alt']] }, /words\.Q\\footnote\{\}/],
    ['endnote', { item: hook('menu.endnote') }, /words\.Q\\endnote\{\}/],
    ['endnotes', { item: hook('menu.endnotes') }, /words\.Q\n\\endnotes\n/],
    [
        'table',
        { item: hook('menu.table'), prompt: '2 x 2' },
        /words\.Q\n\n\\table\(header-rows: 1\)\{/,
    ],
    ['maths', { item: hook('menu.math') }, /words\.Q\\\(\\\)/],
    ['equation', { item: hook('menu.equation') }, /words\.Q\n\n\\equation\{\}/],
    // The next letter stands behind the tab.
    ['tab', { item: hook('menu.tab'), typed: '!' }, /words\.Q\\tab!\n/],
    ['code', { item: hook('insert.code'), select: true }, /words\.\\verb\{Q\}/],
    // A title opens the text, the caret in it; a date is written as text unless it updates.
    ['title', { item: hook('menu.title') }, /\{\n\\title\{\}\n\nFirst paragraph has words\.Q/],
    [
        'date',
        { item: hook('menu.date'), then: hook('date.insert'), typed: '!' },
        /words\.Q[A-Z][a-z]+ \d{1,2}, \d{4}!\n/,
    ],
];
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector, { y: 10 });
        };
        // The session's state as the page reads it: its source and whether its preview is current.
        let last = { projection: '', preview: '' };
        const read = async () => {
            const s = await b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
            last = { projection: Buffer.from(s.source, 'base64').toString(), preview: s.preview };
            return last;
        };
        const until = (test, ms) =>
            b.wait(async () => {
                try {
                    return test(await read());
                } catch {
                    return false;
                }
            }, ms);
        stage = 'open';
        const file = path.join(b.downloadDir, 'page-inserts.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until((s) => s.projection.includes('First paragraph') && s.preview === 'current');
        const original = last.projection;
        await openSourcePane(b);
        // The page holds the keyboard with its caret. A caret alone may be the one an Undo left
        // there while the keyboard is in Source.
        const pageCaret = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')});return document.activeElement===f&&!!f.contentWindow.litrynPreview?.selectionState().nativeSelection&&f.contentDocument.activeElement?.getAttribute('aria-label')==='Committed native text input';})()`,
            );
        const notice = () =>
            b.evaluate(
                `(()=>{const n=document.querySelector(${jsHook('status.notice')});return n.hidden?'':n.dataset.kind+': '+n.textContent})()`,
            );
        for (const [name, how, expected] of INSERTS) {
            stage = name;
            // The caret after "words." on the page: placed in Source, then shown on the page.
            await b.clickAt(sourceTextPoint('words.', 5, true));
            await click(hook('selection.reveal-document'));
            await b.wait(pageCaret);
            if (how.prompt) await b.evaluate(answerAsks(how.prompt));
            // A key typed on the page, and the command at once: it waits for the key to land.
            await b.type('Q');
            if (how.select) {
                // A selection is made once the key has landed: Shift+Left selects it.
                await until((s) => s.projection.includes('words.Q') && s.preview === 'current');
                await b.wait(pageCaret);
                await b.key('ArrowLeft', ['Shift']);
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection?.collapsed===false`,
                    ),
                );
            }
            if (how.keys) await b.key(how.keys[0], how.keys[1]);
            else {
                await click(hook('menu.insert'));
                await click(how.item);
                if (how.then) await click(how.then);
                if (how.typed) await b.type(how.typed);
            }
            await until((s) => expected.test(s.projection), 15000).catch(async () => {
                throw Error(
                    `${name}: the source reads ${JSON.stringify(last.projection.slice(80, 260))}; the notice says ${await notice()}`,
                );
            });
            const said = await notice();
            check(!/^refusal/.test(said), `${name}: no refusal (${said})`);
            await until((s) => s.preview === 'current');
            await b.wait(pageCaret);
            console.log(`PASS ${name} from the page caret right after typing`);
            // Undo the structure and the key: the bytes are restored.
            for (let i = 0; i < 4 && (await read()).projection !== original; ++i) {
                await click(hook('edit.undo'));
                await until((s) => s.preview === 'current');
            }
            check(last.projection === original, `${name}: Undo restores the bytes`);
        }
        console.log('PASS each structure is inserted from the page caret right after typing');
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
