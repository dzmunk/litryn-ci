// Commands over a selection of paragraphs, for each shape of selection a person makes, each paragraph's
// bytes kept and one Undo step. Paragraph kinds (EDITING "Paragraph kinds"): Heading, List, Quote
// and Body Text on a caret on the page, Shift+Down across three paragraphs on the page, a drag on
// the page, a range in Source and a Source caret on a heading's header line; Heading on an empty
// paragraph. Levels (EDITING "Levels"): over the items of a list, and a heading among them.
// Properties over a selection (EDITING "Properties over a selection"): a text property set over a
// page drag across two paragraphs is a \format round the selected text of each; a paragraph field
// set over a Source range is written on every paragraph it touches.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { openSourcePane, sourceTextPoint, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, hookKey, jsHook, jsWhy } from './editor_hooks.mjs';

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
const heading = 'Harbour notes';
const first = 'The quay was \\emph{quiet} at dawn.';
const second = 'Gulls circled the cranes.';
const document = (
    body,
) => String.raw`\document(width: 6in, height: 4in, margin: 0.5in, font-size: 14pt, hyphenate: false)
\paginate(story){${body}}
`;
const source = document(`\\heading{${heading}}\n\n${first}\n\n${second}`);
const text = [heading, 'The quay was quiet at dawn.', second].join('\n');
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
        const notice = () =>
            b.evaluate(`document.querySelector(${jsHook('status.notice')})?.textContent ?? ''`);
        const until = async (expected) => {
            try {
                await b.wait(async () => (await bytes()) === expected);
            } catch (error) {
                throw Error(
                    `${stage}: ${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}, notice ${JSON.stringify(await notice())}`,
                );
            }
            await ready();
        };
        const selection = () =>
            b.evaluate(
                `(()=>{const s=${frame}.contentWindow.litrynPreview.selectionState().nativeSelection;return s?{collapsed:s.collapsed}:null})()`,
            );
        // The page's inked glyphs in reading order, each with a screen point near its left or
        // right edge.
        const glyphs = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[0],g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink).map(g=>({ink:g.ink,line:Math.round(g.matrix[5]*100)})).sort((a,b)=>a.line-b.line||a.ink[0]-b.ink[0]),m=svg.getScreenCTM(),r=f.getBoundingClientRect(),at=(x,y)=>{const q=new w.DOMPoint(x,y).matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y}};return g.map(g=>{const y=(g.ink[1]+g.ink[3])/2,w0=g.ink[2]-g.ink[0];return{before:at(g.ink[0]+w0*0.2,y),after:at(g.ink[2]-w0*0.2,y)}})})()`,
            );
        const glyphOf = (g, at) => {
            const index = text.slice(0, at).replace(/\s/g, '').length;
            assert(index < g.length, `${stage}: a glyph for character ${at}`);
            return g[index];
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector, { y: 10 });
        };
        const insert = async (item) => {
            await click(hook('menu.insert'));
            await click(item);
        };
        const bodyText = async () => {
            await click(hook('menu.type'));
            await click(hook('menu.body-text'));
        };
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
        const undo = async () => {
            await b.key('z', [ctrl]);
            await until(source);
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
        const file = path.join(b.downloadDir, 'paragraph-kinds.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until(source);
        await b.wait(async () => {
            try {
                return (
                    (await b.evaluate(
                        `${frame}.contentWindow.litrynPreview.observe().paragraphs.join('\\n')`,
                    )) === text
                );
            } catch {
                return false;
            }
        });
        await ready();

        stage = 'a caret on the page and Heading 2';
        const g = await glyphs();
        const caret = glyphOf(g, text.indexOf('circled')).before;
        await b.click(caret.x, caret.y);
        await b.wait(async () => (await selection())?.collapsed === true);
        await b.key('2', ['Control', 'Alt']);
        await until(
            document(`\\heading{${heading}}\n\n${first}\n\n\\heading(level: 2){${second}}`),
        );
        await undo();

        stage = 'Shift+Down across three paragraphs on the page and Heading 3';
        const g2 = await glyphs();
        const start = glyphOf(g2, 0).before;
        await b.click(start.x - 2, start.y);
        await b.wait(async () => (await selection())?.collapsed === true);
        await b.key('Home');
        await b.key('ArrowDown', ['Shift']);
        await b.key('ArrowDown', ['Shift']);
        await b.key('End', ['Shift']);
        await b.wait(async () => (await selection())?.collapsed === false);
        await b.key('3', ['Control', 'Alt']);
        const headings = document(
            `\\heading(level: 3){${heading}}\n\n\\heading(level: 3){${first}}\n\n` +
                `\\heading(level: 3){${second}}`,
        );
        await until(headings);
        stage = 'Body Text over the three headings';
        await b.key('N', ['Control', 'Shift']);
        await until(document(`${heading}\n\n${first}\n\n${second}`));
        await b.key('z', [ctrl]);
        await until(headings);
        stage = 'one Undo step takes all three back';
        await undo();

        // An empty paragraph made a heading is an empty heading, the caret in it (EDITING "Empty
        // blocks"): the first letter moves neither the caret's line nor its height, taking the
        // letter away keeps the heading, Enter leaves it and Backspace twice takes it away.
        stage = 'an empty paragraph and Heading 1';
        const caretBox = () =>
            b.evaluate(
                `(()=>{const e=${frame}.contentDocument.querySelector('[data-native-edit=caret]');if(!e)return null;const r=e.getBoundingClientRect();return{x:r.x,y:r.y,height:r.height}})()`,
            );
        const body = (tail) => document(`\\heading{${heading}}\n\n${first}\n\n${second}${tail}`);
        const g5 = await glyphs();
        const last = glyphOf(g5, text.length - 1).after;
        await b.click(last.x, last.y);
        await b.wait(async () => (await selection())?.collapsed === true);
        await b.key('End');
        await b.key('Enter');
        await until(body('\n\n\\blankline'));
        await b.key('1', ['Control', 'Alt']);
        await until(body('\n\n\\heading{}'));
        await b.wait(caretBox);
        const empty = await caretBox();
        await b.type('T');
        await until(body('\n\n\\heading{T}'));
        const typed = await caretBox();
        assert(
            Math.abs(typed.y - empty.y) < 1 &&
                Math.abs(typed.height - empty.height) < 1 &&
                typed.x > empty.x,
            `${stage}: the caret's line stays: ${JSON.stringify({ empty, typed })}`,
        );
        await b.key('Backspace');
        await until(body('\n\n\\heading{}'));
        stage = 'an empty heading and Heading 2, Enter and Backspace';
        await b.key('2', ['Control', 'Alt']);
        await until(body('\n\n\\heading(level: 2){}'));
        await b.key('Enter');
        await until(body('\n\n\\heading(level: 2){}\n\n\\blankline'));
        await b.key('Backspace');
        await until(body('\n\n\\heading(level: 2){}'));
        await b.key('Backspace');
        await until(source);

        stage = 'a drag across two paragraphs on the page and Insert List';
        const g3 = await glyphs();
        await b.drag(
            glyphOf(g3, text.indexOf('quay')).before,
            glyphOf(g3, text.indexOf('circled')).after,
        );
        await b.wait(async () => (await selection())?.collapsed === false);
        await insert(hook('insert.list'));
        const listed = (one, two) =>
            document(`\\heading{${heading}}\n\n\\list{\n  \\item{${one}}\n  \\item{${two}}\n}`);
        await until(listed(first, second));
        // Both selected paragraphs are now items. The toolbar and Insert menu agree.
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('toolbar.list')}).getAttribute('aria-pressed')==='true'`,
            ),
        );
        await click(hook('menu.insert'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('insert.list')}).getAttribute('aria-checked')==='true'`,
            ),
        );
        await b.key('Escape');
        stage = 'Heading 2 in the items the list made';
        await b.key('2', ['Control', 'Alt']);
        await until(listed(`\\heading(level: 2){${first}}`, `\\heading(level: 2){${second}}`));
        await b.key('z', [ctrl]);
        await until(listed(first, second));
        stage = 'one level in for the items selected, and out again';
        const nested = (options) =>
            document(
                `\\heading${options}{${heading}}\n\n\\list{\n  \\item{${first}\n    \\list{\n` +
                    `      \\item{${second}}\n    }\n  }\n}`,
            );
        await b.key('ArrowRight', ['Alt', 'Shift']);
        await until(nested(''));
        await b.key('ArrowLeft', ['Alt', 'Shift']);
        await until(listed(first, second));
        for (const before of [nested(''), listed(first, second)]) {
            await b.key('z', [ctrl]);
            await until(before);
        }
        stage = 'one level in for a heading and the items after it, one Undo step';
        await b.key('a', [ctrl]);
        await b.key('ArrowRight', ['Alt', 'Shift']);
        await until(nested('(level: 2)'));
        await b.key('z', [ctrl]);
        await until(listed(first, second));
        await undo();

        stage = 'a range in Source and Insert Quote';
        await openSourcePane(b);
        await b.clickAt(sourceTextPoint('The quay', 0));
        await b.key('ArrowDown', ['Shift']);
        await b.key('ArrowDown', ['Shift']);
        // To the end of its text, short of the story's closing brace on that line.
        await b.key('End', ['Shift']);
        await b.key('ArrowLeft', ['Shift']);
        await insert(hook('insert.quote'));
        const quoted = document(`\\heading{${heading}}\n\n\\quote{${first}\n\n${second}}`);
        await until(quoted);
        await click(hook('menu.insert'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('insert.quote')}).getAttribute('aria-checked')==='true'`,
            ),
        );
        stage = 'Insert Quote again takes the quote away';
        await click(hook('insert.quote'));
        await until(source);
        await b.key('z', [ctrl]);
        await until(quoted);
        stage = 'Body Text over all of Source takes the quote and the heading away';
        await b.key('a', [ctrl]);
        await bodyText();
        await until(document(`${heading}\n\n${first}\n\n${second}`));
        await b.key('z', [ctrl]);
        await until(quoted);
        await undo();

        stage = "a Source caret on the heading's header and Heading 2";
        // Inside `\heading`, before its `{`: the header, whose body is the heading's text.
        await b.clickAt(sourceTextPoint('heading', 3));
        await b.key('2', ['Control', 'Alt']);
        await until(document(`\\heading(level: 2){${heading}}\n\n${first}\n\n${second}`));
        await undo();
        stage = 'a heading with a name stays one, and Body Text says why';
        await b.clickAt(sourceTextPoint('heading', 'heading'.length));
        await b.type('(intro)');
        const named = document(`\\heading(intro){${heading}}\n\n${first}\n\n${second}`);
        await until(named);
        await b.clickAt(sourceTextPoint(heading, 2));
        await click(hook('menu.type'));
        await b.wait(() =>
            b.evaluate(
                `${jsWhy(`document.querySelector(${jsHook('menu.body-text')})`)}.includes('This heading has a name')`,
            ),
        );
        await b.key('Escape');
        await b.key('N', ['Control', 'Shift']);
        await b.wait(async () => (await notice()).includes('This heading has a name'));
        await until(named);
        for (let step = 0; step < 7 && (await bytes()) !== source; ++step) {
            await b.key('z', [ctrl]);
            await ready();
        }
        await until(source);
        // A Properties field, typed once Properties has read the selection: Enter writes it.
        const field = (name) => `${hookKey('paragraph.field', name)} input`;
        const type = async (name, value) => {
            const selector = JSON.stringify(field(name));
            await b.reveal(field(name));
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${selector}),t=document.querySelector(${jsHook('properties.text')});return !!e&&!e.disabled&&!!t?.dataset.revision})()`,
                ),
            );
            await b.evaluate(
                `(()=>{const e=document.querySelector(${selector});e.focus();e.value=${JSON.stringify(value)}})()`,
            );
            await b.key('Enter');
        };

        stage = 'a drag across two paragraphs on the page and a font size in Properties';
        const g4 = await glyphs();
        await b.drag(
            glyphOf(g4, text.indexOf('dawn')).before,
            glyphOf(g4, text.indexOf('Gulls') + 4).after,
        );
        await b.wait(async () => (await selection())?.collapsed === false);
        await type('font-size', '0.25in');
        await until(
            document(
                `\\heading{${heading}}\n\nThe quay was \\emph{quiet} at \\format(font-size: 0.25in){dawn.}` +
                    `\n\n\\format(font-size: 0.25in){Gulls} circled the cranes.`,
            ),
        );
        // Undo from Source: the field keeps Properties' focus and its own undo.
        await b.clickAt(sourceTextPoint('Gulls', 0));
        await undo();

        stage = 'a range in Source across two paragraphs and Space After in Properties';
        await b.clickAt(sourceTextPoint('quiet', 0));
        await b.key('ArrowDown', ['Shift']);
        await b.key('ArrowDown', ['Shift']);
        await type('space-after', '0.25in');
        await until(
            document(
                `\\heading{${heading}}\n\n\\block(space-after: 0.25in){${first}}\n\n` +
                    `\\block(space-after: 0.25in){${second}}`,
            ),
        );
        await b.clickAt(sourceTextPoint('Gulls', 0));
        await undo();
        console.log(
            `PASS Heading, List, Quote and Body Text over a page caret, Shift+Down across three paragraphs, a page drag, a Source range and a Source header caret; an empty heading made, typed in, left and taken away; list items and a heading a level in and out together; a text property over a page drag and a paragraph field over a Source range; bytes kept, one Undo step each (${route}, ${browser})`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
