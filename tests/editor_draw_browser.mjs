// The drawing tools on the documents a person starts from. On the Blank starter's paginate, whose
// generated page holds only its text, a drag with Rectangle, Ellipse or Line writes nothing and
// says why, naming the page and Page › Add Page; on a designed page, the one Add Page writes and
// the Fixed page starter's, each tool draws its shape, one Undo step each.
//
//   node tests/editor_draw_browser.mjs <worker> <browser>
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { awaitEditorLoaded, queriesQuiet, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve('dependencies/fonts/tinos/Tinos-' + f + '.ttf'),
    ),
});
const blank = await fs.readFile('examples/starters/blank.litryn', 'utf8');
const fixed = await fs.readFile('examples/starters/fixed-page.litryn', 'utf8');
// Each drawing tool: its name, its control and what it writes.
const SHAPES = [
    ['rectangle', hook('tool.rectangle'), /\\rectangle\(/g],
    ['ellipse', hook('tool.ellipse'), /\\ellipse\(/g],
    ['line', hook('tool.line'), /\\line\(/g],
];
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        const state = () => b.evaluate("(async()=> (await fetch('state')).json())()");
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return p?.isActive()&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const frame = `document.querySelector(${jsHook('preview.frame')}).contentDocument`;
        const point = (page, x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[${page}],p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y};})()`,
            );
        // Scrolls the canvas so the page's point (x, y), in inches, stands mid-window: a mark the
        // journey draws itself, scrolled into view and taken away.
        const centre = (page, x, y) =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')[${page}],m=document.createElementNS('http://www.w3.org/2000/svg','rect');m.setAttribute('x',${x});m.setAttribute('y',${y});m.setAttribute('width','.01');m.setAttribute('height','.01');s.append(m);m.scrollIntoView({block:'center',inline:'center'});m.remove();})()`,
            );
        const drag = async (page, x, y) => {
            await centre(page, x + 0.5, y + 0.5);
            const from = await point(page, x, y);
            await queriesQuiet(b);
            await b.drag(from, await point(page, x + 1, y + 1));
        };
        const choose = async (control) => {
            await click(control);
            await b.wait(() => b.evaluate(`!!${frame}.querySelector('[data-publishing-draw]')`));
        };
        const count = (text, pattern) => (text.match(pattern) ?? []).length;
        const openStarter = async (id, expected) => {
            const before = (await state()).document;
            await click(hook('menu.file'));
            await click(hook('file.new'));
            await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
            // Create Document is the Blank starter; the list holds the others.
            await click(id === 'blank' ? hook('new.create') : `[data-starter=${id}]`);
            await b.wait(async () => (await state()).document !== before);
            await ready();
            assert.equal(await source(), expected, `${id} copies its starter`);
        };
        // Draws each shape on `page`, one Undo step each, then undoes them all.
        const drawEach = async (page, y) => {
            const start = await source();
            for (const [k, [tool, control, pattern]] of SHAPES.entries()) {
                stage = `${tool} on page ${page + 1}`;
                const before = await source();
                await choose(control);
                await drag(page, 1 + 2 * k, y);
                await b.wait(async () => count(await source(), pattern) > count(before, pattern));
                await ready();
                assert.equal((await state()).cursor, (await state()).steps, 'one step each');
            }
            for (let k = 0; k < SHAPES.length; k++) await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === start);
            await ready();
        };

        stage = 'blank';
        await b.evaluate('window.confirm=()=>true');
        await openStarter('blank', blank);
        // A new document carries no trust state: nothing to run, nothing waiting for trust.
        const fresh = await state();
        assert.equal(fresh.problems.length, 0, 'the Blank starter opens clean');
        assert(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.stale')}).hidden&&document.querySelector(${jsHook('dependencies.trust')}).hidden`,
            ),
            'no trust notice shows for a new document',
        );
        await click(hook('view.workspace-design'));
        // The paginate's page holds only its text: a drag there writes nothing and says why.
        for (const [tool, control] of SHAPES) {
            stage = `${tool} on the paginate's page`;
            await choose(control);
            assert(
                await b.evaluate(`!!${frame}.querySelector('[data-publishing-draw-refused]')`),
                'the generated page takes the tool, to say why it draws nothing',
            );
            await drag(0, 1, 1);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('canvas.error')}).textContent.startsWith("Page 1 is laid out from its paginate's text")`,
                ),
            );
            assert.equal(await source(), blank, 'nothing written');
            assert.equal((await state()).steps, 0, 'no Undo step');
        }

        stage = 'add page';
        await click(hook('pages.add'));
        await b.wait(async () => /\n\\page(?=\n|$)/.test(await source()));
        await ready();
        await drawEach(1, 1);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === blank);

        stage = 'fixed page';
        await openStarter('fixed-page', fixed);
        await click(hook('view.workspace-design'));
        await drawEach(0, 9);
        console.log('PASS drawing on a paginate refuses with its reason; shapes draw on pages');
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
