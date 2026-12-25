// The toolbar and Properties show and change what the selected words themselves have (EDITOR_APP
// "Values of selected text"). A word is given three sizes with the Size field's arrows: each
// writes the one \format round it again, never a second, and the field shows the new size, the
// page's selection standing, and goes on from it while its reading is on its way. A colour joins that command, Bold goes round it. Words of two sizes
// show Mixed, and leaving the field writes nothing; a size typed there is the one of all of them;
// emptied, the size goes and the colour stays. A heading's word shows the heading's own size,
// muted, and a \verb's its built-in look; the caret again shows the paragraph's. Every step is one
// Undo step, and undone the source is the first one byte for byte.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { holdReads, withEditorBrowser } from './editor_browser_driver.mjs';
import { fieldControl, hook, jsHook } from './editor_hooks.mjs';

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
const written = (words) =>
    `\\paginate(text){\n${words}\n\n\\heading{Big title}\n\nRun \\verb{make} now\n}\n`;
const source = written('One two three');
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const bytes = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return new TextDecoder().decode(Uint8Array.from(atob((await r.json()).source),c=>c.charCodeAt(0)))})()`,
            );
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
        const until = async (expected) => {
            await b
                .wait(async () => (await bytes()) === expected)
                .catch(async (error) => {
                    throw Error(
                        `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}`,
                    );
                });
            await ready();
        };
        const selected = () =>
            b.evaluate(
                `(()=>{const s=${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection;return s?{collapsed:s.collapsed,anchor:s.anchor,focus:s.focus}:null})()`,
            );
        const pageHasKeyboard = () => b.wait(() => b.evaluate(`document.activeElement===${frame}`));
        /** Selects `length` characters, the caret first taken `down` lines and `right` characters
         * from the text's start. */
        const select = async (down, right, length) => {
            await b.evaluate(`${frame}.focus()`);
            await pageHasKeyboard();
            await b.key('Home', ['Control']);
            for (let i = 0; i < down; i++) await b.key('ArrowDown');
            await b.key('Home');
            for (let i = 0; i < right; i++) await b.key('ArrowRight');
            for (let i = 0; i < length; i++) await b.key('ArrowRight', ['Shift']);
            await b.wait(async () => {
                const now = await selected();
                return (
                    !!now && now.collapsed === !length && Math.abs(now.focus - now.anchor) >= length
                );
            });
        };
        const size = fieldControl('toolbar.size');
        /** What a number field shows: its own value, and what stands muted in it. */
        const numberIn = (field) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(field)});return e&&!e.disabled?[e.value,e.value?'':e.placeholder]:null})()`,
            );
        const shows = async (field, value, muted = '') => {
            await b
                .wait(async () => {
                    const now = await numberIn(field);
                    return !!now && now[0] === value && now[1] === muted;
                })
                .catch(async (error) => {
                    throw Error(
                        `${error.message}: ${field} shows ${JSON.stringify(await numberIn(field))}, not ${JSON.stringify([value, muted])}`,
                    );
                });
        };
        /** What a list or the colour well says it shows. */
        const says = async (control, words) => {
            const read = `(()=>{const e=document.querySelector(${control});return (e.querySelector('button')?.getAttribute('aria-label')??'')+' '+e.textContent.trim()})()`;
            await b
                .wait(async () => (await b.evaluate(read)).includes(words))
                .catch(async (error) => {
                    throw Error(
                        `${error.message}: ${control} says ${JSON.stringify(await b.evaluate(read))}, not ${words}`,
                    );
                });
        };
        const enter = async (value) => {
            await b.clickElement(size);
            await b.key('a', ['Control']);
            if (value) await b.type(value);
            else await b.key('Delete');
            await b.key('Enter');
            await pageHasKeyboard();
        };

        await b.viewport(2400, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate('window.confirm=()=>true');
        const file = path.join(b.downloadDir, 'selected-values.litryn');
        await fs.writeFile(file, source);
        await b.files(hook('file.open-input'), [file]);
        await until(source);

        stage = 'three sizes with the arrows are one command, and the field shows each';
        await select(0, 4, 3);
        await shows(size, '', '12');
        await b.clickElement(size);
        const steps = [source];
        const lands = async (now) => {
            steps.push(written(`One \\format(font-size: ${now}pt){two} three`));
            await until(steps.at(-1));
            await shows(size, now);
        };
        await b.key('ArrowUp');
        await lands('13');
        // The reading of the next step is slow: the field shows what it was given, and the step
        // after it goes on from there. This step's own may still be on its way, and is not held.
        const read = await b.evaluate(`${frame}.contentWindow.litrynPreview.identity.revision`);
        const reads = await holdReads(
            b,
            'paragraph-settings',
            `JSON.parse(args[1].body).revision!==${JSON.stringify(read)}`,
        );
        await b.key('ArrowUp');
        await lands('14');
        await b.key('ArrowUp');
        await shows(size, '15');
        assert.ok((await reads.held()) > 0, 'the reading of 14 is on its way');
        await reads.release();
        await lands('15');

        stage = 'the colour joins the size, and Bold goes round both';
        await b.clickElement(`${hook('toolbar.colour')} button`);
        await b.clickElement(`${hook('toolbar.colour')} [data-value="blue"]`);
        await pageHasKeyboard();
        steps.push(written('One \\format(font-size: 15pt, color: blue){two} three'));
        await until(steps.at(-1));
        await says(jsHook('toolbar.colour'), 'Colour: blue');
        await shows(size, '15');
        await b.key('b', ['Control']);
        steps.push(written('One \\strong{\\format(font-size: 15pt, color: blue){two}} three'));
        await until(steps.at(-1));
        await says(jsHook('toolbar.weight'), 'Bold');

        stage = 'words of two sizes show Mixed, and leaving the field writes nothing';
        await select(0, 0, 7);
        await shows(size, '', 'Mixed');
        await says(jsHook('toolbar.colour'), 'Colour: Mixed');
        await says(jsHook('toolbar.weight'), 'Mixed');
        await b.clickElement(size);
        await b.key('Tab');
        await shows(size, '', 'Mixed');
        assert.equal(await bytes(), steps.at(-1), 'nothing written');

        stage = 'a size typed there is the one of all of them, and emptied it goes from them all';
        await select(0, 0, 7);
        await enter('20');
        steps.push(written('\\format(font-size: 20pt){One \\strong{\\color(blue){two}}} three'));
        await until(steps.at(-1));
        await shows(size, '20');
        await enter('');
        steps.push(written('One \\strong{\\color(blue){two}} three'));
        await until(steps.at(-1));
        await shows(size, '', '12');

        stage =
            'a heading’s word shows the heading’s size, a \\\\verb its look, the caret the paragraph’s';
        await select(1, 4, 5);
        await shows(size, '', '18');
        await says(jsHook('toolbar.weight'), 'Bold');
        await select(2, 4, 4);
        await shows(size, '', '10.2');
        await says(jsHook('toolbar.font'), 'JetBrains Mono');
        await select(0, 5, 0);
        await shows(size, '', '12');

        stage = 'each step is one Undo step, back to the first source';
        await pageHasKeyboard();
        for (const before of steps.slice(0, -1).reverse()) {
            await b.key('z', ['Control']);
            await until(before);
        }
        assert.equal(await bytes(), source, 'byte for byte');
    });
    console.log(JSON.stringify({ test: 'editor_selected_values_browser', route, ok: true }));
} catch (error) {
    console.error(`editor_selected_values_browser (${route}) failed at: ${stage}`);
    throw error;
} finally {
    await app.close();
}
