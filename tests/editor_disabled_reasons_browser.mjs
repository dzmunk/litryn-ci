// No control is grey without saying why (EDITOR_APP "Controls that cannot be used now"). The editor
// is walked through real input: the document it opens with, words selected, the caret in text, a
// rectangle, a line, a text frame and a picture chosen, the tabs of both side panels, every menu,
// both find bars, Edit Style, Reference, Table, Date, Link and Export, and a document with no text at
// all. At each stop every control that shows disabled gives its reason, or is busy with a press.
// Then the pointer rests on Strong, off for a caret in a setting: its tooltip says its name and the
// reason under it, and a press on it says so at once.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    chooseImageFile,
    closeEditStyle,
    openEditStyle,
    openLayers,
    openSourcePane,
    queriesQuiet,
    selectObject,
    sourceTextPoint,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook, jsWhy } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
});
const opened = `\\style(body, font-size: 11pt)
\\document(style: body)

\\page(size: a6){
  \\rectangle(x: 1in, y: 1in, width: 1in, height: 1in, fill: black)
  \\line(x: 0.5in, y: 2.5in, to: (x: 2in, y: 0in))
  \\frame(aside, x: 1in, y: 3in, width: 1.5in, height: 1in)
}
\\story(notes, through: aside){Set aside}

\\paginate(text, size: a6, margin: 12mm){\\heading(one){First part}

Some words stand here.

\\list{
  \\item{One}
  \\item{Two}
}

\\table(rows){
  \\row{North | South}
}}
`;
const MENUS = {
    File: hook('menu.file'),
    Edit: hook('menu.edit'),
    Insert: hook('menu.insert'),
    Type: hook('menu.type'),
    Object: hook('menu.object'),
    Page: hook('menu.page'),
    View: hook('menu.view'),
    Window: hook('menu.window'),
    Help: hook('menu.help'),
};
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const bytes = async () =>
            Buffer.from(
                (await b.evaluate(`(async()=>(await fetch('state')).json())()`)).source,
                'base64',
            ).toString();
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
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const open = async (name, source) => {
            const file = path.join(b.downloadDir, name);
            await fs.writeFile(file, source);
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await bytes()) === source);
            await ready();
        };
        // Every control that is off where it shows, and every item off in a menu that stands open,
        // its submenus' too, that says nothing: by its hook, or as it is written.
        const silent = new Set();
        const look = async (where) => {
            stage = where;
            await queriesQuiet(b);
            const names = await b.evaluate(
                `[...document.querySelectorAll('button,input,select,textarea')].filter((e)=>e.matches(':disabled')&&!e.closest('[data-why],[aria-busy=true]')&&(e.getClientRects().length||e.closest('[role=menu]:not([hidden])'))).map((e)=>{const t=e.closest('[data-test]');return(t?t.dataset.test+(t===e?'':' '+(e.getAttribute('aria-label')||e.textContent.trim()||e.localName)):e.outerHTML.slice(0,120))})`,
            );
            for (const name of names) silent.add(`${where}: ${name}`);
        };
        const menus = async (where) => {
            for (const [name, menu] of Object.entries(MENUS)) {
                await click(menu);
                await look(`${where}, the ${name} menu`);
                await b.key('Escape');
            }
        };
        // The sections of Properties are opened, so that each of their fields shows.
        const properties = async (where) => {
            await b.evaluate(
                `document.querySelectorAll(${jsHook('properties.panel', ' .kit-section__head[aria-expanded="false"]')}).forEach((e)=>e.click())`,
            );
            await look(where);
        };
        const dialog = async (where, selector) => {
            const shown = `document.querySelector(${JSON.stringify(selector)})?.open===true`;
            await b.wait(() => b.evaluate(shown));
            await look(where);
            await b.key('Escape');
            await b.wait(async () => !(await b.evaluate(shown)));
        };
        const words = sourceTextPoint('words', 2);

        await b.viewport(1500, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate('window.confirm=()=>true');
        await look('the document the editor opens with');
        await menus('the document the editor opens with');

        await open('reasons.litryn', opened);
        await properties('a document opened');
        // A shape has no name: it is `#` and its place among the document's objects.
        for (const [id, what] of [
            ['#0', 'a rectangle'],
            ['#1', 'a line'],
            ['aside', 'a text frame'],
        ]) {
            await selectObject(b, id);
            await properties(`${what} chosen`);
            if (id !== '#1') await menus(`${what} chosen`);
        }
        for (const [name, tab] of [
            ['Outline', hook('left.outline')],
            ['Pages', hook('left.pages')],
            ['Swatches', hook('dock.swatches')],
            ['Styles', hook('dock.styles')],
        ]) {
            await click(tab);
            await look(`${name} shown`);
        }
        await openLayers(b);
        await look('Layers shown');
        await click(hook('dock.properties'));

        await openSourcePane(b);
        await b.clickAt(words);
        await properties('the caret in text');
        await menus('the caret in text');
        await click(hook('toolbar.insert'));
        await look('the toolbar’s Insert');
        await b.key('Escape');
        await click(hook('left.outline'));
        await look('Outline, the caret in a paragraph');
        await b.clickAt(sourceTextPoint('First part', 3));
        await look('Outline, the caret in a heading');
        await b.clickAt(sourceTextPoint('North', 2));
        await properties('the caret in a table');
        await b.clickAt(words);
        await b.key('ArrowRight', ['Control', 'Shift']);
        await properties('words selected');
        await menus('words selected');
        await b.key('f', ['Control']);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('search.panel')})`));
        await look('Find in Source');
        await b.type('nowhere');
        await look('Find in Source, nothing found');
        await b.key('Escape');

        await b.clickAt(words);
        await openEditStyle(b, 'body');
        await look('Edit Style');
        await closeEditStyle(b);
        for (const [name, item, asked] of [
            ['Reference', hook('menu.reference'), hook('reference.dialog')],
            ['Table', hook('menu.table'), hook('ask.dialog')],
            ['Link', hook('insert.link'), hook('ask.dialog')],
            ['Date', hook('menu.date'), hook('date.dialog')],
        ]) {
            await b.clickAt(words);
            await click(hook('menu.insert'));
            await click(item);
            await dialog(`${name} asked`, asked);
        }
        await click(hook('export.open'));
        await dialog('Export', hook('export.dialog'));

        stage = 'choosing the inserted figure';
        await b.clickAt(words);
        await click(hook('menu.insert'));
        await chooseImageFile(
            b,
            () => click(hook('insert.figure')),
            path.resolve('examples/resources/gradient.png'),
        );
        await b.wait(async () => (await bytes()).includes('\\figure'));
        // The picture can be visible before the page has its current object handles.
        await queriesQuiet(b);
        await ready();
        await b.clickAt(
            `(first)=>{const f=${frame},e=f.contentDocument.querySelector('svg.page svg[data-image], svg.page image');if(!e)return null;if(first)e.scrollIntoView({block:'center'});const r=e.getBoundingClientRect(),o=f.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2,within:f}}`,
        );
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('structure.figure-form')}).hidden`),
        );
        await properties('a picture chosen');
        await menus('a picture chosen');

        await b.clickElement(hook('preview.pane'));
        await open('empty.litryn', '');
        await properties('no text at all');
        await menus('no text at all');
        await click(hook('export.open'));
        await dialog('Export with no text', hook('export.dialog'));
        assert.deepEqual([...silent].sort(), [], 'every control that is off says why');

        stage = 'the tooltip of a control that is off';
        await open('again.litryn', opened);
        await b.clickAt(sourceTextPoint('font-size', 3));
        await queriesQuiet(b);
        const strong = `document.querySelector(${jsHook('format.strong')})`;
        const why = await b.evaluate(jsWhy(strong));
        assert.match(why, /text/i, 'Strong needs text');
        const at = await b.evaluate(
            `(()=>{const r=${strong}.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2}})()`,
        );
        const lines = () =>
            b.evaluate(
                `[...(document.querySelector('[role=tooltip]')?.children??[])].map((e)=>e.textContent)`,
            );
        await b.move(4, 4);
        await b.move(at.x, at.y);
        await b.wait(async () => (await lines()).length === 2);
        const [name, reason] = await lines();
        assert.match(name, /^Strong/, 'its name');
        assert.equal(reason, why, 'and why it is off');
        await b.move(at.x, at.y + 300);
        await b.wait(async () => (await lines()).length === 0);
        await b.click(at.x, at.y);
        assert.equal((await lines()).at(-1), why, 'a press says so at once');
        assert.equal(await bytes(), opened, 'and changes nothing');
    });
    console.log(JSON.stringify({ browser, reasons: 'ok' }));
} catch (error) {
    console.error(JSON.stringify({ stage }));
    throw error;
} finally {
    await app.close();
}
