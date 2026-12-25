// Every letter on the page has a place for the caret on both its sides (OUTPUT "Clusters and
// graphemes"), also where the face draws several as one glyph, as EB Garamond does the ffi of
// "office". With real keys and clicks the caret stands between them, a key takes one and a letter
// typed there goes between; a selection, a mark and Find hold some of them; a ligature of two
// formats shows its page, and so does a paragraph that begins with a soft hyphen. Each case runs
// with a step at a time and with all of them at once, and those that fail are named together.
// argv: worker, browser, route (native or wasm).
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

const documentOf = (text) =>
    '\\document(width: 6in, height: 4in, margin: 0.5in, font-family: "EB Garamond", ' +
    `font-size: 28pt)\n\\paginate(text){${text}}\n`;
const right = (n) => Array(n).fill('ArrowRight');
const left = (n) => Array(n).fill('ArrowLeft');
const back = (n) => Array(n).fill('Backspace');
const type = (text) => ({ type: text });
// A text, what is done to it from its start, and what it is then. A click and a drag name a place
// by the text's glyph and the part of its paint's width before it.
const cases = [
    ['one ire two', [...right(4), type('fine f')], 'one fine fire two'],
    ['one ire two', [...right(4), type('fx'), ...back(1), type('o')], 'one foire two'],
    ['one offi', ['End', ...back(1)], 'one off'],
    ['one offi', ['End', ...back(3)], 'one o'],
    ['official office', ['End', ...back(9)], 'offici'],
    ['one office', [...right(5), 'Delete'], 'one ofice'],
    ['one office', [...right(6), 'Delete'], 'one ofice'],
    ['office', [...right(2), type('x')], 'ofxfice'],
    ['office', [...right(3), type('x')], 'offxice'],
    ['office', ['End', ...left(4), type('x')], 'ofxfice'],
    ['a flat reef', [...right(3), type('x'), 'End', ...left(1), type('x')], 'a fxlat reexf'],
    ['office', [...right(1), 'Shift+ArrowRight', 'Shift+ArrowRight', type('u')], 'ouice'],
    ['office', ['End', ...left(2), 'Shift+ArrowLeft', 'Shift+ArrowLeft', type('u')], 'ofuce'],
    ['office', ['End', ...left(3), 'Shift+ArrowLeft', type('u')], 'ofuice'],
    ['office', [...right(2), 'Shift+ArrowRight', 'Control+b'], 'of\\strong{f}ice'],
    ['office', [{ click: [1, 0.4] }, type('x')], 'ofxfice'],
    ['office', [{ click: [1, 0.72] }, type('x')], 'offxice'],
    [
        'office',
        [
            {
                drag: [
                    [1, 0.4],
                    [1, 0.72],
                ],
            },
            'Delete',
        ],
        'ofice',
    ],
    [
        'office fine',
        [
            {
                drag: [
                    [1, 0.72],
                    [4, 0.55],
                ],
            },
            type(' '),
        ],
        'off ine',
    ],
    ['f\\color(red){i}re', [...right(1), type('x')], 'fx\\color(red){i}re'],
    ['f\\color(red){i}re', [...right(2), ...back(1), type('a')], 'f\\color(red){a}re'],
    ['of\\-fice', [...right(2), ...back(1), type('n')], 'on\\-fice'],
    // A soft hyphen left at a paragraph's start shows nothing, and the page stays.
    ['a\\-ice', [...right(1), ...back(1), type('s')], 's\\-ice'],
    ['one auto\\-matic', [...right(8), 'Enter', type('s')], 'one auto\n\ns\\-matic'],
    ['\\-ice', ['End', type('s')], '\\-ices'],
];

try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const preview = `${frame}?.contentWindow?.litrynPreview`;
        const source = async () => {
            const bytes = await b.evaluate(
                `(async()=>{const r=await fetch('state');return r.ok?(await r.json()).source:''})()`,
            );
            return Buffer.from(bytes, 'base64').toString();
        };
        const caretShown = () =>
            b.wait(() => b.evaluate(`!!${preview}?.selectionState?.().nativeSelection`));
        const placeOf = ([glyph, part]) =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,svg=w.document.querySelector('svg.page'),` +
                    `g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication)` +
                    `.filter(g=>g.page===0&&g.ink)[${glyph}].ink,r=f.getBoundingClientRect(),` +
                    `q=new w.DOMPoint(g[0]+(g[2]-g[0])*${part},(g[1]+g[3])/2)` +
                    `.matrixTransform(svg.getScreenCTM());return{x:r.x+q.x,y:r.y+q.y}})()`,
            );
        const does = async (step) => {
            if (typeof step === 'string') {
                const keys = step.split('+');
                await b.key(keys.at(-1), keys.slice(0, -1));
            } else if (step.type) {
                await b.type(step.type);
            } else if (step.click) {
                const at = await placeOf(step.click);
                await b.click(at.x, at.y);
            } else {
                await b.drag(await placeOf(step.drag[0]), await placeOf(step.drag[1]));
            }
        };
        const writes = (step) => !!step.type || /^(Backspace|Delete|Enter|Control)/.test(step);
        const open = async (text) => {
            const file = path.join(b.downloadDir, 'letters.litryn');
            await fs.writeFile(file, documentOf(text));
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await source()) === documentOf(text));
            await awaitPublication(b);
            const start = await placeOf([0, 0.02]);
            await b.click(start.x, start.y);
            await caretShown();
            await b.key('Home');
        };
        const run = async ([text, steps, wanted], atOnce) => {
            await open(text);
            for (const step of steps) {
                const before = atOnce || !writes(step) ? null : await source();
                await does(step);
                if (before === null) continue;
                await b.wait(async () => (await source()) !== before);
                await awaitPublication(b);
            }
            await b.wait(async () => (await source()) === documentOf(wanted));
            await awaitPublication(b);
            await caretShown();
        };
        const failed = [];
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await b.evaluate('window.confirm=()=>true');
        for (const each of cases) {
            for (const atOnce of [false, true]) {
                try {
                    await run(each, atOnce);
                } catch (error) {
                    const now = (await source()).split('\\paginate(text)')[1];
                    failed.push(
                        `${JSON.stringify(each)}${atOnce ? ' at once' : ''}: ${now}${error.message}`,
                    );
                }
            }
        }
        console.log(`PASS ${2 * cases.length - failed.length} of ${2 * cases.length} cases`);

        // Find holds the one letter it names: its box is the first half of the glyph of "fi".
        await open('fire');
        await b.key('f', ['Control']);
        await b.type('f');
        const box = () =>
            b.evaluate(
                `(()=>{const w=${frame}.contentWindow,m=w.document.querySelectorAll('[data-native-edit=found]'),` +
                    `g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication)` +
                    `.find(g=>g.page===0&&g.ink).ink,b=m.length===1&&m[0].getBBox();` +
                    `return b&&[b.x,b.x+b.width].map(x=>(x-g[0])/(g[2]-g[0]))})()`,
            );
        await b.wait(async () => !!(await box()));
        const [from, to] = await box();
        if (Math.abs(from) > 0.15 || Math.abs(to - 0.5) > 0.15)
            failed.push(`the f found in "fire" stands from ${from} to ${to} of its glyph`);
        else console.log('PASS Find highlights one letter of a ligature');
        assert.equal(failed.length, 0, `\n${failed.join('\n')}`);
        assert.deepEqual(b.errors, [], 'no error in the browser');
    });
} finally {
    await app.close?.();
}
