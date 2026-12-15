// Formats turned on or off at the page's caret (EDITOR_APP "Formats at a caret"), as Word's Bold with
// nothing selected: the toolbar shows them at once and Source changes only when text is typed, which
// goes on in them; one turned off in a wrapper parts it and one a heading sets is cleared; a caret
// key drops them; pressed between two letters typed at once, they go with the second.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { openSourcePane, sourceTextPoint, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';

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
const document = (
    body,
) => String.raw`\document(width: 6in, height: 4in, margin: 0.5in, font-size: 14pt, hyphenate: false)
\paginate(story){${body}}
`;
const body = `\\heading{${heading}}\n\nThe quay was \\strong{quiet} at dawn.\n\nGulls`;
const source = document(body);
const text = [heading, 'The quay was quiet at dawn.', 'Gulls'].join('\n');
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
                console.error('TRAIL', JSON.stringify(await b.evaluate('globalThis.__trail ?? null'), null, 0));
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
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
        const undo = async () => {
            await b.key('z', [ctrl]);
            await until(source);
        };
        // The button's state for the caret: pressed or not, once read.
        const strong = `document.querySelector(${jsHook('format.strong')})`,
            emphasis = `document.querySelector(${jsHook('format.emphasis')})`;
        const pressed = async (button, on) => {
            try {
                await b.wait(() =>
                    b.evaluate(
                        `!${button}.disabled&&${button}.getAttribute('aria-pressed')==='${on}'`,
                    ),
                );
            } catch (error) {
                throw Error(
                    `${stage}: pressed ${on}: ${error.message}: ${await b.evaluate(`${button}.outerHTML`)}`,
                );
            }
        };
        // The caret before the character at `at`, or after it.
        const caret = async (at, side = 'before') => {
            const point = glyphOf(await glyphs(), at)[side];
            await b.click(point.x, point.y);
            await b.wait(async () => (await selection())?.collapsed === true);
        };
        const unwritten = async () => assert.equal(await bytes(), source, `${stage}: not written`);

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
        const file = path.join(b.downloadDir, 'caret-formats.litryn');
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

        stage = 'Strong and Emphasis at a paragraph end';
        await caret(text.length - 1, 'after');
        await b.key('End');
        await pressed(strong, false);
        await b.key('b', [ctrl]);
        await pressed(strong, true);
        await b.key('i', [ctrl]);
        await pressed(emphasis, true);
        await unwritten();
        await b.type('xy');
        await until(document(`${body}\\strong{\\emph{xy}}`));
        await pressed(strong, true);
        await undo();

        stage = 'Strong off inside strong text, by its button';
        await caret(text.indexOf('quiet') + 2);
        await pressed(strong, true);
        await click(hook('format.strong'));
        await pressed(strong, false);
        await unwritten();
        await b.type('xy');
        await until(source.replace('\\strong{quiet}', '\\strong{qu}xy\\strong{iet}'));
        await undo();

        stage = 'Strong off in a heading';
        await caret(heading.indexOf('notes') + 2);
        await pressed(strong, true);
        await b.key('b', [ctrl]);
        await pressed(strong, false);
        await b.type('x');
        await until(source.replace('notes', 'no\\format(font-weight: 400){x}tes'));
        await undo();

        stage = 'a caret key drops the format';
        await caret(text.length - 1, 'after');
        await b.key('End');
        await pressed(strong, false);
        await b.key('b', [ctrl]);
        await pressed(strong, true);
        await b.key('ArrowLeft');
        await b.key('ArrowRight');
        await pressed(strong, false);
        await b.type('x');
        await until(document(`${body}x`));
        await undo();

        stage = 'a format turned between two letters typed at once';
        const failed = [];
        for (let round = 0; round < 30; round++) {
            await b.evaluate('globalThis.__trail = []');
            await caret(text.length - 1, 'after');
            await b.key('End');
            await b.type('a');
            await b.key('i', [ctrl]);
            await b.type('b');
            const expected = document(`${body}a\\emph{b}`);
            try {
                await b.wait(async () => (await bytes()) === expected);
            } catch {
                failed.push(round);
                console.error(
                    'ROUND-FAILED',
                    round,
                    JSON.stringify(await bytes()),
                    JSON.stringify(await notice()),
                    JSON.stringify(await b.evaluate('globalThis.__trail ?? null')),
                );
            }
            if (round === 0) console.error('TRAIL-ROUND-0', JSON.stringify(await b.evaluate('globalThis.__trail ?? null')));
            await ready();
            for (let tries = 0; tries < 6 && (await bytes()) !== source; tries++) {
                const before = await bytes();
                await b.key('z', [ctrl]);
                await b.wait(async () => (await bytes()) !== before).catch(() => {});
                await ready();
            }
            assert.equal(await bytes(), source, `round ${round}: undone`);
        }
        console.error('ROUNDS-FAILED', JSON.stringify(failed));
        assert.deepEqual(failed, [], 'every round');
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
