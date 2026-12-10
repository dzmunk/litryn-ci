// Enter and Backspace in a `\block` on the page (EDITING "Enter"), on the bundled Bell Street
// example: in the opening paragraph, `\block(opening){…}`, Enter splits the paragraph inside the
// block and a second Enter adds an empty paragraph at the caret, still inside it; Backspace twice
// gives back the bytes exactly. One Undo restores both Backspaces, a held key's one step (EDITOR_APP
// "Typing and Undo"), and one each Enter. Then Enter and Backspace at once: the bytes come back
// again. Last, in the column-balance example, a space typed at the first heading's end, Left and
// Enter: an empty body paragraph after the heading, as at its end.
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
const source = await fs.readFile(path.resolve('examples/bell-street.litryn'), 'utf8');
const header = '\\block(opening){';
const blockStart = source.indexOf(header) + header.length;
const blockEnd = source.indexOf('}', blockStart);
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const bytes = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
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
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}`,
                );
            }
            await ready();
        };
        const changed = async (from) => {
            await b.wait(async () => (await bytes()) !== from);
            await ready();
            return bytes();
        };
        const onPage = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument;return !!d.querySelector('[data-native-edit=caret]')&&f.contentWindow.litrynPreview.observe().nativeSelection&&document.activeElement===f&&d.hasFocus()})()`,
            );
        // What an edit changed from a to c: where, the bytes it took and the bytes it wrote.
        const change = (a, c) => {
            let at = 0,
                tail = 0;
            while (at < a.length && at < c.length && a[at] === c[at]) ++at;
            while (
                tail < a.length - at &&
                tail < c.length - at &&
                a[a.length - 1 - tail] === c[c.length - 1 - tail]
            )
                ++tail;
            return {
                at,
                taken: a.slice(at, a.length - tail),
                written: c.slice(at, c.length - tail),
            };
        };
        // A click just inside the left edge of the middle glyph of the opening paragraph's second
        // line (the page's lines by baseline, the heading's first): the caret before it.
        const clickInBlock = async () => {
            const p = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink),ys=[...new Set(g.map(g=>Math.round(g.matrix[5]*100)))].sort((a,b)=>a-b),lines=ys.map(y=>g.filter(g=>Math.round(g.matrix[5]*100)===y).sort((a,b)=>a.ink[0]-b.ink[0])),l=lines[2][Math.floor(lines[2].length/2)],svg=w.document.querySelectorAll('svg.page')[0],q=svg.createSVGPoint();q.x=l.ink[0]+(l.ink[2]-l.ink[0])*0.2;q.y=(l.ink[1]+l.ink[3])/2;const s=q.matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+s.x,y:r.y+s.y}})()`,
            );
            await b.click(p.x, p.y);
            await b.wait(onPage);
        };

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `!!document.querySelector(".cm-content")&&!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await ready();
        const file = path.join(b.downloadDir, 'bell-street.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until(source);

        stage = 'Enter twice in the opening block';
        await clickInBlock();
        await b.key('Enter');
        const once = await changed(source);
        // A paragraph break inside the block: a blank line written where the caret stood, the
        // block's header and closing kept.
        const first = change(source, once);
        assert(
            first.at > blockStart &&
                first.at < blockEnd &&
                !first.taken.trim() &&
                first.written.includes('\n\n') &&
                !first.written.trim(),
            `${stage}: the first Enter splits the paragraph inside the block: ${JSON.stringify(first)}`,
        );
        assert.equal(once.split(header).length, source.split(header).length, `${stage}: one block`);
        await b.key('Enter');
        const twice = await changed(once);
        const second = change(once, twice);
        const shift = once.length - source.length;
        assert(
            second.at >= first.at &&
                second.at < blockEnd + shift &&
                !second.taken.trim() &&
                !second.written.replace(/\\blankline(\(\))?/g, '').trim(),
            `${stage}: the second Enter adds an empty paragraph at the caret, in the block: ${JSON.stringify(second)}`,
        );
        assert.equal(
            twice.split(header).length,
            source.split(header).length,
            `${stage}: one block`,
        );

        stage = 'Backspace twice after Enter twice';
        await b.key('Backspace');
        await until(once);
        await b.key('Backspace');
        await until(source);

        stage = 'Undo: the Backspaces at once, then each Enter';
        await b.key('z', ['Control']);
        await until(twice);
        await b.key('z', ['Control']);
        await until(once);
        await b.key('z', ['Control']);
        await until(source);

        stage = 'Enter then Backspace';
        await clickInBlock();
        await b.key('Enter');
        await changed(source);
        await b.key('Backspace');
        await until(source);

        // A space typed at a heading's end is invisible, so Enter just before it is Enter at the
        // heading's end (EDITING "Enter in a heading or a list item"): an empty body paragraph
        // after the heading takes the caret, the heading keeps the space, and the page shows it.
        stage = "Enter before a space typed at a heading's end";
        const harbour = await fs.readFile(path.resolve('examples/column-balance.litryn'), 'utf8');
        const title = 'Notes from the harbour';
        const harbourFile = path.join(b.downloadDir, 'column-balance.litryn');
        await fs.writeFile(harbourFile, harbour);
        await b.files(hook('file.open-input'), [harbourFile]);
        await until(harbour);
        await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),p=f.contentWindow.litrynPreview;f.focus();return p.focusOwner(p.publication)})()`,
        );
        await b.wait(onPage);
        await b.key('Home', ['Control']);
        for (let i = 0; i < title.length; ++i) await b.key('ArrowRight');
        await b.type(' ');
        // The space as the editor writes it at a text's end: `\space`, its name ended or not.
        const spaced = await changed(harbour);
        const heading = spaced.match(
            /\\heading\{Notes from the harbour\\space(?:\{\}|\(\))?\}/,
        )?.[0];
        assert(heading, `${stage}: the typed space ends the heading: ${spaced.slice(0, 700)}`);
        await b.key('ArrowLeft');
        await b.key('Enter');
        const entered = await changed(spaced);
        const added = change(spaced, entered);
        assert(
            entered.includes(heading) &&
                added.at >= spaced.indexOf(heading) + heading.length &&
                !added.taken &&
                added.written.includes('\\blankline{}') &&
                !added.written.replace('\\blankline{}', '').trim(),
            `${stage}: an empty paragraph after the heading, which keeps its space: ${JSON.stringify(added)}`,
        );
        await b.wait(onPage);
        await b.type('X');
        await b.wait(async () => (await bytes()).includes(`${heading}\n\nX\n\nThe harbour wakes`));
        await ready();
        stage = "Undo after Enter before a heading's typed space";
        await b.key('z', ['Control']);
        await until(entered);
        await b.key('z', ['Control']);
        await until(spaced);
        console.log(
            `PASS Enter twice in a block splits its paragraph and adds an empty one inside it; Backspace and Undo give the bytes back; Enter before a space typed at a heading's end adds a body paragraph after it (${route}, ${browser})`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
