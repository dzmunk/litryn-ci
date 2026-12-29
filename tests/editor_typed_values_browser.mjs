// What is chosen in the toolbar at the page's caret is for the text typed next there (EDITOR_APP
// "Formats at a caret"), as in a word processor. A size, a colour and Bold show at once, their
// tooltips saying what they are for, and write nothing; the first letters typed take them in one
// \format, Bold round it, and the letters after go on in it: one Undo step. A value the text has
// already writes none; Escape and a caret key drop them, a scroll does not; Enter takes them to the
// new paragraph's first letter, and a setting of the paragraph leaves them chosen. A character style
// shows its name until text is typed. Text selected takes the values itself, and a paragraph without
// text as its own. While Lua awaits trust, the weight list follows the Bold button and the letter
// typed next has that weight.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { chooseFromMenu, withEditorBrowser } from './editor_browser_driver.mjs';
import { fieldControl, hook, hookKey, jsHook } from './editor_hooks.mjs';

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
const written = (first, title = 'Big title') =>
    `\\style(lead, color: red)\n\\paginate(text){\n${first}\n\n\\heading{${title}}\n\nRun \\verb{make} now\n}\n`;
const source = written('One two');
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
        const pageHasKeyboard = () => b.wait(() => b.evaluate(`document.activeElement===${frame}`));
        /** The caret at the end of the line `down` lines from the text's start, `left` characters
         * before it. */
        const caret = async (down, left = 0) => {
            await b.evaluate(`${frame}.focus()`);
            await pageHasKeyboard();
            await b.key('Home', ['Control']);
            for (let i = 0; i < down; i++) await b.key('ArrowDown');
            await b.key('End');
            for (let i = 0; i < left; i++) await b.key('ArrowLeft');
        };
        const undo = async (expected) => {
            await b.key('z', ['Control']);
            await until(expected);
        };
        /** What `read` finds in the page, until it is `wanted`. */
        const shows = (what, read, wanted) =>
            b
                .wait(async () => (await b.evaluate(read)) === wanted)
                .catch(async (error) => {
                    throw Error(
                        `${error.message}: ${what} shows ${JSON.stringify(await b.evaluate(read))}, not ${JSON.stringify(wanted)}`,
                    );
                });
        const size = fieldControl('toolbar.size');
        const sizeShows = (value, muted = '') =>
            shows(
                'Size',
                `(()=>{const e=document.querySelector(${JSON.stringify(size)});return e.disabled?'':e.value||'('+e.placeholder+')'})()`,
                value || `(${muted})`,
            );
        const colourShows = (name) =>
            shows(
                'Colour',
                `document.querySelector(${jsHook('toolbar.colour')}).querySelector('button').getAttribute('aria-label')`,
                `Colour: ${name}`,
            );
        const strongShows = (on) =>
            shows(
                'Strong',
                `document.querySelector(${jsHook('format.strong')}).getAttribute('aria-pressed')`,
                String(on),
            );
        const styleShows = (name) =>
            shows(
                'Character style',
                `document.querySelector(${jsHook('toolbar.character-style')}).textContent.trim()`,
                name,
            );
        const sizeSays = (use) =>
            shows(
                'the tooltip of Size',
                `document.querySelector(${jsHook('toolbar.size')}).dataset.tooltip`,
                `Size, ${use}`,
            );
        const enterSize = async (value) => {
            await b.clickElement(size);
            await b.key('a', ['Control']);
            if (value) await b.type(value);
            else await b.key('Delete');
            await b.key('Enter');
            await pageHasKeyboard();
        };
        const colour = async (name) => {
            await b.clickElement(`${hook('toolbar.colour')} button`);
            await b.clickElement(`${hook('toolbar.colour')} [data-value="${name}"]`);
            await pageHasKeyboard();
        };
        const unwritten = async (before) => assert.equal(await bytes(), before, 'nothing written');

        await b.viewport(2400, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate('window.confirm=()=>true');
        const file = path.join(b.downloadDir, 'typed-values.litryn');
        await fs.writeFile(file, source);
        await b.files(hook('file.open-input'), [file]);
        await until(source);

        stage = 'a size, a colour and Bold show at once and write nothing';
        await caret(0);
        await sizeShows('', '12');
        await sizeSays('for what you type next');
        await enterSize('20');
        await sizeShows('20');
        await colour('blue');
        await colourShows('blue');
        await b.key('b', ['Control']);
        await strongShows(true);
        await sizeShows('20');
        await unwritten(source);

        stage =
            'the letters typed take them in one command, and the next go on in it: one Undo step';
        await b.type('mo');
        const more = (letters) =>
            written(`One two\\strong{\\format(font-size: 20pt, color: blue){${letters}}}`);
        await until(more('mo'));
        await b.type('re');
        await until(more('more'));
        await sizeShows('20');
        await colourShows('blue');
        await strongShows(true);
        await undo(source);

        stage = 'the value in force chosen again is none, and an empty field takes one chosen away';
        await caret(0);
        await enterSize('20');
        await sizeShows('20');
        await enterSize('12');
        await sizeShows('', '12');
        await colour('blue');
        await enterSize('16');
        await enterSize('');
        await sizeShows('', '12');
        await b.type('x');
        await until(written('One two\\color(blue){x}'));
        await undo(source);

        stage = 'Escape and a caret key drop them, a scroll does not';
        await caret(0);
        await enterSize('20');
        await sizeShows('20');
        await b.key('Escape');
        await sizeShows('', '12');
        await enterSize('20');
        await sizeShows('20');
        const at = await b.evaluate(
            `(()=>{const r=${frame}.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2}})()`,
        );
        await b.wheel(at.x, at.y, 240);
        await b.wheel(at.x, at.y, -240);
        await sizeShows('20');
        await b.key('ArrowLeft');
        await sizeShows('', '12');
        await b.key('ArrowRight');
        await b.type('x');
        await until(written('One twox'));
        await undo(source);

        stage = 'Enter takes them to the new paragraph, and its first letter has them';
        await caret(0);
        await enterSize('20');
        await b.key('Enter');
        await b.type('New');
        await until(written('One two\n\n\\format(font-size: 20pt){New}'));
        await sizeShows('20');
        await b.key('z', ['Control']);
        await b.wait(async () => !(await bytes()).includes('New'));
        await ready();
        await undo(source);

        stage = 'a setting of the paragraph leaves them chosen';
        await caret(0);
        await enterSize('20');
        await b.clickElement(hookKey('toolbar.align', 'center'));
        const centred = (text) => written(`\\block(align: center){${text}}`);
        await until(centred('One two'));
        await sizeShows('20');
        await b.type('x');
        await until(centred('One two\\format(font-size: 20pt){x}'));
        await undo(centred('One two'));
        await undo(source);

        stage = 'a character style shows its name until text is typed in it';
        await caret(0);
        await chooseFromMenu(b, hook('toolbar.character-style'), 'lead');
        await styleShows('lead');
        await colourShows('red');
        await unwritten(source);
        await b.type('x');
        await until(written('One two\\format(lead){x}'));
        await styleShows('Character style');
        await undo(source);

        stage = 'a heading’s size chosen at its end is for its next letter alone';
        await caret(1);
        await sizeShows('', '18');
        await enterSize('24');
        await b.type('s');
        await until(written('One two', 'Big title\\format(font-size: 24pt){s}'));
        await undo(source);

        stage = 'words selected take the size themselves';
        await caret(0);
        for (let i = 0; i < 3; i++) await b.key('ArrowLeft', ['Shift']);
        await sizeSays('for the selected text');
        await enterSize('20');
        await until(written('One \\format(font-size: 20pt){two}'));
        await undo(source);

        stage = 'a paragraph without text takes the size as its own';
        await caret(0);
        await b.key('Enter');
        await sizeSays('for this paragraph');
        await enterSize('20');
        await until(written('One two\n\n\\block(font-size: 20pt){}'));
        await b.type('New');
        await until(written('One two\n\n\\block(font-size: 20pt){New}'));

        stage = 'Bold and weight agree while Lua awaits trust';
        const pending = path.join(b.downloadDir, 'waiting.litryn');
        const before =
            '\\command(step, returns: length){ 20 * pt }\n' +
            '\\style(stepped, font-size: \\step())\n' +
            '\\paginate(text){One two}\n';
        await fs.writeFile(pending, before);
        await b.files(hook('file.open-input'), [pending]);
        await until(before);
        const authorized = () =>
            b.evaluate("fetch('state').then(r=>r.json()).then(s=>s.authorized)");
        assert.equal(await authorized(), false);
        const weight = `document.querySelector(${jsHook('toolbar.weight')}).value`;
        await caret(0);
        await shows('Weight', weight, '400');
        await b.key('b', ['Control']);
        await strongShows(true);
        await shows('Weight', weight, '700');
        await unwritten(before);
        await b.type('x');
        await until(before.replace('two', 'two\\strong{x}'));
        await shows('Weight', weight, '700');
        assert.equal(await authorized(), false);
        assert(!b.errors.length, JSON.stringify(b.errors));
    });
    console.log(JSON.stringify({ test: 'editor_typed_values_browser', route, ok: true }));
} catch (error) {
    console.error(`editor_typed_values_browser (${route}) failed at: ${stage}`);
    throw error;
} finally {
    await app.close();
}
