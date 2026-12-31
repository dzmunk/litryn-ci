// The page does everything (EDITOR_APP "Commands at the caret"): each structure the Insert menu
// and its keys make is inserted from the caret on the page, right after a key typed there, with
// no refusal and no wait asked of the person. The command waits for the typed key to land and
// acts at the revision it lands on; the text typed and the structure are both in the source, the
// caret is back on the page, and Undo restores the bytes. What a dialog asked for and the text
// cannot take is asked for again.
// argv: worker, browser, route (native or wasm).
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    withEditorBrowser,
    chooseImageFile,
    check,
    openSourcePane,
    sourceTextPoint,
    answerAsks,
    answerTableSize,
    chooseValue,
    clickExample,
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
    [
        'endnote, set at the end of the text',
        { item: hook('menu.endnote') },
        /words\.Q\\endnote\{\}\n\nSecond paragraph\.\n\n\\endnotes\n\}/,
    ],
    ['endnotes', { item: hook('menu.endnotes') }, /words\.Q\n\n\\endnotes\n\nSecond/],
    [
        'table',
        { item: hook('menu.table'), size: [2, 2] },
        /words\.Q\n\n\\table\(header-rows: 1\)\{/,
    ],
    ['maths', { item: hook('menu.math'), prompt: 'x^2' }, /words\.Q\\\(x\^2\\\)\n/],
    [
        'equation',
        { item: hook('menu.equation'), prompt: '\\frac{a}{b}' },
        /words\.Q\n\n\\equation\{\\frac\{a\}\{b\}\}\n\nSecond/,
    ],
    [
        'page break by key',
        { keys: ['Enter', ['Control']] },
        /words\.Q\n\n\\break\(page\)\n\nSecond/,
    ],
    // The next letter stands behind the tab.
    ['tab', { item: hook('menu.tab'), typed: '!' }, /words\.Q\\tab!\n/],
    [
        'code at the caret keeps its spaces',
        { item: hook('insert.code'), prompt: '  {a]  ' },
        /words\.Q\\verb\[\[  \{a\]  \]\]/,
    ],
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
        const until = (test) =>
            b.wait(async () => {
                try {
                    return test(await read());
                } catch {
                    return false;
                }
            });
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
                if (how.size) await answerTableSize(b, ...how.size);
                if (how.then) await click(how.then);
                if (how.typed) await b.type(how.typed);
            }
            await until((s) => expected.test(s.projection)).catch(async () => {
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

        stage = 'an image chosen at a caret in a word, cancelled, refused, then acquired';
        const image =
            '\\image("images/27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019.png")';
        const pictured = original.replace('words.', `wor${image}ds.`);
        const choose = (file) => chooseImageFile(b, () => click(hook('menu.inline-image')), file);
        await b.clickAt(sourceTextPoint('words.', 2, true));
        await click(hook('selection.reveal-document'));
        await b.wait(pageCaret);
        const held = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;return [p.identity.publication,p.commandSelection(p.publication)]})()`,
            );
        const beforeImage = await held();
        check(beforeImage[1], 'a live selection before choosing a file');
        await choose(null);
        check((await read()).projection === original, 'cancelling the file leaves the text alone');
        await choose(file);
        await b.wait(async () => (await notice()).startsWith('refusal:'));
        check((await read()).projection === original, 'a text file puts nothing in the line');
        check(
            JSON.stringify(await held()) === JSON.stringify(beforeImage),
            'the refused image keeps the publication and the exact edit selection',
        );
        await choose(path.resolve('examples/resources/gradient.png'));
        await until((s) => s.preview === 'current' && s.projection === pictured);
        await b.wait(pageCaret);
        await b.type('K');
        await until(
            (s) => s.preview === 'current' && s.projection === pictured.replace(image, image + 'K'),
        );
        for (const [item, expected] of [
            [hook('edit.undo'), pictured],
            [hook('edit.undo'), original],
            [hook('edit.redo'), pictured],
            [hook('edit.undo'), original],
        ]) {
            await click(item);
            await until((s) => s.preview === 'current' && s.projection === expected);
        }
        console.log('PASS the file, the image and the caret in the line');

        stage = 'a formula with a brace left open is asked for again as it was typed, and why';
        await b.clickAt(sourceTextPoint('words.', 5, true));
        await click(hook('selection.reveal-document'));
        await b.wait(pageCaret);
        await b.evaluate('window.litrynAskWatch.disconnect()');
        const formula = `document.querySelector(${jsFieldControl('ask.value')})`;
        const asks = (refused) =>
            b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('ask.dialog')})?.open&&${formula}.matches('[aria-invalid]')===${refused}`,
                ),
            );
        await click(hook('menu.insert'));
        await click(hook('menu.equation'));
        await asks(false);
        await b.type('\\frac{a}{b');
        await b.key('Enter');
        await asks(true);
        const kept = await b.evaluate(
            `({value:${formula}.value,why:document.getElementById(${formula}.getAttribute('aria-describedby')).textContent})`,
        );
        check(
            kept.value === '\\frac{a}{b' && kept.why.includes('close each brace'),
            JSON.stringify(kept),
        );
        check((await read()).projection === original, `${stage}: nothing is written`);
        await b.key('End');
        await b.type('}');
        await b.key('Enter');
        const set = original.replace('words.', 'words.\n\n\\equation{\\frac{a}{b}}');
        await until((s) => s.projection === set && s.preview === 'current');
        console.log(`PASS ${stage}`);

        const referenceSource = String.raw`\paginate(text){
\heading(field-data){Earlier}

\heading[=[Field data]=]

One. One.
}
`;
        const second = path.join(b.downloadDir, 'reference.litryn');
        await fs.writeFile(second, referenceSource);
        await b.files(hook('file.open-input'), [second]);
        const exact = (wanted) =>
            until((s) => s.preview === 'current' && s.projection === wanted).catch(async () => {
                throw Error(
                    `expected ${JSON.stringify(wanted)}, got ${JSON.stringify(last.projection)}, notice ${await notice()}`,
                );
            });
        await exact(referenceSource);
        await openSourcePane(b);
        stage = 'Code surrounds Source text but refuses an existing literal group';
        const markCode = async (text, letters) => {
            await b.clickAt(sourceTextPoint(text));
            for (let i = 0; i < letters; ++i) await b.key('ArrowRight', ['Shift']);
            await click(hook('menu.insert'));
            await click(hook('insert.code'));
        };
        await markCode('Field data', 5);
        await b.wait(
            async () =>
                /cannot go here/.test(await notice()) ||
                (await read()).projection !== referenceSource,
        );
        check(
            (await read()).projection === referenceSource && /cannot go here/.test(await notice()),
            'Code must not write a command as text inside a literal heading',
        );
        await markCode('One. One.', 3);
        await exact(referenceSource.replace('One. One.', '\\verb{One}. One.'));
        await click(hook('edit.undo'));
        await exact(referenceSource);
        console.log(`PASS ${stage}`);

        stage = 'one reference names a literal heading and leaves the caret after the reference';
        await b.clickAt(sourceTextPoint('One. One.', 7, true));
        await click(hook('selection.reveal-document'));
        await b.wait(pageCaret);
        const referenceTitle = async (title) => {
            await click(hook('menu.insert'));
            await click(hook('menu.reference'));
            await b.wait(() =>
                b.evaluate(`!!document.querySelector(${jsHook('reference.dialog')})?.open`),
            );
            // A generated heading and its figure can have the same title.
            await b.type(`heading ${title}`);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const rows=[...document.querySelectorAll(${jsHook('reference.target')})];return rows.length===1&&rows[0].textContent.includes(${JSON.stringify(title)})&&rows[0].getAttribute('aria-selected')==='true'})()`,
                ),
            );
            await chooseValue(b, hook('reference.shows') + ' .kit-dropdown__trigger', 'title');
            await click(hook('reference.insert'));
        };
        await referenceTitle('Field data');
        const referred = referenceSource
            .replace('\\heading[=', '\\heading(field-data-2)[=')
            .replace('One. One.', 'One. One\\ref(field-data-2, show: title).');
        await exact(referred);
        await b.wait(pageCaret);
        await b.type('X');
        await exact(referred.replace('title).', 'title)X.'));
        for (const [action, wanted] of [
            [hook('edit.undo'), referred],
            [hook('edit.undo'), referenceSource],
            [hook('edit.redo'), referred],
        ]) {
            await click(action);
            await exact(wanted);
        }
        console.log(`PASS ${stage}`);

        stage = 'a reference in Source uses the generated heading’s id and leaves its call intact';
        await click(hook('edit.undo'));
        await exact(referenceSource);
        await click(hook('file.examples'));
        await clickExample(b, 'Generated report');
        await until(
            (s) => s.preview === 'current' && s.projection.includes('\\section(key: quay)'),
        );
        const report = last.projection;
        await openSourcePane(b);
        await b.evaluate(`document.querySelector('.cm-content').focus()`);
        await b.key('End', ['Control']);
        await b.wait(() =>
            b.evaluate(
                `[...document.querySelectorAll('.cm-line')].some(l=>l.textContent.includes('written by hand.'))`,
            ),
        );
        await b.clickAt(sourceTextPoint('written by hand.', 'written by hand'.length));
        await referenceTitle('On the quay');
        await exact(
            report.replace('written by hand.', 'written by hand\\ref(sec-quay, show: title).'),
        );
        await click(hook('edit.undo'));
        await exact(report);
        console.log(`PASS ${stage}`);
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
