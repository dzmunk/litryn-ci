// A loaded document's caret is in it, as Word's is (EDITOR_APP "The caret"): a document opened
// with no click takes a typed key at the start of its first text; reopened in the same tab it
// goes back to where its caret last rested (Ctrl+End, far down its pages, in view), as it does
// after a reload; a press elsewhere while a document loads keeps the keyboard there, the page
// showing its caret without it; a document with no editable text has no caret; and a starter
// from New takes a typed key with no click, on both routes, in a `\paginate` document. With
// nothing to undo or redo, Ctrl+Z and Ctrl+Y do nothing and say nothing.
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
const page = (paragraphs) =>
    String.raw`\document(width: 6in, height: 4in, margin: 0.5in, font-size: 14pt, hyphenate: false)
\paginate(story){${paragraphs.join('\n\n')}}
`;
const lines = (n, last) => [
    'Alpha opens the story.',
    ...Array.from({ length: n }, (_, i) => `Paragraph ${i + 1} holds a line.`),
    last,
];
const first = page(lines(40, 'Omega ends it.'));
const second = page(['Second document opens here.']);
const large = page(lines(900, 'The large one ends.'));
const empty = '\\document(font-size: 11pt)\n';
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
        // Where the keyboard is, whether the page shows a caret, and whether it stands in view.
        const caret = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f?.contentWindow,d=f?.contentDocument,p=w?.litrynPreview,c=d?.querySelector('[data-native-edit=caret]')?.getBoundingClientRect(),h=d?.documentElement.clientHeight;return{onPage:document.activeElement===f&&d.hasFocus()&&d.activeElement?.getAttribute('aria-label')==='Committed native text input',active:document.activeElement?.dataset?.test??document.activeElement?.tagName,shown:!!p?.selectionState().nativeSelection,inView:!!c&&c.height>0&&c.top>=-0.5&&c.bottom<=h+0.5,focus:[document.hasFocus(),d?.hasFocus(),d?.activeElement?.tagName,d?.activeElement?.getAttribute('aria-label')]}})()`,
            );
        const open = async (name, text) => {
            const file = path.join(b.downloadDir, name);
            await fs.writeFile(file, text);
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await bytes()) === text);
            await ready();
        };
        // A key typed with no click lands where `expected` says, then Undo takes it back.
        const typed = async (what, key, before, expected) => {
            let c = null;
            try {
                await b.wait(async () => (c = await caret()).onPage && c.shown);
            } catch {
                assert.fail(`${stage}: ${what}: the keyboard is on the page: ${JSON.stringify(c)}`);
            }
            assert(c.inView, `${stage}: ${what}: the caret stands in view`);
            await b.type(key);
            await b.wait(async () => (await bytes()) !== before);
            assert.equal(await bytes(), expected, `${stage}: ${what}: the key lands there`);
            await ready();
            await b.key('z', [process.platform === 'darwin' ? 'Meta' : 'Control']);
            await b.wait(async () => (await bytes()) === before);
            await ready();
        };
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await ready();
        await b.evaluate('window.confirm=()=>true');

        stage = 'a document opened takes a key with no click';
        await open('first.litryn', first);
        // With nothing to undo or redo, Ctrl+Z and Ctrl+Y do nothing and say nothing, as Word's.
        for (const k of ['z', 'y']) {
            await b.key(k, [ctrl]);
            await new Promise((resolve) => setTimeout(resolve, 400));
            assert.equal(await bytes(), first, `${stage}: Ctrl+${k.toUpperCase()} changes nothing`);
            const notice = await b.evaluate(
                `(()=>{const n=document.getElementById('notice');return n&&!n.hidden?n.textContent:''})()`,
            );
            assert.equal(notice, '', `${stage}: Ctrl+${k.toUpperCase()} says nothing`);
        }
        await typed('at its first text', 'Q', first, first.replace('Alpha', 'QAlpha'));

        stage = 'reopened, a document goes back to where its caret rested';
        await b.key('End', [ctrl]);
        // Typing rests and the place is mapped; another document's Open keeps it.
        await new Promise((resolve) => setTimeout(resolve, 1500));
        await open('second.litryn', second);
        await typed('at the other one’s start', 'S', second, second.replace('Second', 'SSecond'));
        await open('first.litryn', first);
        const atEnd = first.replace('ends it.}', 'ends it.Z}');
        await typed('at its story’s end, pages down', 'Z', first, atEnd);
        console.log(`PASS ${stage}`);

        stage = 'a reload';
        await new Promise((resolve) => setTimeout(resolve, 1500));
        await b.navigate(app.url);
        await ready();
        await b.evaluate('window.confirm=()=>true');
        if (route === 'wasm') {
            // The browser route starts again from its starter, a new document: its text's start.
            const starter = await bytes();
            assert.equal(starter, '\\paginate(text){}\n', `${stage}: the starter opens`);
            await typed('in the starter', 'W', starter, '\\paginate(text){W}\n');
        } else {
            assert.equal(await bytes(), first, `${stage}: the host keeps the document`);
            await typed('where it rested', 'Y', first, first.replace('ends it.}', 'ends it.Y}'));
        }
        console.log(`PASS ${stage}`);

        stage = 'a press elsewhere while a document loads keeps the keyboard there';
        await open('second.litryn', second);
        const name = await b.evaluate(
            `(()=>{const r=document.querySelector(${jsHook('file.name')}).getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2}})()`,
        );
        // Whether the large document's page already showed a caret when the press came.
        await b.evaluate(
            `document.addEventListener('pointerdown',()=>{window.pressedAt=${frame}?.contentWindow?.litrynPreview?.identity.publication??null},{capture:true,once:true})`,
        );
        const file = path.join(b.downloadDir, 'large.litryn');
        await fs.writeFile(file, large);
        await b.files(hook('file.open-input'), [file]);
        await b.click(name.x, name.y);
        await b.wait(async () => (await bytes()) === large);
        await ready();
        const shownAt = await b.evaluate(
            `${frame}.contentWindow.litrynPreview.identity.publication`,
        );
        assert.notEqual(
            await b.evaluate('window.pressedAt'),
            shownAt,
            `${stage}: the press came while the document loaded`,
        );
        const c = await caret();
        assert(!c.onPage && c.active === 'file.name', `${stage}: ${JSON.stringify(c)}`);
        assert(c.shown, `${stage}: the page shows its caret without the keyboard`);
        console.log(`PASS ${stage}`);

        stage = 'a document with no editable text has no caret';
        await open('empty.litryn', empty);
        assert.equal((await caret()).shown, false, stage);
        console.log(`PASS ${stage}`);

        stage = 'a starter from New takes a key with no click';
        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.new'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
        await b.clickElement('[data-starter=report]');
        await b.wait(async () => (await bytes()).includes('\\heading{Report title}'));
        await ready();
        const report = await bytes();
        await typed(
            'at its heading',
            'Q',
            report,
            report.replace('\\heading{Report title}', '\\heading{QReport title}'),
        );
        console.log(`PASS ${stage}`);
        console.log(
            `PASS a loaded document's caret: typing with no click, the place kept on reopening and reload, a press during the load, no text, a starter (${route}, ${browser})`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
