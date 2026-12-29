// The text toolbar acts at a blank document's caret as a word processor's does (EDITOR_GUIDE "The
// shell"). Link asks for its address in the editor's own dialog, never the browser's prompt, and at
// a caret writes a link showing that address; the keyboard is back on the page, where the next
// letter follows the link, and Undo takes the link away in one step. Escape in the dialog writes
// nothing. Leading shows the leading in force (1.2em of 12pt, 14.4pt) and Arrow Up steps it from
// there, never from 0. A mouse click on a panel tab, a tool or the Problems light leaves the
// keyboard on the page. Increase level puts a list item under the one above, Decrease brings it
// back, the keyboard still on the page; Character style gives the selected text a named style.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { chooseFromMenu, pause, withEditorBrowser } from './editor_browser_driver.mjs';
import { fieldControl, hook, jsFieldControl, jsHook, jsWhy } from './editor_hooks.mjs';
import { storySource } from './story_fixture.mjs';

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
const blank = await fs.readFile('examples/starters/blank.litryn', 'utf8');
const inStory = (text) => storySource('', text);
const linked = '\\link("https://example.com"){https://example.com}';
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
        const until = async (expected) => {
            try {
                await b.wait(async () => (await bytes()) === expected);
            } catch (error) {
                const said = await b.evaluate('window.litrynSaid ?? []');
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}; the notice says ${JSON.stringify(said)}`,
                );
            }
            await ready();
        };
        const clickPage = async (x, y) => {
            const at = await b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y}})()`,
            );
            await b.click(at.x, at.y);
        };
        const dialogOpen = () =>
            b.evaluate(`!!document.querySelector(${jsHook('ask.dialog')})?.open`);
        const pageHasKeyboard = () => b.evaluate(`document.activeElement===${frame}`);
        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('insert.link')})`,
                );
            } catch {
                return false;
            }
        });
        await b.wait(async () => (await bytes()) === blank);
        await ready();
        // Every notice shown, for a failure to name.
        await b.evaluate(
            `(()=>{window.litrynSaid=[];const n=document.querySelector(${jsHook('status.notice')});new MutationObserver(()=>{const t=n.textContent;if(t&&window.litrynSaid.at(-1)!==t)window.litrynSaid.push(t)}).observe(n,{subtree:true,childList:true,characterData:true,attributes:true})})()`,
        );
        await clickPage(2, 1.1);
        await b.type('Visit now');
        await until(inStory('Visit now'));
        await b.key('Home');
        for (let i = 0; i < 5; i++) await b.key('ArrowRight');

        stage = 'Link at the caret asks in the editor’s dialog';
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('insert.link')}).disabled`),
        );
        await b.clickElement(hook('insert.link'));
        await b.wait(dialogOpen);
        assert(
            await b.evaluate(
                `document.activeElement===document.querySelector(${jsFieldControl('ask.value')})`,
            ),
            `${stage}: the address field has the keyboard`,
        );
        await b.key('Escape');
        await b.wait(async () => !(await dialogOpen()));
        await pause(300);
        assert.equal(await bytes(), inStory('Visit now'), `${stage}: Escape writes nothing`);

        stage = 'the address typed and Enter link it at the caret';
        await b.clickElement(hook('insert.link'));
        await b.wait(dialogOpen);
        await b.key('a', ['Control']);
        await b.type('https://example.com');
        await b.key('Enter');
        // The next key belongs after the link even before the page restores its caret.
        await b.type('.');
        await until(inStory(`Visit${linked}. now`));

        await b.wait(pageHasKeyboard);

        stage = 'Undo takes the period, then the link, each one step';
        await b.clickElement(hook('menu-bar.undo'));
        await until(inStory(`Visit${linked} now`));
        await b.clickElement(hook('menu-bar.undo'));
        await until(inStory('Visit now'));

        stage = 'Leading steps from the leading in force';
        await clickPage(2, 1.1);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const i=document.querySelector(${jsFieldControl('toolbar.leading')});return !!i&&!i.disabled&&(i.value||i.placeholder)==='14.4'})()`,
            ),
        );
        await b.clickElement(fieldControl('toolbar.leading'));
        await b.key('ArrowUp');
        await b.key('Enter');
        await until(inStory('\\block(leading: 15.4pt){Visit now}'));

        stage =
            'a click on a panel tab, a tool or the Problems light leaves the keyboard on the page';
        await clickPage(2, 1.1);
        await b.key('End');
        await b.wait(pageHasKeyboard);
        for (const [control, letter] of [
            [hook('left.layers'), '1'],
            [hook('dock.styles'), '2'],
            [hook('tool.select'), '3'],
            [hook('problems.toggle'), '4'],
        ]) {
            await b.clickElement(control);
            await b.type(letter);
        }
        await until(inStory('\\block(leading: 15.4pt){Visit now1234}'));

        stage = 'Increase and Decrease level move a list item under the one above and back';
        const listed =
            '\n\\style(aside, italic: true)\n\\paginate(text){\\list{\n\\item{One}\n\\item{Two}\n}}\n';
        const file = path.join(process.env.TMPDIR ?? '/tmp', 'toolbar-lists.litryn');
        await fs.writeFile(file, listed);
        const opened = (await state()).document;
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await state()).document !== opened && (await bytes()) === listed);
        await ready();
        // The caret at the end of One, then down a line, in Two.
        await clickPage(2, 1.1);
        await b.wait(pageHasKeyboard);
        const caret = () =>
            b.evaluate(
                `JSON.stringify(${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection ?? null)`,
            );
        await b.wait(async () => (await caret()) !== 'null');
        const atOne = await caret();
        await b.key('ArrowDown');
        await b.wait(async () => (await caret()) !== atOne);
        await b.wait(pageHasKeyboard);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('toolbar.list')}).getAttribute('aria-pressed')==='true' && document.querySelector(${jsHook('toolbar.numbered-list')}).getAttribute('aria-pressed')==='false'`,
            ),
        );
        await b
            .wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('toolbar.increase-level')}).disabled`),
            )
            .catch(async (error) => {
                throw Error(
                    `${error.message}: Increase level stays disabled: ${await b.evaluate(jsWhy(`document.querySelector(${jsHook('toolbar.increase-level')})`))}`,
                );
            });
        await b.clickElement(hook('toolbar.increase-level'));
        const nested = listed.replace(
            '\\item{One}\n\\item{Two}',
            '\\item{One\n  \\list{\n    \\item{Two}\n  }\n}',
        );
        await until(nested);
        await b.wait(pageHasKeyboard);
        await b.type('X');
        await until(nested.replace('{Two}', '{TwoX}'));
        await b.clickElement(hook('toolbar.decrease-level'));
        await until(listed.replace('{Two}', '{TwoX}'));

        stage = 'Character style gives the selected word a named style';
        // A window wide enough for the whole toolbar row, Character style in it.
        await b.viewport(2400, 1000);
        await ready();
        // One selected from its end, the caret after it.
        await clickPage(2, 1.1);
        await b.wait(pageHasKeyboard);
        await b.wait(async () => (await caret()) !== 'null');
        for (let i = 0; i < 3; i++) await b.key('ArrowLeft', ['Shift']);
        await chooseFromMenu(b, hook('toolbar.character-style'), 'aside').catch(async (error) => {
            throw Error(
                `${error.message}: ${await b.evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(hook('toolbar.character-style'))});return JSON.stringify([!!e,e?.disabled,${jsWhy('e')},e?.choices,e&&getComputedStyle(e).display, e?.getClientRects().length])})()`)}`,
            );
        });
        await until(listed.replace('{Two}', '{TwoX}').replace('{One}', '{\\format(aside){One}}'));

        stage = 'in a 1280 pixel window Character style is under More controls';
        await b.viewport(1280, 800);
        await b.wait(() => b.evaluate(`!document.querySelector(${jsHook('toolbar.more')}).hidden`));
        await b.clickElement(hook('toolbar.more'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('toolbar.character-style')}).getClientRects().length>0`,
            ),
        );
        await b.key('Escape');
        assert(!b.errors.length, JSON.stringify(b.errors));
        console.log(`PASS toolbar inserts at a blank page's caret (${route})`);
    });
} catch (error) {
    throw Error(`${stage}: ${error.message}`, { cause: error });
} finally {
    await app.close();
}
