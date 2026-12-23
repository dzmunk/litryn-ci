// The format buttons keep their state while the letters typed after them land (EDITOR_APP "Calm
// while typing", "Formats at a caret"): on a blank document's page, Strong pressed at the caret
// shows pressed, and while several letters are typed one by one it never turns disabled or
// unpressed, nor does Emphasis grey; the letters are written in \strong. Pressed again, it shows
// unpressed and the next letters are plain. Redo, with nothing to redo, stays disabled throughout.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { pause, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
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
        // `expected`, or any one of a list of spellings the source may take.
        const until = async (expected) => {
            const any = [expected].flat();
            try {
                await b.wait(async () => any.includes(await bytes()));
            } catch (error) {
                throw Error(
                    `${stage}: ${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}`,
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
        const strong = `document.querySelector(${jsHook('format.strong')})`;
        const watched = JSON.stringify({
            'format.strong': hook('format.strong'),
            'format.emphasis': hook('format.emphasis'),
            'menu-bar.redo': hook('menu-bar.redo'),
        });
        // Every state the buttons show from now on, in order.
        const watch = () =>
            b.evaluate(
                `(()=>{const log=window.formatStates=[];const at=${watched};const read=()=>Object.entries(at).map(([n,q])=>{const e=document.querySelector(q);return n+':'+(e.disabled?'disabled':'enabled')+':'+e.getAttribute('aria-pressed')}).join(' ');log.push(read());const o=new MutationObserver(()=>{const r=read();if(log.at(-1)!==r)log.push(r)});for(const q of Object.values(at))o.observe(document.querySelector(q),{attributes:true});window.stopFormatStates=()=>{o.disconnect();return log}})()`,
            );

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('format.strong')})`,
                );
            } catch {
                return false;
            }
        });
        await b.wait(async () => (await bytes()) === blank);
        await ready();

        stage = 'plain letters first';
        await clickPage(2, 1.1);
        await b.type('Plain');
        await until(inStory('Plain'));
        await b.wait(() => b.evaluate(`!${strong}.disabled`));

        stage = 'Strong pressed at the caret';
        await b.clickElement(hook('format.strong'));
        await b.wait(() => b.evaluate(`${strong}.getAttribute('aria-pressed')==='true'`));
        await watch();
        for (const letter of 'bold') {
            await b.type(letter);
            await pause(60);
        }
        await until(inStory('Plain\\strong{bold}'));
        await pause(300);
        const log = await b.evaluate('window.stopFormatStates()');
        assert(
            log.every((s) => s.includes('format.strong:enabled:true')),
            `${stage}: Strong stays enabled and pressed while the letters land: ${JSON.stringify(log)}`,
        );
        assert(
            log.every((s) => s.includes('format.emphasis:enabled:')),
            `${stage}: Emphasis never greys while the letters land: ${JSON.stringify(log)}`,
        );
        assert(
            log.every((s) => s.includes('menu-bar.redo:disabled')),
            `${stage}: Redo stays disabled while typing adds Undo steps: ${JSON.stringify(log)}`,
        );

        stage = 'Strong pressed again';
        await b.clickElement(hook('format.strong'));
        await b.wait(() => b.evaluate(`${strong}.getAttribute('aria-pressed')==='false'`));
        await b.type(' plain');
        // The space lands with the word, or alone first: beside the format's closing brace the
        // encoder keeps a space typed alone explicit (EDITING "Literal spaces"), so the word that
        // follows it is written after `\space()`.
        await until([
            inStory('Plain\\strong{bold} plain'),
            inStory('Plain\\strong{bold}\\space()plain'),
        ]);
        assert.equal(
            await b.evaluate(`${strong}.getAttribute('aria-pressed')`),
            'false',
            `${stage}: Strong shows unpressed in the plain letters`,
        );
        assert(!b.errors.length, JSON.stringify(b.errors));
        console.log(`PASS format buttons keep their state while typing (${route})`);
    });
} catch (error) {
    throw Error(`${stage}: ${error.message}`, { cause: error });
} finally {
    await app.close();
}
