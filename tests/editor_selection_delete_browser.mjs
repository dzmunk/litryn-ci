// Deleting a selection leaves the caret at the start of what it removed, as Word does (EDITOR_APP
// "Typing and Undo"): a word selected by a double click, by Ctrl+Shift+Right and by Shift+Right,
// a range dragged and one extended by Shift+Down across lines, each deleted by Backspace, by Delete
// or cut by Ctrl+X. At once the page's selection is that one collapsed caret, the engine's caret
// line and the drawn caret stand where a click before the removed text put the caret, and a letter
// typed next lands where the text was.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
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
// A ragged paragraph over three lines and a justified one, no ligature in either: each letter is
// one inked glyph.
const ragged =
    'Alpha bravo charlie delta echo golf hotel india juliet kilo lima mike oscar papa quebec romeo sierra tango uniform victor whiskey yankee zulu, and then once more alpha bravo charlie delta echo golf.';
const justified =
    'Kilo lima mike oscar papa quebec romeo sierra tango uniform victor whiskey yankee zulu alpha bravo charlie delta echo golf hotel india juliet kilo lima mike oscar papa.';
const source = String.raw`\document(width: 6in, height: 4in, margin: 0.5in, font-size: 14pt, hyphenate: false)
\style(set, align: justify)
\paginate(story){${ragged}

\block(set){${justified}}}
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
        // The page's selection, the top of the engine's caret line and of the caret drawn over
        // the page, each in the page's document coordinates.
        const caret = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,d=f.contentDocument,s=w.litrynPreview.selectionState().nativeSelection,c=d.querySelector('[data-native-edit=caret]'),m=c?.getScreenCTM(),ends=m&&[[c.x1,c.y1],[c.x2,c.y2]].map(([x,y])=>new w.DOMPoint(x.baseVal.value,y.baseVal.value).matrixTransform(m)).sort((a,b)=>a.y-b.y),drawn=w.litrynCaret.state();return{selection:s?{collapsed:s.collapsed,anchor:s.anchor,focus:s.focus}:null,line:ends?{x:Math.round((ends[0].x+w.scrollX)*4)/4,y:Math.round((ends[0].y+w.scrollY)*4)/4}:null,drawn:drawn?{x:Math.round((drawn.x)*4)/4,y:Math.round(drawn.y*4)/4}:null}})()`,
            );
        // The page's inked glyphs in reading order (by line, then along it), each with its
        // screen point near its left or right edge and its line.
        const glyphs = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[0],g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink).map(g=>({ink:g.ink,line:Math.round(g.matrix[5]*100)})).sort((a,b)=>a.line-b.line||a.ink[0]-b.ink[0]),m=svg.getScreenCTM(),r=f.getBoundingClientRect(),at=(x,y)=>{const q=new w.DOMPoint(x,y).matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y}};return g.map(g=>{const y=(g.ink[1]+g.ink[3])/2,w0=g.ink[2]-g.ink[0];return{before:at(g.ink[0]+w0*0.2,y),after:at(g.ink[2]-w0*0.2,y),middle:at(g.ink[0]+w0/2,y),line:g.line}})})()`,
            );
        // The glyph of the text's character at `at` (spaces have none).
        const glyphOf = (g, text, at) => {
            const index = text.slice(0, at).replace(/\s/g, '').length;
            assert(index < g.length, `${stage}: a glyph for character ${at}`);
            return g[index];
        };
        const near = (a, c) =>
            !!a && !!c && Math.abs(a.x - c.x) <= 0.75 && Math.abs(a.y - c.y) <= 0.75;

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
        const file = path.join(b.downloadDir, 'selection-delete.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until(source);
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
        // The page's text: its paragraphs as the page shows them. Offsets below are offsets in
        // it, the story's one paragraph.
        const shown = () =>
            b.evaluate(`${frame}.contentWindow.litrynPreview.observe().paragraphs.join('\\n')`);
        const showing = async (expected) => {
            try {
                await b.wait(async () => {
                    try {
                        return (await shown()) === expected;
                    } catch {
                        return false;
                    }
                });
            } catch (error) {
                throw Error(
                    `${stage}: ${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await shown())}`,
                );
            }
            await ready();
        };
        let text = `${ragged}\n${justified}`;
        await showing(text);
        // The start of the `n`th word of the text at or after `after`.
        const word = (n, after = 0) => [...text.slice(after).matchAll(/\S+/g)][n].index + after;

        // One case: `select` makes the selection over [from, to) and `remove` deletes it, with the
        // space after it where one stands before it too (`to` null: whatever it removes from
        // `from`). In ragged text the caret a click before `from`
        // places first is where the deletion must leave it (`same`); justified text sets the
        // line again, so there the drawn caret must stand on the engine's.
        const deleted = async (name, from, to, select, remove, same = true) => {
            stage = name;
            let g = await glyphs();
            const start = glyphOf(g, text, from).before;
            await b.click(start.x, start.y);
            let want = null;
            try {
                await b.wait(async () => {
                    want = await caret();
                    return (
                        want.selection?.collapsed === true &&
                        !!want.line &&
                        near(want.drawn, want.line)
                    );
                });
            } catch {
                assert.fail(`${stage}: a click places the caret: ${JSON.stringify(want)}`);
            }
            g = await glyphs();
            await select(g, from, to);
            await b.wait(async () => (await caret()).selection?.collapsed === false);
            const edits = (await state()).revision;
            await remove();
            await b.wait(async () => (await state()).revision !== edits);
            if (to === null) {
                await ready();
                const now = await shown();
                to = from + text.length - now.length;
                assert(to > from, `${stage}: text was removed: ${JSON.stringify(now)}`);
            } else if (text[from - 1] === ' ' && text[to] === ' ') ++to;
            const removed = text.slice(0, from) + text.slice(to);
            await showing(removed);
            // At once: the selection is one caret at the removed text's start, drawn there.
            let have = null;
            try {
                await b.wait(async () => {
                    have = await caret();
                    return (
                        have.selection?.collapsed === true &&
                        have.selection.anchor === have.selection.focus &&
                        (!same || near(have.line, want.line)) &&
                        near(have.drawn, have.line)
                    );
                });
            } catch {
                assert.fail(
                    `${stage}: the caret stands at the removed text's start, drawn there: ${JSON.stringify({ before: want.line, have })}`,
                );
            }
            // The next letter lands where the text was.
            await b.type('#');
            text = removed.slice(0, from) + '#' + removed.slice(from);
            await showing(text);
        };
        const keys =
            (key, modifiers, count = 1) =>
            async () => {
                for (let i = 0; i < count; ++i) await b.key(key, modifiers);
            };
        // A double click on the word's second letter.
        const doubleClick = async (g, from) => {
            const p = glyphOf(g, text, from + 1).middle;
            await b.clicks(p.x, p.y, { count: 2 });
        };
        // From the caret after the range's last letter back to its start.
        const backward = (key, modifiers, count) => async (g, from, to) => {
            const end = glyphOf(g, text, to - 1).after;
            await b.click(end.x, end.y);
            await b.wait(async () => (await caret()).selection?.collapsed === true);
            await keys(key, modifiers, count)();
        };
        const dragBack = async (g, from, to) =>
            b.drag(glyphOf(g, text, to - 1).after, glyphOf(g, text, from).before);
        const backspace = () => b.key('Backspace');
        const del = () => b.key('Delete');
        const cut = () => b.key('x', [ctrl]);
        const length = (from) => text.slice(from).match(/^\S+/)[0].length;
        const cases = (paragraph, same) =>
            [
                [
                    `${paragraph}: a word a double click selects, Backspace`,
                    1,
                    doubleClick,
                    backspace,
                ],
                [`${paragraph}: a word a double click selects, Delete`, 2, doubleClick, del],
                [
                    `${paragraph}: a word Ctrl+Shift+Right selects, Backspace`,
                    3,
                    keys('ArrowRight', [ctrl, 'Shift']),
                    backspace,
                ],
                [
                    `${paragraph}: a word Ctrl+Shift+Left selects, Delete`,
                    4,
                    backward('ArrowLeft', [ctrl, 'Shift']),
                    del,
                ],
                [
                    `${paragraph}: letters Shift+Right selects, Backspace`,
                    5,
                    keys('ArrowRight', ['Shift'], 3),
                    backspace,
                ],
                [
                    `${paragraph}: letters Shift+Left selects, Delete`,
                    6,
                    backward('ArrowLeft', ['Shift'], 3),
                    del,
                ],
                [`${paragraph}: a word dragged over backward, Backspace`, 7, dragBack, backspace],
                [`${paragraph}: a word a double click selects, Ctrl+X`, 8, doubleClick, cut],
            ].map(([name, n, select, remove]) => [name, n, select, remove, same]);
        for (const [paragraph, same, at] of [
            ['ragged text', true, () => 0],
            ['justified text', false, () => text.indexOf('\n') + 1],
        ])
            for (const [name, n, select, remove] of cases(paragraph, same)) {
                const from = word(n, at());
                // Shift+Right and Shift+Left take three letters.
                const to = from + (/: letters/.test(name) ? 3 : length(from));
                await deleted(name, from, to, select, remove, same);
            }

        // Across lines of the ragged paragraph: from the third word from the end of its first
        // line to the end of the second word of the next, by a drag; then from a word's start by
        // Shift+Down, which reaches the next line where the caret's x falls.
        stage = 'lines';
        const g = await glyphs();
        const line = (i) => glyphOf(g, text, i).line;
        const own = [...text.slice(0, text.indexOf('\n')).matchAll(/\S+/g)];
        const lines = [...new Set(own.map((m) => line(m.index)))];
        assert(lines.length >= 3, `${stage}: the ragged text has three lines`);
        const [first, second] = [0, 1].map((k) => own.filter((m) => line(m.index) === lines[k]));
        assert(first.length >= 4 && second.length >= 3, `${stage}: words on each line`);
        const from = first.at(-3).index,
            to = second[1].index + second[1][0].length;
        await deleted(
            'a range dragged across lines, Backspace',
            from,
            to,
            async (g) => {
                await b.drag(glyphOf(g, text, from).before, glyphOf(g, text, to - 1).after);
            },
            backspace,
        );
        await deleted(
            'a range Shift+Down extends across lines, Delete',
            word(2),
            null,
            keys('ArrowDown', ['Shift']),
            del,
        );
        console.log(
            `PASS deleting a selection leaves the caret at its start, selected by double click, Ctrl+Shift+Right or Left, Shift+Right or Left, a drag either way and Shift+Down, in ragged and justified text, by Backspace, Delete and Ctrl+X (${route}, ${browser})`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
