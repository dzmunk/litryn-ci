// Design from File → New → Blank document with the page, its menus and the panels alone
// (EDITOR_GUIDE "A document from a blank page"): no Source, no markup typed. Page › Page Settings
// keeps the page chosen while its fields are changed; Decorations, with no artwork in the
// document, says what one is and offers the header, typed in the top margin; on a page added
// from Pages two rectangles drawn, Shift+click chooses both, Group (Ctrl+G) chooses the group; a
// Layers row's Move By… shows its form, Escape hides it; a row's badge takes a line of its own
// under the name, Hide and Lock kept on the name's line.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { queriesQuiet, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';
import { storySource } from './story_fixture.mjs';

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
        const shown = (selector) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.closest('[hidden]')&&e.getClientRects().length>0})()`,
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&!e.closest('[hidden]')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const title = () =>
            b.evaluate(
                `document.querySelector(${jsHook('properties.title')})?.textContent.trim() ?? ''`,
            );
        // A point of page `n` (1 unless given), in inches from its corner, on screen.
        const point = (x, y, n = 1) =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelectorAll('svg.page')[${n - 1}],p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y}})()`,
            );
        const chosenOnPage = () =>
            b.evaluate(
                `[...${frame}.contentDocument.querySelectorAll('[data-publishing-object][aria-pressed="true"]')].map(g=>g.dataset.publishingObject).sort().join()`,
            );
        const chosenRows = () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('layers.row')})].filter(r=>r.querySelector(${jsHook('layers.select')}).getAttribute('aria-pressed')==='true').map(r=>r.dataset.layer).sort().join()`,
            );

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate('window.confirm=()=>true');

        stage = 'File → New → Blank document, the Design workspace';
        await click(hook('menu.file'));
        await click(hook('file.new'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
        await click(hook('new.create'));
        await b.wait(async () => (await bytes()) === storySource('', ''));
        await ready();
        const blank = await bytes();
        await click(hook('view.workspace-design'));
        const top = await point(2, 1.5);
        await b.click(top.x, top.y);
        await b.wait(async () => (await title()) === 'Text');

        stage = 'Page › Page Settings keeps the page chosen while its fields change';
        await click(hook('menu.page'));
        await click(hook('page-menu.settings'));
        await b.wait(async () => (await title()) === 'Page');
        const margin = `${hookKey('paginate.length', 'margin.left')} input`;
        await click(margin);
        await b.evaluate('document.activeElement.select()');
        await b.type('1.25in');
        await b.key('Enter');
        await b.wait(async () => (await bytes()) !== blank);
        await ready();
        await queriesQuiet(b);
        assert.equal(await title(), 'Page', `${stage}: still the page after the field`);
        const caret = () =>
            b.evaluate(`${frame}.contentWindow.litrynPreview.selectionState().nativeSelection`);
        assert.equal(await caret(), null, 'the blank story has no new text selection');
        // An intentional press right after the edit takes the page back, even at the very
        // stop that would have been offered on opening an empty story.
        const here = await point(2, 1.5);
        await b.click(here.x, here.y);
        await b.wait(async () => (await title()) === 'Text' && (await caret())?.collapsed);
        await click(hook('menu.page'));
        await click(hook('page-menu.settings'));
        await b.wait(async () => (await title()) === 'Page');
        assert.equal(await caret(), null);
        const margined = await bytes();

        stage = 'Decorations, with no artwork, says what one is and writes the header';
        await b.wait(() => shown(hook('decoration.none')));
        assert(!(await shown(hook('decoration.add'))), `${stage}: no Add with nothing to add`);
        await click(hook('decoration.header'));
        // The page's top margin dims for the header's caret, and the page has the keyboard: what
        // is typed is the header's text.
        await b.wait(() =>
            b.evaluate(
                `${frame}.contentDocument.querySelector('[data-margin-shade]')?.getAttribute('data-margin-shade')==='header'`,
            ),
        );
        assert(await b.evaluate(`${frame}.contentDocument.hasFocus()`), `${stage}: page focus`);
        await b.type('Report');
        await b.wait(async () => (await bytes()).includes('Report'));
        await ready();
        // The first letter writes the header; the rest may land as a step of its own.
        for (let had; (had = await bytes()) !== margined; ) {
            await click(hook('edit.undo'));
            await b.wait(async () => (await bytes()) !== had);
            await ready();
        }
        assert.equal(await bytes(), margined, `${stage}: Undo takes the header away`);

        stage = 'Add Page; two rectangles drawn on it, Shift+click chooses both, as Layers does';
        await click(hook('pages.add'));
        await b.wait(async () => /\n\\page(?=\n|$)/.test(await bytes()));
        await ready();
        const rectangle = async (x, y) => {
            const before = await bytes();
            await click(hook('tool.rectangle'));
            await b.wait(() =>
                b.evaluate(`!!${frame}.contentDocument.querySelector('[data-publishing-draw]')`),
            );
            await queriesQuiet(b);
            await b.drag(await point(x, y, 2), await point(x + 1, y + 1, 2));
            await b.wait(async () => (await bytes()) !== before);
            await ready();
            await b.wait(async () => (await title()) === 'Rectangle');
        };
        await rectangle(2, 4);
        await rectangle(4.5, 4);
        await click(hook('tool.select'));
        await click(hook('left.layers'));
        const first = await point(2.5, 4.5, 2);
        const second = await point(5, 4.5, 2);
        await b.clicks(first.x, first.y, { count: 1 });
        await b.wait(async () => (await chosenOnPage()).split(',').filter(Boolean).length === 1);
        await b.clicks(second.x, second.y, { count: 1, modifiers: ['Shift'] });
        await b.wait(async () => (await chosenOnPage()).split(',').filter(Boolean).length === 2);
        await b.wait(async () => (await chosenRows()) === (await chosenOnPage()));

        stage = 'Group (Ctrl+G) chooses the group it made';
        const drawn = await bytes();
        await b.key('g', ['Control']);
        await b.wait(async () => (await bytes()).includes('\\group{'));
        await ready();
        await b.wait(async () => (await title()) === 'Group');
        const group = await chosenRows();
        assert.equal(group.split(',').length, 1, `${stage}: one row chosen`);
        assert.equal(
            await b.evaluate(
                `document.querySelector(${jsHook('layers.row')}+'[data-layer="${group}"]').dataset.kind`,
            ),
            'group',
        );

        stage = "a row's Move By… shows its form, Escape hides it; Rename… is off for a group";
        assert(!(await shown(hook('layers.move-form'))), `${stage}: no form before`);
        const row = `${hook('layers.row')}[data-layer="${group}"] ${hook('layers.select')}`;
        await b.evaluate(`document.querySelector(${JSON.stringify(row)}).focus()`);
        await b.key('F10', ['Shift']);
        await b.wait(() => shown(hook('layers.menu-move')));
        assert(
            await b.evaluate(`document.querySelector(${jsHook('layers.menu-rename')}).disabled`),
            `${stage}: a group has no id for Rename to change`,
        );
        await click(hook('layers.menu-move'));
        await b.wait(() => shown(hook('layers.move-form')));
        assert(
            await b.evaluate(
                `document.activeElement===document.querySelector(${jsHook('object.move-x')})`,
            ),
            `${stage}: its field has the keyboard`,
        );
        await b.key('Escape');
        await b.wait(async () => !(await shown(hook('layers.move-form'))));

        stage = "a row's name begins at its level: what a group holds stands further in";
        const starts = await b.evaluate(
            `(()=>{const rows=[...document.querySelectorAll(${jsHook('layers.row')})],at=(r)=>{const t=document.createRange();t.selectNodeContents(r.querySelector(${jsHook('layers.select')}));return t.getBoundingClientRect().left},g=rows.findIndex((r)=>r.dataset.layer==='${group}');return{group:at(rows[g]),held:at(rows[g+1]),second:at(rows[g+2])}})()`,
        );
        assert(
            Math.abs(starts.held - starts.group - 12) < 1 &&
                Math.abs(starts.second - starts.held) < 1,
            `${stage}: ${JSON.stringify(starts)}`,
        );

        stage = "a row's badge takes its own line, Hide and Lock on the name's";
        const eye = `${hook('layers.row')}[data-layer="${group}"] ${hook('layers.visibility')}`;
        await click(eye);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('layers.row')}+'[data-layer="${group}"] '+${JSON.stringify(hook('layers.badge'))})`,
            ),
        );
        const lines = await b.evaluate(
            `(()=>{const r=document.querySelector(${jsHook('layers.row')}+'[data-layer="${group}"]'),t=(s)=>r.querySelector(s).getBoundingClientRect();const n=t(${JSON.stringify(hook('layers.select'))}),e=t(${JSON.stringify(hook('layers.visibility'))}),g=t(${JSON.stringify(hook('layers.badge'))});return{name:n.top,eye:e.top,eyeBottom:e.bottom,badge:g.top}})()`,
        );
        assert(lines.eye < lines.name + 8 && lines.name < lines.eyeBottom, JSON.stringify(lines));
        assert(lines.badge >= lines.eyeBottom - 1, JSON.stringify(lines));
        await click(eye);

        stage = 'Undo takes the group, each rectangle, then the page';
        await click(hook('edit.undo'));
        await b.wait(async () => (await bytes()) === drawn);
        for (let k = 0; k < 3; k++) await click(hook('edit.undo'));
        await b.wait(async () => (await bytes()) === margined);
        console.log(`PASS editor design from a blank document (${route})`);
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
