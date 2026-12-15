// Select, then apply (EDITOR_APP "Select, then apply"): a selection from a heading into the
// paragraph after it, made as a Word user makes it (a drag on the page, Shift+Down and Shift+End),
// takes Emphasis and Strong with Ctrl+I and Ctrl+B on the selected text of each paragraph, one
// scope inside the heading's braces and one in the paragraph. Bold shows mixed over a heading
// (bold by its style) and plain text; the selection stays, so the same key again removes what it
// made; each change is one Undo step and Redo makes it again, and over a heading bold by its style
// and a paragraph made strong Ctrl+B clears both, the heading's by `\format(font-weight: 400)`.
// A caret the page sets by itself (EDITOR_APP "One keyboard owner": settling after the click that
// made it, restored with a publication) leaves the keyboard in a field of the shell the person
// went to, and takes it when no field holds it.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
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
const heading = 'Harbour notes';
const first = 'The quay was quiet at dawn.';
const second = 'Gulls circled the cranes.';
const document = (
    h,
    a,
    b,
) => String.raw`\document(width: 6in, height: 4in, margin: 0.5in, font-size: 14pt, hyphenate: false)
\paginate(story){\heading{${h}}

${a}

${b}}
`;
const source = document(heading, first, second);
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
                const notice = await b.evaluate(
                    `document.querySelector(${jsHook('status.notice')})?.textContent ?? ''`,
                );
                throw Error(
                    `${stage}: ${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}, notice ${JSON.stringify(notice)}`,
                );
            }
            await ready();
        };
        // A format button's pressed state: "true", "false" or "mixed".
        const BUTTONS = {
            'format.strong': jsHook('format.strong'),
            'format.emphasis': jsHook('format.emphasis'),
        };
        const pressed = (test) =>
            b.evaluate(`document.querySelector(${BUTTONS[test]})?.getAttribute('aria-pressed')`);
        const showsPressed = async (test, expected) => {
            try {
                await b.wait(async () => (await pressed(test)) === expected);
            } catch (error) {
                throw Error(
                    `${stage}: ${error.message}: ${test} pressed ${JSON.stringify(expected)}, have ${JSON.stringify(await pressed(test))}`,
                );
            }
        };
        const selection = () =>
            b.evaluate(
                `(()=>{const s=${frame}.contentWindow.litrynPreview.selectionState().nativeSelection;return s?{collapsed:s.collapsed,anchor:s.anchor,focus:s.focus}:null})()`,
            );
        // The page's inked glyphs in reading order (by line, then along it), each with its
        // screen point near its left or right edge.
        const glyphs = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[0],g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink).map(g=>({ink:g.ink,line:Math.round(g.matrix[5]*100)})).sort((a,b)=>a.line-b.line||a.ink[0]-b.ink[0]),m=svg.getScreenCTM(),r=f.getBoundingClientRect(),at=(x,y)=>{const q=new w.DOMPoint(x,y).matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y}};return g.map(g=>{const y=(g.ink[1]+g.ink[3])/2,w0=g.ink[2]-g.ink[0];return{before:at(g.ink[0]+w0*0.2,y),after:at(g.ink[2]-w0*0.2,y)}})})()`,
            );
        const text = [heading, first, second].join('\n');
        // The glyph of the text's character at `at` (spaces and breaks have none).
        const glyphOf = (g, at) => {
            const index = text.slice(0, at).replace(/\s/g, '').length;
            assert(index < g.length, `${stage}: a glyph for character ${at}`);
            return g[index];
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
        const file = path.join(b.downloadDir, 'select-apply.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until(source);
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
        const shown = () =>
            b.evaluate(`${frame}.contentWindow.litrynPreview.observe().paragraphs.join('\\n')`);
        stage = 'page';
        await b.wait(async () => {
            try {
                return (await shown()) === text;
            } catch {
                return false;
            }
        });
        await ready();

        // A drag from the heading's second word to the end of the paragraph's second word.
        stage = 'drag from the heading into the paragraph';
        const from = text.indexOf('notes'),
            to = text.indexOf('quay') + 'quay'.length;
        const g = await glyphs();
        await b.drag(glyphOf(g, from).before, glyphOf(g, to - 1).after);
        await b.wait(async () => (await selection())?.collapsed === false);
        // The heading is bold by its style, the paragraph is not.
        await showsPressed('format.strong', 'mixed');
        await showsPressed('format.emphasis', 'false');

        stage = 'Ctrl+I over the heading and the paragraph';
        const emphasised = document(
            'Harbour \\emph{notes}',
            '\\emph{The quay} was quiet at dawn.',
            second,
        );
        await b.key('i', [ctrl]);
        await until(emphasised);
        await showsPressed('format.emphasis', 'true');
        stage = 'Ctrl+I again on the selection it left';
        await b.key('i', [ctrl]);
        await until(source);
        await showsPressed('format.emphasis', 'false');

        stage = 'Ctrl+B: the paragraph’s text, the heading bold already';
        const strong = document(heading, '\\strong{The quay} was quiet at dawn.', second);
        await b.key('b', [ctrl]);
        await until(strong);
        await showsPressed('format.strong', 'true');
        stage = 'Ctrl+Z, then Ctrl+Y';
        await b.key('z', [ctrl]);
        await until(source);
        await b.key('y', ['Control']);
        await until(strong);
        // All of it bold now, the heading by its style: Ctrl+B clears all of it, the heading's
        // bold by the weight written over it, as Word clears a heading's bold.
        stage = 'Ctrl+B again clears all of it, the heading included';
        const again = await glyphs();
        await b.drag(glyphOf(again, from).before, glyphOf(again, to - 1).after);
        await b.wait(async () => (await selection())?.collapsed === false);
        await showsPressed('format.strong', 'true');
        await b.key('b', [ctrl]);
        const cleared = document('Harbour \\format(font-weight: 400){notes}', first, second);
        await until(cleared);
        await showsPressed('format.strong', 'false');
        stage = 'Ctrl+Z gives the bold back exactly, then the plain text';
        await b.key('z', [ctrl]);
        await until(strong);
        await b.key('z', [ctrl]);
        await until(source);

        // From the heading's start by Shift+Down twice and Shift+End: three paragraphs, the last
        // to its end.
        stage = 'Shift+Down across three paragraphs';
        const g2 = await glyphs();
        const start = glyphOf(g2, 0).before;
        await b.click(start.x - 2, start.y);
        await b.wait(async () => (await selection())?.collapsed === true);
        await b.key('Home');
        await b.key('ArrowDown', ['Shift']);
        await b.key('ArrowDown', ['Shift']);
        await b.key('End', ['Shift']);
        await b.wait(async () => (await selection())?.collapsed === false);
        await showsPressed('format.emphasis', 'false');
        await b.key('i', [ctrl]);
        await until(document(`\\emph{${heading}}`, `\\emph{${first}}`, `\\emph{${second}}`));
        stage = 'one Ctrl+Z undoes all three';
        await b.key('z', [ctrl]);
        await until(source);

        stage = 'a caret the page restores leaves the keyboard in a shell field';
        const g3 = await glyphs();
        const quay = glyphOf(g3, text.indexOf('quay')).before;
        await b.click(quay.x, quay.y);
        await b.wait(async () => (await selection())?.collapsed === true);
        const style = fieldControl('style-bar.paragraph');
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${JSON.stringify(style)})?.disabled`),
        );
        // The page restores its caret as it does once a publication is adopted, the page told
        // to take the keyboard: where an editing control of the shell holds it, it keeps it.
        const restore = `(()=>{const p=${frame}.contentWindow.litrynPreview;return p.adopted(p.publication,true,true)})()`;
        // Where the keyboard is: the page, or the hooked control of the shell holding it.
        const keyboard = () =>
            b.evaluate(
                `(()=>{const a=document.activeElement;return a===${frame}?'page':(a?.closest?.('[data-test]')?.dataset.test??a?.tagName??null)})()`,
            );
        const restored = async (holder, expected, what) => {
            await b.evaluate(`document.querySelector(${JSON.stringify(holder)}).focus()`);
            assert.notEqual(await keyboard(), 'page', `${stage}: ${what} has the keyboard`);
            assert.equal(await b.evaluate(restore), true, `${stage}: ${what}: the caret restored`);
            assert.equal(await keyboard(), expected, `${stage}: ${what}`);
            if (expected !== 'page') await b.evaluate('document.activeElement.blur()');
        };
        // A field of Properties keeps the keyboard.
        await restored(
            `${hookKey('paragraph.field', 'font-size')} input`,
            'paragraph.field',
            'a field keeps it',
        );
        // A plain button holds none: after Bold, typing goes on in the document.
        await restored(hook('format.strong'), 'page', 'a button gives it up');
        // A dropdown reached with Tab from the control before it keeps it, a choice made with
        // the keys too.
        await b.evaluate(
            `(()=>{const t=document.querySelector(${JSON.stringify(style)});const all=[...document.querySelectorAll('button,input,select,textarea,[tabindex]:not([tabindex="-1"])')].filter((e)=>!e.disabled&&e.getClientRects().length&&e.tabIndex>=0);all[all.indexOf(t)-1].focus()})()`,
        );
        await b.key('Tab');
        assert.equal(await keyboard(), 'style-bar.paragraph', `${stage}: Tab reaches the dropdown`);
        assert.equal(await b.evaluate(restore), true, `${stage}: the caret restored`);
        assert.equal(
            await keyboard(),
            'style-bar.paragraph',
            `${stage}: a dropdown reached by Tab keeps it`,
        );
        await b.evaluate(`document.querySelector(${JSON.stringify(style)}).focus()`);
        await b.key('ArrowDown');
        await b.key('Enter');
        assert.equal(await b.evaluate(restore), true, `${stage}: the caret restored`);
        assert.equal(
            await keyboard(),
            'style-bar.paragraph',
            `${stage}: a dropdown chosen with the keys keeps it`,
        );
        await b.evaluate('document.activeElement.blur()');
        // A dropdown chosen with the mouse gives it back to the page, as Word goes on typing
        // after a style chosen with the mouse: its own style, chosen again, changes nothing.
        await b.clickElement(style);
        const chosen = `${hook('style-bar.paragraph')} [role=menu]:not([hidden]) [aria-checked=true]`;
        await b.clickElement(chosen);
        await b.wait(async () => (await keyboard()) === 'page');
        assert.equal(
            await bytes(),
            source,
            `${stage}: the same style chosen again changes nothing`,
        );
        // With no control holding it, the restored caret takes it.
        await b.evaluate(`document.querySelector(${JSON.stringify(style)}).focus()`);
        await b.evaluate('document.activeElement.blur()');
        assert.equal(await b.evaluate(restore), true, `${stage}: the caret restored again`);
        assert.equal(await keyboard(), 'page', `${stage}: the page takes the keyboard`);
        console.log(
            `PASS Ctrl+I and Ctrl+B on a selection from a heading into a paragraph and across three paragraphs format the selected text of each, Bold shown mixed, the same key again removes it, one Undo step; a caret the page restores leaves the keyboard in a field or a dropdown reached by the keys, takes it from a button, and a dropdown chosen with the mouse gives it back to the page (${route}, ${browser})`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
