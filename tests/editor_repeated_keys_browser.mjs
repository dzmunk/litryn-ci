// Hold Enter from the blank starter past fifty pages and the history limit. Backspace
// all the way through the last marker. Check the actual Source and the visible native
// caret, then Undo and Redo the deletion and type on the empty page.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    awaitPublication,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { jsHook } from './editor_hooks.mjs';
import { storySource } from './story_fixture.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
              inspectionAssets:
                  process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });

const blank = await fs.readFile('examples/starters/blank.litryn', 'utf8');
const inStory = (text) => storySource('', text);
// The text deleted, its braces stand together.
const emptied = '\\paginate(text){}\n';
const presses = 1760;
const markers = (n) => inStory('\\blankline\n\n'.repeat(n) + '\\blankline');
const full = markers(presses);
const cycle = 1050;
const frame = jsHook('preview.frame');

// Watch registrations on the two targets that survive in-place publication.
// Keep only counts, never callbacks, abort signals or past publications.
async function watchListeners(b) {
    await b.evaluate(`(()=>{
        const w = document.querySelector(${frame}).contentWindow;
        const field = w.document.activeElement;
        const proto = w.EventTarget.prototype;
        const add = proto.addEventListener;
        const seen = new WeakMap();
        const counts = { focus: 0, keydown: 0, bound: 0, released: 0, unowned: 0 };
        proto.addEventListener = function(type, callback, options) {
            if ((this === w && type === 'focus') || (this === field && type === 'keydown')) {
                const signal = options?.signal;
                if (!signal) ++counts.unowned;
                else if (!signal.aborted) {
                    let types = seen.get(signal);
                    if (!types) {
                        types = new Set();
                        seen.set(signal, types);
                        ++counts.bound;
                        add.call(signal, 'abort', () => ++counts.released, { once: true });
                    }
                    if (!types.has(type)) {
                        types.add(type);
                        ++counts[type];
                    }
                }
            }
            return add.call(this, type, callback, options);
        };
        window.previewListeners = counts;
    })()`);
}

async function checkListeners(b) {
    const { focus, keydown, bound, released, unowned } =
        await b.evaluate('window.previewListeners');
    assert.equal(focus, bound, 'each publication registered a focus listener');
    assert.equal(keydown, bound, 'each publication registered a focused key handler');
    assert.equal(unowned, 0, 'unscoped preview listener');
    assert(released > 0, 'no preview callbacks retired');
    assert.equal(bound - released, 1, 'only the current publication owns handlers');
}

try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await awaitPublication(b);
        const point = await b.evaluate(
            '(()=>{const f=document.querySelector(' +
                frame +
                '),s=f.contentDocument.querySelector("svg.page"),r=s.getBoundingClientRect(),a=f.getBoundingClientRect();return {x:a.x+r.left+r.width/2,y:a.y+r.top+r.height/4}})()',
        );
        await b.click(point.x, point.y);
        const shown = async (wanted) => {
            const expected = Buffer.from(wanted).toString('base64');
            await b.wait(() =>
                b.evaluate(
                    "(async()=>{const s=await(await fetch('state')).json();return s.source===" +
                        JSON.stringify(expected) +
                        '})()',
                ),
            );
            await awaitPublication(b);
            await b.wait(() =>
                b.evaluate(
                    '(()=>{const w=document.querySelector(' +
                        frame +
                        ').contentWindow,p=w.litrynPreview?.selectionState(),c=w.document.querySelector("[data-native-edit=caret]")?.getBoundingClientRect();return p?.nativeSelection?.collapsed && p.story==="text" && p.focusPage===p.pages-1 && c && c.top>=0 && c.bottom<=w.innerHeight+1})()',
                ),
            );
            const pages = await b.evaluate(
                'document.querySelector(' +
                    frame +
                    ').contentWindow.litrynPreview.selectionState().pages',
            );
            if (wanted === full) assert(pages >= 50);
            else if (wanted === markers(cycle)) assert(pages >= 30);
            else assert.equal(pages, 1);
        };
        await shown(blank);
        await watchListeners(b);
        for (const immediate of [false, true]) {
            // The first pass checks the last page before reversing. The faster
            // pass reverses while Enter can still be queued and holds Backspace
            // past the start. Undo exposes the exact high-water mark in both.
            const interval = immediate ? 16 : 32;
            await b.repeat('Enter', presses, interval);
            if (!immediate) await shown(full);
            await b.repeat('Backspace', presses + (immediate ? 4 : 1), interval);
            await shown(emptied);
            await b.key('z', ['Control']);
            await shown(full);
            await b.key('y', ['Control']);
            await shown(emptied);
            await checkListeners(b);
        }
        // Delay one exchange so that a full run of real key events arrives
        // while the first key still owns the caret. Switch direction twice
        // before any history command or wait for the blank page.
        await b.evaluate(`(()=>{
            const send=window.fetch;
            const held=new Promise(resolve=>window.releaseKey=resolve);
            window.fetch=async function(at,...rest){
                if (/(^|\\/)(command|exchange)$/.test(String(at?.url??at).split('?')[0])){
                    window.fetch=send;
                    window.keyWaiting=true;
                    await held;
                }
                return send.call(this,at,...rest);
            };
        })()`);
        await b.repeat('Enter', 300, 1);
        assert.equal(await b.evaluate('!!window.keyWaiting'), true);
        await b.evaluate('window.releaseKey()');
        await b.repeat('Enter', cycle - 300, 16);
        await shown(markers(cycle));
        await b.repeat('Backspace', cycle + 1, 16);
        await b.repeat('Enter', cycle, 16);
        await b.repeat('Backspace', cycle + 1, 16);
        await shown(emptied);
        await b.key('z', ['Control']);
        await shown(markers(cycle));
        await b.key('y', ['Control']);
        await shown(emptied);
        await b.type('Z');
        await shown(inStory('Z'));
        await b.key('z', ['Control']);
        await shown(emptied);
        await checkListeners(b);
    });
    console.log(
        'PASS held Enter and Backspace through fifty pages, consecutive reversals, Undo, Redo and resumed typing',
    );
} finally {
    await app.close();
}
