// Shift+Enter on the page writes a line break (EDITOR_APP "Typing and Undo"), as Word's does:
// `\newline` at the caret, with empty options `()` only where what follows would continue or attach
// to its name (LANGUAGE "Tokens"): before a letter, a digit or a parenthesis, and not before an
// escaped brace or at a paragraph's end; in a caption it is the way to break a line. The caret
// stands at the next line's start; a letter typed after a bare `\newline` brings the `()` with it.
// Backspace there takes the break whole (not yet in a caption, whose planner refuses deletions
// once it holds one), a selection is replaced, and the break is one Undo step.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { openSourcePane, sourceTextPoint, withEditorBrowser } from './editor_browser_driver.mjs';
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
const original = String.raw`\document(width: 6in, height: 4in, margin: 0.5in, font-size: 14pt, hyphenate: false)
\artwork(box){\rectangle(width: 1in, height: 0.3in, fill: black)}
\paginate(story){Alpha beta 7 gamma \{x\} delta (y) end.

\figure{\box(alt: "A box")
\caption{Harbour light at dusk.}}

Omega.}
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
        const until = async (expected) => {
            try {
                await b.wait(async () => (await bytes()) === expected);
            } catch (error) {
                throw Error(
                    `${stage}: ${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}`,
                );
            }
            await ready();
        };
        // The page's selection, its focus's place in the text (the same in any publication of it,
        // where a stop's number is not: pages made exact since number the stops apart) and the
        // caret line drawn over the page: its top end, in the page's document coordinates, and its
        // height; once the drawn caret stands where the engine's caret line is.
        const read = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,d=f.contentDocument,s=w.litrynPreview.selectionState().nativeSelection,c=d.querySelector('[data-native-edit=caret]'),m=c?.getScreenCTM(),ends=m&&[[c.x1,c.y1],[c.x2,c.y2]].map(([x,y])=>new w.DOMPoint(x.baseVal.value,y.baseVal.value).matrixTransform(m)).sort((a,b)=>a.y-b.y),drawn=w.litrynCaret.state();return{collapsed:s?.collapsed??null,focus:s?.focus??null,place:(([,f]=[])=>f?[f.target,f.page,f.logical,f.after].join(':'):null)(w.litrynPreview.selectionState().places??[]),x:ends?Math.round((ends[0].x+w.scrollX)*4)/4:null,y:ends?Math.round((ends[0].y+w.scrollY)*4)/4:null,h:ends?ends[1].y-ends[0].y:null,drawn:drawn?{x:Math.round(drawn.x*4)/4,y:Math.round(drawn.y*4)/4}:null}})()`,
            );
        const caret = async (what) => {
            let c = null;
            try {
                await b.wait(async () => {
                    c = await read();
                    return c.x !== null && c.drawn?.x === c.x && c.drawn?.y === c.y;
                });
            } catch {
                assert.fail(
                    `${stage}: ${what}: the caret is drawn where it stands: ${JSON.stringify(c)}`,
                );
            }
            return c;
        };
        const key = async (name, modifiers = []) => {
            const before = await read();
            await b.key(name, modifiers);
            await b.wait(async () => (await read()).place !== before.place);
            return caret(`${modifiers.join('+')}${modifiers.length ? '+' : ''}${name}`);
        };
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
        // The caret placed in Source before `text` and shown on the page.
        const place = async (text) => {
            const prior = await read();
            const point = sourceTextPoint(text);
            await b.wait(() => b.evaluate(`(${point})(false)!==null`));
            await b.clickAt(point);
            await b.reveal(hook('selection.reveal-document'));
            await b.clickElement(hook('selection.reveal-document'), { y: 10 });
            let c = null;
            try {
                await b.wait(async () => {
                    c = await read();
                    return c.collapsed === true && c.place !== null && c.place !== prior.place;
                });
            } catch {
                assert.fail(`${stage}: the caret is shown on the page: ${JSON.stringify(c)}`);
            }
            return caret('shown on the page');
        };
        // `source` with `insert` at `offset`. A space the break follows stays a space: the planner
        // spells it `\space`, since a space beside `\newline` merges into it (LANGUAGE "Tokens").
        const at = (source, offset, insert) =>
            source[offset - 1] === ' '
                ? source.slice(0, offset - 1) + '\\space' + insert + source.slice(offset)
                : source.slice(0, offset) + insert + source.slice(offset);
        // The line break written before `source[offset]`: `()` ends its name only where the
        // following text would continue it or attach to it.
        const lineBreak = (source, offset) =>
            /^([A-Za-z0-9({[-]|\.[A-Za-z])/.test(source.slice(offset, offset + 2))
                ? '\\newline()'
                : '\\newline';
        const BREAK = '\\newline()';
        const spaced = (source) => source.replace(/\\space(\(\))?/g, ' ');
        // Undo until the source is the original again.
        const restore = async () => {
            for (let i = 0; i < 8 && (await bytes()) !== original; ++i) {
                const now = await bytes();
                await b.key('z', [ctrl]);
                await b.wait(async () => (await bytes()) !== now);
            }
            await until(original);
        };
        // Shift+Enter at `offset` of the source: the line break is written there, the caret drawn
        // at the next line's start; typed text follows the command, ending its name with `()`;
        // Backspace takes the typing, then the line break whole, leaving the text as it was.
        const broken = async (what, offset, before, caption = false) => {
            stage = what;
            await b.key('Enter', ['Shift']);
            const written = at(original, offset, lineBreak(original, offset));
            await until(written);
            const c = await caret('after Shift+Enter');
            assert(
                c.y > before.y + c.h / 2 && (caption || c.x < before.x),
                `${stage}: the caret stands at the next line's start: ${JSON.stringify({ before, c })}`,
            );
            await b.type('Q');
            await until(at(original, offset, `${BREAK}Q`));
            // A caption holding a line break refuses Backspace and Delete in the session's
            // planner: Undo takes the typing and the break there.
            if (caption) {
                await restore();
                console.log(`PASS ${stage}`);
                return;
            }
            // Backspace takes the letter; the `()` it brought stays, ending the name as before.
            await b.key('Backspace');
            await until(at(original, offset, BREAK));
            await b.key('Backspace');
            try {
                await b.wait(async () => spaced(await bytes()) === original);
            } catch {
                assert.fail(`${stage}: Backspace takes the break whole: ${await bytes()}`);
            }
            await ready();
            await restore();
            console.log(`PASS ${stage}`);
        };

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(`!!${frame}?.contentWindow?.litrynPreview`);
            } catch {
                return false;
            }
        });
        await ready();
        const file = path.join(b.downloadDir, 'line-break.litryn');
        await fs.writeFile(file, original);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until(original);
        await ready();
        // The document opens with its caret at its text's start, where the first stage places
        // it: the caret moves to the line's end first, so that placing it is seen.
        await key('End');
        await openSourcePane(b);
        await ready();

        // Before a letter, a digit, a brace, a parenthesis and at the paragraph's end: the
        // following text never joins the command's name.
        // The caret before "Alpha" (or "Harbour"), placed from Source, then moved by keys.
        for (const [what, from, keys, text, after] of [
            ['before a letter', 'Alpha', 6, 'beta 7'],
            ['before a digit', 'Alpha', 11, '7 gamma'],
            ['before a brace', 'Alpha', 19, '\\{x\\}'],
            ['before a parenthesis', 'Alpha', 29, '(y) end'],
            ['at the paragraph’s end', 'Alpha', -1, 'end.', true],
            ['in a caption', 'Harbour', 8, 'light at dusk'],
        ]) {
            stage = what;
            let before = await place(from);
            if (keys < 0) before = await key('End');
            for (let i = 0; i < keys; ++i) before = await key('ArrowRight');
            const offset = original.indexOf(text) + (after ? text.length : 0);
            await broken(`Shift+Enter ${what}`, offset, before, what === 'in a caption');
        }

        stage = 'Shift+Enter is one Undo step';
        await place('Alpha');
        for (let i = 0; i < 6; ++i) await key('ArrowRight');
        const written = at(original, original.indexOf('beta 7'), BREAK);
        assert.equal(written, original.replace('Alpha beta', `Alpha\\space${BREAK}beta`));
        await b.key('Enter', ['Shift']);
        await until(written);
        await b.key('z', [ctrl]);
        await until(original);
        await b.key('y', [ctrl]);
        await until(written);
        await b.key('z', [ctrl]);
        await until(original);
        console.log(`PASS ${stage}`);

        stage = 'Shift+Enter replaces a selection';
        await place('Alpha');
        for (let i = 0; i < 6; ++i) await key('ArrowRight');
        for (let i = 0; i < 4; ++i) await key('ArrowRight', ['Shift']);
        await b.key('Enter', ['Shift']);
        try {
            await b.wait(
                async () => spaced(await bytes()) === original.replace('beta 7', '\\newline 7'),
            );
        } catch {
            assert.fail(`${stage}: the selection is replaced: ${await bytes()}`);
        }
        await ready();
        await restore();
        console.log(`PASS ${stage}`);
        console.log(
            `PASS Shift+Enter writes a line break, \\newline, its name ended by () only before a letter, a digit or a parenthesis, before an escaped brace, at a paragraph's end and in a caption; typing follows it, Backspace takes it whole, Undo and Redo take and give it (${route}, ${browser})`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
