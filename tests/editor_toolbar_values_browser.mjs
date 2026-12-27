// The Text toolbar's lists and colour well write what they name and show it back: in a document
// naming a paragraph style and a colour, the caret's paragraph is given that style from the style
// list, and its words, selected, another font from the font list, Bold from the weight list and the
// colour from the colour well's swatches, each chosen with the mouse. Each choice writes its exact
// source and gives the keyboard back to the page, as Word's ribbon does, and each control shows the
// value again once the caret has left the paragraph and come back to it (read anew, not kept from
// the click). Then choices made with the keys, each followed at once by typing, never waited for: a
// heading kind chosen from the style list and Enter, the style already in force, a size entered in
// its field for what is typed next, a list level refused outside a list, and a footnote from the
// Insert menu; what is typed lands after each choice, in order, a letter after the footnote in the
// note.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { chooseFromMenu, pause, withEditorBrowser } from './editor_browser_driver.mjs';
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
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
              ),
          });
const capture = process.env.LITRYN_CAPTURE === '1';
const source = String.raw`\let(rust: (r: 180, g: 80, b: 40))
\style(lead, font-size: 14pt)
\paginate(text){First paragraph of the report.

Second paragraph of the report.}
`;
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const bytes = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=${frame}?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        const caret = () =>
            b.evaluate(
                `${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection ?? null`,
            );
        // A point of the first page, in inches from its corner, on screen.
        const pagePoint = (x, y) =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y}})()`,
            );
        // The caret moved to the text's start (Ctrl+Home) or end (Ctrl+End), once it stands there.
        const into = async (word) => {
            const before = JSON.stringify(await caret());
            await b.key(word === 'First' ? 'Home' : 'End', ['Control']);
            await b.wait(async () => {
                const now = await caret();
                return now?.collapsed === true && JSON.stringify(now) !== before;
            });
            await ready();
        };
        // What a toolbar control shows: its value and the words it shows for it.
        const shows = (selector) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${selector});return {value:e.value??e.querySelector('input')?.value,text:(e.querySelector('button')?.getAttribute('aria-label')??'')+' '+e.textContent.trim(),disabled:e.matches(':disabled')||!!e.querySelector('button:disabled')}})()`,
            );
        // The control, once read for the caret's paragraph, shows `value` (and `words`).
        const showsBack = async (selector, value, words) => {
            await b
                .wait(async () => {
                    const now = await shows(selector);
                    return !now.disabled && now.value === value && now.text.includes(words);
                })
                .catch(async () => {
                    throw Error(`${selector} shows ${JSON.stringify(await shows(selector))}`);
                });
        };
        const written = async (wanted) => {
            if (capture) {
                await b.wait(async () => (await bytes()) !== before);
                await ready();
                console.log(JSON.stringify({ stage, now: await bytes() }));
                return;
            }
            await b
                .wait(async () => (await bytes()) === wanted)
                .catch(async () => {
                    throw Error(
                        `expected ${JSON.stringify(wanted)}, have ${JSON.stringify(await bytes())}`,
                    );
                });
            await ready();
        };
        // The centre of what `expression` finds, on screen, once it shows and is enabled; an entry
        // of an open menu is scrolled into its menu's view (only the menu scrolls, which stays
        // where it opened).
        const centre = async (expression) => {
            const at = `(()=>{const e=${expression};if(!e||e.matches(':disabled')||e.closest('[hidden]'))return null;const m=e.closest('[role=menu]');if(m&&(e.offsetTop<m.scrollTop||e.offsetTop+e.offsetHeight>m.scrollTop+m.clientHeight))m.scrollTop=e.offsetTop-m.clientHeight/2;const r=e.getBoundingClientRect();return r.width?{x:r.x+r.width/2,y:r.y+r.height/2}:null})()`;
            // Read until it stands still: an opening menu is placed against its button.
            let point = null,
                last = '';
            await b.wait(async () => {
                point = await b.evaluate(at);
                const same = !!point && JSON.stringify(point) === last;
                last = JSON.stringify(point);
                if (!same) await pause(100);
                return same;
            });
            return point;
        };
        const press = async (expression) => {
            const at = await centre(expression);
            await b.click(at.x, at.y);
        };
        // The page's frame has the keyboard again.
        const pageHasKeyboard = () =>
            b
                .wait(() => b.evaluate(`document.activeElement===${frame}`))
                .catch(async () => {
                    throw Error(
                        `the keyboard stayed on ${await b.evaluate('document.activeElement?.outerHTML.slice(0,120)')}`,
                    );
                });
        // Opens a toolbar list (its hook is the button that opens it) with the mouse and clicks
        // the choice that has `value`.
        const pick = async (selector, value) => {
            const list = `document.querySelector(${selector})`;
            await press(list);
            const label = await b.evaluate(
                `${list}.choices.find(c=>c.value===${JSON.stringify(value)}).label`,
            );
            await press(
                `[...document.getElementById(${list}.getAttribute('aria-controls')).querySelectorAll('[role^=menuitem]')].find(e=>e.querySelector('.kit-menu__label')?.textContent.trim()===${JSON.stringify(label)})`,
            );
            await pageHasKeyboard();
        };
        // Selects the first paragraph's words, one line of the page.
        const words = async () => {
            await b.key('Home', ['Control']);
            await b.key('End', ['Shift']);
            await b.wait(async () => (await caret())?.collapsed === false);
        };
        // Leaves the paragraph and comes back, so the toolbar reads it anew.
        const again = async () => {
            await into('Second');
            await into('First');
        };
        let before = source;

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate('window.confirm=()=>true');
        const file = path.join(b.downloadDir, 'toolbar-values.litryn');
        await fs.writeFile(file, source);
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await bytes()) === source);
        await ready();

        stage = 'the style list gives the paragraph the document style lead';
        const top = await pagePoint(1.5, 1.1);
        await b.click(top.x, top.y);
        await b.wait(async () => (await caret())?.collapsed === true);
        await into('Second');
        await into('First');
        await showsBack(jsHook('toolbar.style'), '', 'No style');
        await pick(jsHook('toolbar.style'), 'lead');
        let wanted = source
            .replace('{First', '{\\block(lead){First')
            .replace('report.\n\n', 'report.}\n\n');
        await written(wanted);
        before = await bytes();
        await again();
        await showsBack(jsHook('toolbar.style'), 'lead', 'lead');

        stage = 'the font list writes another family';
        const families = await b.evaluate(
            `document.querySelector(${jsHook('toolbar.font')}).choices.map(c=>c.value)`,
        );
        const other = families.find((f) => f !== 'Tinos');
        assert(other, `the font list offers a family besides Tinos: ${JSON.stringify(families)}`);
        await showsBack(jsHook('toolbar.font'), 'Tinos', 'Tinos');
        await words();
        await pick(jsHook('toolbar.font'), other);
        wanted = before.replace('\\block(lead){', `\\block(lead, font-family: "${other}"){`);
        await written(wanted);
        before = await bytes();
        await again();
        await showsBack(jsHook('toolbar.font'), other, other);

        stage = 'the weight list writes Bold';
        await showsBack(jsHook('toolbar.weight'), '400', 'Regular');
        await words();
        await pick(jsHook('toolbar.weight'), '700');
        wanted = before.replace('"){', '", font-weight: 700){');
        await written(wanted);
        before = await bytes();
        await again();
        await showsBack(jsHook('toolbar.weight'), '700', 'Bold');

        stage = 'the colour well writes the colour the document names, chosen from its swatches';
        await showsBack(jsHook('toolbar.colour'), 'black', 'Colour: black');
        await words();
        await press(`document.querySelector(${jsHook('toolbar.colour')}).querySelector('button')`);
        await press(
            `document.querySelector(${jsHook('toolbar.colour')}).querySelector('[data-value="rust"]')`,
        );
        await pageHasKeyboard();
        wanted = before.replace('font-weight: 700){', 'font-weight: 700, color: rust){');
        await written(wanted);
        before = await bytes();
        await again();
        await showsBack(jsHook('toolbar.colour'), 'rust', 'Colour: rust');

        stage = 'Enter in the Size field writes the size and gives the keyboard back to the page';
        const size = `document.querySelector(${jsHook('toolbar.size')}).querySelector('input')`;
        await words();
        await press(size);
        await b.wait(() => b.evaluate(`document.activeElement===${size}`));
        await b.key('a', ['Control']);
        await b.type('16');
        await b.key('Enter');
        await pageHasKeyboard();
        wanted = before.replace('color: rust){', 'color: rust, font-size: 16pt){');
        await written(wanted);
        before = await bytes();
        await again();
        await showsBack(jsHook('toolbar.size'), '16', '');

        stage = 'Increase Level, refused outside a list, leaves the keyboard on the page';
        await press(`document.querySelector(${jsHook('toolbar.increase-level')})`);
        await pause(300);
        await pageHasKeyboard();
        assert.equal(await bytes(), before, 'nothing written outside a list');

        stage = 'the second paragraph shows none of the first one’s values';
        await into('Second');
        await showsBack(jsHook('toolbar.style'), '', 'No style');
        await showsBack(jsHook('toolbar.weight'), '400', 'Regular');
        await showsBack(jsHook('toolbar.colour'), 'black', 'Colour: black');
        assert.equal(await bytes(), before, 'moving the caret wrote nothing');

        // Each choice below is made with the keys and typed after at once: what is typed waits
        // for the choice in the text and follows it, never on the control, never before it.
        stage = 'Heading 2 chosen from the style list with the keys, then Enter and a word at once';
        await chooseFromMenu(b, hook('toolbar.style'), 'kind:insert.heading-2');
        await b.key('Enter');
        await b.type('Costs');
        wanted = before.replace(
            'Second paragraph of the report.}',
            '\\heading(level: 2){Second paragraph of the report.}\n\nCosts}',
        );
        await written(wanted);
        before = await bytes();

        stage = 'the style in force chosen with the keys, then a word at once';
        await showsBack(jsHook('toolbar.style'), '', 'No style');
        await chooseFromMenu(b, hook('toolbar.style'), '');
        await b.type(' rise');
        wanted = before.replace('Costs}', 'Costs rise}');
        await written(wanted);
        before = await bytes();

        stage = 'Enter in the Size field, then a word at once: the word in that size, no Enter';
        await press(size);
        await b.wait(() => b.evaluate(`document.activeElement===${size}`));
        await b.key('a', ['Control']);
        await b.type('14');
        await b.key('Enter');
        await b.type(' sharply');
        wanted = before.replace('Costs rise}', 'Costs rise\\format(font-size: 14pt){ sharply}}');
        await written(wanted);
        before = await bytes();

        stage = 'Increase Level pressed with Space outside a list, then a word at once';
        await b.evaluate(`document.querySelector(${jsHook('toolbar.increase-level')}).focus()`);
        await b.key(' ');
        await b.type(' again');
        wanted = before.replace('sharply}', 'sharply again}');
        await written(wanted);
        before = await bytes();

        stage =
            'Footnote chosen from the toolbar’s Insert menu with the keys, then a letter at once';
        const insert = `document.querySelector(${jsHook('toolbar.insert')})`;
        await b.evaluate(`${insert}.focus()`);
        // Down opens the menu on its first item; the arrows go on to Footnote.
        await b.key('ArrowDown');
        const footnote = await b.evaluate(
            `[...document.getElementById(${insert}.getAttribute('aria-controls')).querySelectorAll('[role^=menuitem]')].filter(e=>!e.disabled&&!e.hidden).findIndex(e=>e.querySelector('.kit-menu__label')?.textContent.trim()==='Footnote')`,
        );
        assert(footnote >= 0, 'the Insert menu offers Footnote');
        for (let i = 0; i < footnote; i++) await b.key('ArrowDown');
        await b.key('Enter');
        await b.type('B');
        // The letter is the note's own: the note holds the keyboard.
        wanted = before.replace('again}', 'again\\footnote{B}}');
        await written(wanted);
        await pageHasKeyboard();
    });
    console.log(JSON.stringify({ test: 'editor_toolbar_values_browser', route, ok: true }));
} catch (error) {
    console.error(`editor_toolbar_values_browser (${route}) failed at: ${stage}`);
    throw error;
} finally {
    await app.close();
}
