// The House style journey through visible controls: an example opens with its library, the
// Dependencies panel shows its identity, a library edit recomposes the page while the
// document's source and Undo stay untouched, and the panel's own Undo restores the bytes.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const shots = process.env.LITRYN_AUTHORING_SCREENSHOTS || '';
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.navigate(app.url);
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const click = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)}).click()`);
        // The composed pages: line counts and glyph runs, which recomposition changes.
        const paint = () =>
            b.evaluate(
                `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('[data-lines]')].map((e)=>e.dataset.lines+':'+e.innerHTML).join('|')`,
            );
        stage = 'examples';
        await ready();
        await b.evaluate('window.confirm=()=>true');
        await click('[data-command=examples]');
        await b.evaluate(
            `[...document.querySelectorAll('#example-list button')].find(e=>e.textContent==='House style: report').click()`,
        );
        await b.wait(async () => (await state()).name === 'House report.litryn');
        await ready();
        const opened = await state();
        assert.equal(opened.authorized, true, 'the bundled example opens trusted');

        stage = "a library's gradient colours text from its style and its Lua";
        // `house.banner`'s `color: tide` and `\\house.flag`'s doc.color({color = 'tide'}): one
        // gradient, sea to rust across the frame, on "From sea to rust:" and "flag".
        const shades = await b.evaluate(
            `(()=>{const w=document.querySelector('#native-frame').contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.gradient&&g.ink).map(g=>JSON.stringify(g.gradient))})()`,
        );
        assert.equal(shades.length, 18, shades[0]);
        assert(
            shades.every((g) => g === shades[0]),
            shades.join('|'),
        );
        assert.equal(JSON.parse(shades[0]).stops.length, 2, shades[0]);
        // `\\house.outline`'s doc.format({text_stroke = 'pen'}): the library's line strokes the
        // word's glyphs, as a text-stroke written in source does.
        // "outline": seven glyphs, each pen 0.4pt on the page.
        const outlined = await b.evaluate(
            `(()=>{const w=document.querySelector('#native-frame').contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.stroke&&g.ink).map(g=>g.stroke)})()`,
        );
        assert.equal(outlined.length, 7, JSON.stringify(outlined));
        assert(
            outlined.every((s) => Math.abs(s.width - 0.4 / 72) < 1e-9),
            JSON.stringify(outlined[0]),
        );

        stage = 'panel';
        await click('[data-command=dependencies]');
        const panel = () => b.evaluate(`document.querySelector('#dependency-list').textContent`);
        await b.wait(async () => /styles\/house\.litryn/.test(await panel()));
        const text = await panel();
        assert.match(text, /Ready/);
        assert.match(text, /Writable project source/);
        assert.match(text, /house\.body/);
        assert.match(text, /5 declared command/);
        if (shots) await b.screenshot(path.join(shots, 'dependencies.png'));

        stage = 'edit';
        const before = await paint();
        const button = (label) =>
            `[...document.querySelectorAll('#dependency-list button')].find(e=>e.textContent===${JSON.stringify(label)})`;
        await b.evaluate(`${button('Edit')}.click()`);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('#dependency-text').value.includes('font-size: 11pt')`,
            ),
        );
        await b.evaluate(
            `(()=>{const t=document.querySelector('#dependency-text');t.value=t.value.replace('font-size: 11pt','font-size: 16pt');document.querySelector('#dependency-editor').requestSubmit();})()`,
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('#dependencies-message').textContent.startsWith('Applied')`,
            ),
        );
        await ready();
        const edited = await state();
        assert.equal(edited.source, opened.source, 'the document source is unchanged');
        assert.equal(edited.revision, opened.revision, 'no document revision');
        assert.equal(edited.highWater, opened.highWater, 'no document history entry');
        assert((await paint()) !== before, 'the page recomposed from the new library bytes');

        stage = 'undo';
        await b.wait(() => b.evaluate(`!!${button('Undo library change')}`));
        await b.evaluate(`${button('Undo library change')}.click()`);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('#dependencies-message').textContent.startsWith('Restored')`,
            ),
        );
        await ready();
        // Exact equality is proved on canonical facts natively; markup also carries the
        // publication identity, so here the restored page is compared by size alone.
        assert.equal(await paint(), before, 'restoring the bytes restores the page');

        // The library's values are the document's: its string shows as the kicker's text, and
        // its colour and line paint the kicker and heading (LANGUAGE "Project-local libraries").
        stage = 'values';
        await b.evaluate(`${button('Edit')}.click()`);
        // The box opens on the restored bytes, not the text it held before (Edit reads the file).
        await b.wait(() =>
            b.evaluate(
                `(()=>{const t=document.querySelector('#dependency-text').value;return !document.querySelector('#dependency-editor').hidden&&t.includes('font-size: 11pt')&&t.includes('"Autumn edition"');})()`,
            ),
        );
        await b.evaluate(
            `(()=>{const t=document.querySelector('#dependency-text');t.value=t.value.replace('"Autumn edition"','"Winter issue"').replace('m: 60%','m: 30%');document.querySelector('#dependency-editor').requestSubmit();})()`,
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('#dependencies-message').textContent.startsWith('Applied')`,
            ),
        );
        await ready();
        assert((await paint()) !== before, "the library's string and colour reached the page");
        assert.equal((await state()).source, opened.source, 'the document source is unchanged');
        await b.wait(() => b.evaluate(`!!${button('Undo library change')}`));
        await b.evaluate(`${button('Undo library change')}.click()`);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('#dependencies-message').textContent.startsWith('Restored')`,
            ),
        );
        await ready();
        assert.equal(await paint(), before, 'restoring the bytes restores the page');
        await click('#dependencies-close');

        // A bare file opens with its library missing and a located problem; Supply resolves it,
        // and text forwarded through a library command is typed into in the document itself.
        stage = 'supply';
        const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-library-browser-'));
        const library = path.join(directory, 'lib.litryn');
        const documentFile = path.join(directory, 'forward.litryn');
        await fs.copyFile('examples/house-style/styles/house.litryn', library);
        const line = 'Forwarded words that run most of the way across the first line of this page';
        const doc = storySource('\\use(house, file: "lib.litryn")\n\n', `\\house.note{${line}}`);
        await fs.writeFile(documentFile, doc);
        const previous = (await state()).document;
        await b.files('#open-file', [documentFile]);
        await b.wait(async () => (await state()).document !== previous);
        await click('[data-command=dependencies]');
        await b.wait(async () => /Missing file/.test(await panel()));
        await b.evaluate(
            `(()=>{document.querySelector('#dependency-file').click=()=>{};${button('Supply file…')}.click()})()`,
        );
        await b.files('#dependency-file', [library]);
        await b.wait(async () => /Ready/.test(await panel()));
        assert.match(await panel(), /Contains Lua/);
        await click('#dependencies-close');
        await b.wait(() => b.evaluate(`!document.querySelector('[data-command=trust]').hidden`));
        await click('[data-command=trust]');
        await b.wait(async () => (await state()).trusted);
        await ready();

        stage = 'forward';
        const box = await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame'),s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=3;p.y=1.15;const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};})()`,
        );
        await b.click(box.x, box.y);
        await b.type('Z');
        await b.wait(async () =>
            /\\house\.note\{[^}]*Z[^}]*\}/.test(
                Buffer.from((await state()).source, 'base64').toString(),
            ),
        );
        await ready();
        await fs.rm(directory, { recursive: true, force: true });
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
