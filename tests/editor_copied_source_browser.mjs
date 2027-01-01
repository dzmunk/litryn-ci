// Copied source (EDITING "Copied source") with real keys and the browser's own clipboard, in the
// Copying and pasting example: a copy carries its source beside its text, and a paste brings the
// bold text, the formula, the picture, the list items and the table back, in the same document, in
// a heading, a caption and a cell, twice, and in another document; an id already there is not
// pasted again. A list pasted in a cell or heading keeps its words, emphasis and numbers as lines.
// Each paste is one Undo step and leaves the caret after it. What a document cannot take goes in
// as its plain text with a notice saying why. This includes a picture whose file the other document
// lacks and crafted HTML holding Lua, a declaration or damaged source. Trust stays as it was.
// Cut removes what it copied. Ctrl+Shift+V and a browser whose
// clipboard takes no HTML bring the text alone.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitPublication,
    awaitShownPage,
    clickExample,
    holdReads,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { storySource } from './story_fixture.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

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
const example = await fs.readFile('examples/copying.litryn', 'utf8');
const scratch = temporaryDirectory('litryn-copied-source-');
const once = (text, from, to) => {
    assert.equal(text.split(from).length, 2, `one ${from}`);
    return text.replace(from, () => to);
};
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const notice = () =>
            b.evaluate(`document.querySelector(${jsHook('status.notice')}).textContent`);
        // `Control+ArrowRight*3`: one key with its modifiers, pressed so many times.
        const keys = async (...presses) => {
            for (const press of presses) {
                const [chord, times = '1'] = press.split('*');
                const names = chord.split('+');
                for (let i = 0; i < Number(times); i++)
                    await b.key(names.at(-1), names.slice(0, -1));
            }
            await awaitPublication(b);
        };
        const reads = async (expected, what) => {
            await b
                .wait(async () => (await source()) === expected)
                .catch(async () =>
                    assert.equal(await source(), expected, `${stage}: ${what} (${await notice()})`),
                );
            await awaitPublication(b);
        };
        // What the last copy wrote: its text, and the source its HTML carries.
        const copied = async () => {
            await b.wait(() => b.evaluate('!!window.litrynCopied'));
            return b.evaluate(
                `(async()=>{const [text,html]=await window.litrynCopied;window.litrynCopied=null;return{text,source:new DOMParser().parseFromString(html,'text/html').querySelector('[data-litryn]')?.getAttribute('data-litryn')??null}})()`,
            );
        };
        const watch = () =>
            b.evaluate(
                `(()=>{const c=navigator.clipboard,w=c.write.bind(c);window.litrynCopied=null;c.write=(items)=>{const done=w(items);window.litrynCopied=done.then(()=>Promise.all(['text/plain','text/html'].map(async(t)=>(await items[0].getType(t)).text())));return done}})()`,
            );
        const copy = async (expected, text) => {
            await b.key('c', ['Control']);
            const now = await copied();
            assert.equal(now.source, expected, `${stage}: the copied source`);
            if (text !== undefined) assert.equal(now.text, text, `${stage}: the copied text`);
        };
        // Pastes at the caret: the document reads `expected`, a letter typed then stands where
        // `typed` has it, and one Undo each takes them back.
        const paste = async (
            before,
            expected,
            typed,
            { plain = null, times = 1, checkPages = false } = {},
        ) => {
            await b.key('v', ['Control']);
            await reads(expected, 'the paste');
            if (checkPages) {
                // In this example the caret belongs on the new last page, which carries ink.
                const { pages, focus, ink } = await b.evaluate(
                    `(()=>{const w=${frame}.contentWindow,s=w.litrynPreview.selectionState(),pages=w.document.querySelectorAll('section[data-page]'),last=pages[pages.length-1];return {pages:pages.length,focus:s.focusPage,ink:!last.hasAttribute('data-pending')&&!!last.querySelector('svg.page [data-glyphs]')}})()`,
                );
                assert(pages > 1, stage);
                assert.equal(focus, pages - 1, stage);
                assert(ink, stage);
            }
            if (plain) {
                await b.wait(async () => plain.test(await notice()));
            } else {
                assert.doesNotMatch(await notice(), /plain text/, stage);
            }
            await b.type('Z');
            await reads(typed, 'a letter typed after the paste');
            await b.key('z', ['Control']);
            await reads(expected, 'the letter taken back');
            for (let i = 0; i < times; i++) await b.key('z', ['Control']);
            await reads(before, 'the paste taken back in one step');
        };
        const open = async (name, bytes) => {
            const file = path.join(scratch, name);
            await fs.writeFile(file, bytes);
            const opened = (await state()).document;
            await b.files(hook('file.open-input'), [file]);
            await b.wait(
                async () => (await state()).document !== opened && (await source()) === bytes,
            );
            await awaitPublication(b);
            await clickText();
        };
        // A press on the first page's text, which takes the keyboard to the page.
        const clickText = async () => {
            const at = await b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint(),v=s.viewBox.baseVal;p.x=v.x+v.width*0.3;p.y=v.y+v.height*0.13;const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y}})()`,
            );
            await b.click(at.x, at.y);
            await b.wait(() =>
                b.evaluate(
                    `!!${frame}.contentWindow.litrynPreview.selectionState().nativeSelection&&${frame}.contentDocument.hasFocus()`,
                ),
            );
        };
        // Puts HTML and text on the clipboard as another page's copy would.
        const seed = async (html, text) => {
            await b.evaluate(
                `(()=>{const e=document.createElement('button');e.id='clipboard-seed';e.style='position:fixed;top:0;left:0;z-index:99;width:40px;height:40px';window.litrynSeeded=false;const t=(type,value)=>({[type]:new Blob([value],{type})});e.onclick=()=>navigator.clipboard.write([new ClipboardItem({...t('text/plain',${JSON.stringify(text)}),...t('text/html',${JSON.stringify(html)})})]).then(()=>{window.litrynSeeded=true});document.body.append(e)})()`,
            );
            await b.clickElement('#clipboard-seed');
            await b.wait(() => b.evaluate('window.litrynSeeded===true'));
            await b.evaluate(`document.querySelector('#clipboard-seed').remove()`);
            await clickText();
        };
        const carrying = (value, text) =>
            `<span data-litryn="${value.replace(/&/g, '&amp;').replace(/"/g, '&quot;')}">${text}</span>`;

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await awaitShownPage(b);
        await awaitPublication(b);
        await b.evaluate('window.confirm=()=>true');
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Copying and pasting');
        await b.wait(async () => (await source()) === example);
        await awaitPublication(b);
        await clickText();

        // Each selection from a paragraph's start: so many paragraphs down, characters in and on.
        const select = (down, right, on) =>
            keys(
                'Control+Home',
                ...(down ? [`Control+ArrowDown*${down}`] : []),
                ...(right ? [`ArrowRight*${right}`] : []),
                `Shift+ArrowRight*${on}`,
            );
        const here = (text, source = example) => once(source, 'Paste here.', `Paste here.${text}`);
        const bold = '\\strong{an hour later}';

        // Each line of a long plain copy makes a paragraph. The last must still take a letter,
        // and one Undo after taking that letter back must restore every byte. A proposal with a
        // format at the end of the same text must come through whole as well.
        const paragraphs = Array.from(
            { length: 180 },
            (_, i) =>
                `${i + 1}. ` +
                'The café by the old bridge looks over the river and the paths on the far bank. '.repeat(
                    5,
                ) +
                'End.',
        );
        const plain = paragraphs.join('\n');
        assert(plain.length > 65536);
        stage = 'long plain text';
        await seed('<span>text</span>', plain);
        await keys('Control+End');
        const written = paragraphs.join('\n\n');
        await paste(example, here(written), here(`${written}Z`), { checkPages: true });

        stage = 'long formatted text';
        const rich = written.slice(0, -4) + '\\strong{End.}';
        await seed(carrying(rich, plain), plain);
        await keys('Control+End');
        await paste(example, here(rich), here(rich.slice(0, -1) + 'Z}'), { checkPages: true });

        await watch();
        stage = 'bold text';
        await select(1, 17, 13);
        await copy(bold, 'an hour later');
        await keys('Control+End');
        await paste(example, here(bold), here('\\strong{an hour laterZ}'));

        stage = 'bold text twice';
        // The illustration moves with the paragraph. No editable frame is
        // transformed, so the first paste's caret is ready before the graph.
        const preview = `${frame}.contentWindow.litrynPreview`;
        const previous = await b.evaluate(`${preview}.publication`);
        const graph = await holdReads(b, 'publishing-state');
        try {
            await b.key('v', ['Control']);
            // Not a wait for the current page: observe activity before the graph arrives.
            await b.wait(() =>
                b.evaluate(`(() => {
                const p = ${preview};
                return p?.isActive() && p.publication !== ${JSON.stringify(previous)};
            })()`),
            );
            const shown = await b.evaluate(`(() => {
                const p = ${preview}, d = ${frame}.contentDocument;
                return [!!d.querySelector('g[data-figure][transform]'),
                    p.selectionState().framesKnown, p.inputReady(p.publication)];
            })()`);
            assert.deepEqual(shown, [true, false, true], 'the figure requires no frame map');
        } finally {
            await graph.release();
        }
        await reads(here(bold), 'the first paste');
        const twice = here('\\strong{an hour lateran hour later}');
        await paste(example, twice, here('\\strong{an hour lateran hour laterZ}'), { times: 2 });

        stage = 'text alone with Ctrl+Shift+V';
        await b.key('V', ['Control', 'Shift']);
        await reads(here('an hour later'), 'the plain paste');
        await b.key('z', ['Control']);
        await reads(example, 'taken back');

        stage = 'a formula in a heading';
        await select(1, 41, 1);
        const formula = '\\(h = a \\cos t\\)';
        await copy(formula, '');
        await keys('Control+End', 'Control+ArrowUp', 'Control+ArrowUp', 'End');
        const heading = (text) => once(example, '{Notes}', `{Notes${text}}`);
        await paste(example, heading(formula), heading(`${formula}Z`));

        stage = 'a picture in a caption';
        await select(2, 7, 1);
        const star = '\\image("resources/star.png", height: 9pt)';
        await copy(star, '');
        await keys('Control+End', 'Control+ArrowUp*3', 'End');
        const caption = (text) => once(example, 'High water}}', `High water${text}}}`);
        await paste(example, caption(star), caption(`${star}Z`));

        stage = 'items of a list';
        await select(3, 9, 29);
        const items = (id, last = '') =>
            `\\list(kind: numbered){\n\\item{table.}\n\\item${id}{Add \\emph{an hour} in summer.${last}}\n}`;
        await copy(items('(summer)'), 'table.\n2.\tAdd an hour in summer.');
        await keys('Control+End');
        await paste(example, here(`\n\n${items('')}`), here(`\n\n${items('', 'Z')}`));

        stage = 'items of a list in a cell';
        await keys('Control+Home', 'Control+ArrowDown*9', 'End');
        const cell = (text) => once(example, '07:04}', `07:04${text}}`);
        const lines = 'table.\\newline()2. Add \\emph{an hour} in summer.';
        await paste(example, cell(lines), cell(`${lines}Z`));

        stage = 'items of a list in a heading';
        await keys('Control+End', 'Control+ArrowUp', 'Control+ArrowUp', 'End');
        await paste(example, heading(lines), heading(`${lines}Z`));

        stage = 'a formula in a cell';
        await select(1, 41, 1);
        await copy(formula, '');
        await keys('Control+Home', 'Control+ArrowDown*9', 'End');
        await paste(example, cell(formula), cell(`${formula}Z`));

        stage = 'a table';
        await keys('Control+Home', 'Control+ArrowDown*5', 'End', 'Shift+ArrowRight*27');
        const table = '\n\n\\table{\n\\row{Monday | 06:12}\n\\row{Tuesday | 07:04}\n}';
        await copy(table, '\nMonday\n06:12\nTuesday\n07:04');
        await keys('Control+End');
        await paste(example, here(`${table}\n\n\\blankline`), here(`${table}\n\nZ`));

        stage = 'cut and pasted, an item keeps its id';
        await select(3, 15, 23);
        await b.key('x', ['Control']);
        const item = '\\list(kind: numbered){\n\\item(summer){Add \\emph{an hour} in summer.}\n}';
        assert.equal((await copied()).source, item);
        const cut = once(example, '\n\\item(summer){Add \\emph{an hour} in summer.}', '');
        await reads(cut, 'the cut');
        await keys('Control+End', 'Enter');
        const line = here('\n\n\\blankline', cut);
        await reads(line, 'a new paragraph');
        const moved = (last) => here(`\n\n${item.replace('summer.}', `summer.${last}}`)}`, cut);
        await paste(line, moved(''), moved('Z'));
        await b.key('z', ['Control']);
        await reads(cut, 'the paragraph taken back');
        await b.key('z', ['Control']);
        await reads(example, 'the cut taken back');

        // Copied here, pasted in another document, whose one paragraph takes them.
        const other = storySource('', 'Paste here.');
        const there = (text) => here(text, other);
        const carried = async (name, choose, expected, typed, options) => {
            stage = `${name} in another document`;
            await choose();
            await b.key('c', ['Control']);
            await copied();
            await open('other.litryn', other);
            await keys('Control+End');
            await paste(other, there(expected), there(typed), options);
            await reopen();
        };
        const reopen = async () => {
            const opened = (await state()).document;
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, 'Copying and pasting');
            await b.wait(
                async () => (await state()).document !== opened && (await source()) === example,
            );
            await awaitPublication(b);
            await clickText();
        };
        await carried('bold text', () => select(1, 17, 13), bold, '\\strong{an hour laterZ}');
        await carried(
            'items of a list',
            () => select(3, 9, 29),
            `\n\n${items('(summer)')}`,
            `\n\n${items('(summer)', 'Z')}`,
        );
        await carried(
            'a picture',
            () => select(2, 2, 12),
            'star \\space()marks',
            'star \\space()marksZ',
            { plain: /no file named resources\/star\.png/ },
        );

        // Another page's HTML: its source is a proposal, and what no copy writes stays out.
        const refused = async (value, why) => {
            stage = `crafted source ${value.slice(0, 40)}`;
            const trusted = (await state()).trusted;
            await seed(carrying(value, 'harmless'), 'harmless');
            await keys('Control+End');
            await paste(example, here('harmless'), here('harmlessZ'), { plain: why });
            assert.equal((await state()).trusted, trusted, `${stage}: trust`);
        };
        await refused('\\strong{a}\\lua{doc.text("b")}', /\\lua runs Lua/);
        await refused('\\command(b){return "c"}', /\\command, which belongs outside the text/);
        await refused('\\image("../secret.png")', /no file named \.\.\/secret\.png/);
        await refused('\\strong{a', /is not whole/);
        await refused('a'.repeat(65537) + '\\lua{doc.text("b")}', /\\lua runs Lua/);
        stage = 'crafted source that is a copy like any';
        await seed(carrying('\\emph{a}', 'b'), 'b');
        await keys('Control+End');
        await paste(example, here('\\emph{a}'), here('\\emph{aZ}'));

        stage = 'a missing style leaves the other formatting intact';
        const styled = '\\strong{first} and \\format(heavy){word \\emph{ok}}';
        const text = 'first and word ok';
        await seed(carrying(styled, text), text);
        await keys('Control+End');
        await paste(
            example,
            here('\\strong{first} and word \\emph{ok}'),
            here('\\strong{first} and word \\emph{okZ}'),
        );

        stage = 'a browser whose clipboard takes no HTML';
        await b.evaluate(
            `(()=>{window.litrynItem=window.ClipboardItem;window.ClipboardItem=undefined})()`,
        );
        await select(1, 17, 13);
        await b.key('c', ['Control']);
        await b.wait(async () => /Copied/.test(await notice()));
        await keys('Control+End');
        await paste(example, here('an hour later'), here('an hour laterZ'));
        await b.evaluate(
            `(()=>{window.ClipboardItem=window.litrynItem;navigator.clipboard.write=()=>Promise.reject(new DOMException('denied','NotAllowedError'))})()`,
        );
        await select(1, 17, 13);
        await b.key('c', ['Control']);
        await keys('Control+End');
        await paste(example, here('an hour later'), here('an hour laterZ'));

        assert(!b.errors.length, JSON.stringify(b.errors));
        console.log(`PASS copied source pastes with real keys (${route})`);
    });
} catch (error) {
    console.error(`stage: ${stage}`);
    throw error;
} finally {
    await app.close?.();
}
