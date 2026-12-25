// A right click on an object on the page selects it and opens its menu, whose items come from the
// registry as the menu bar's do (EDITOR_APP "Object menu"): Duplicate and Delete act on the object
// clicked, one Undo step each; Escape closes the menu and gives the keyboard back to the object.
// On an object in text the menu offers what an object in text takes: Delete removes it.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    queriesQuiet,
    awaitShownPage,
    awaitPublication,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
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
const shape = '\\rectangle(x: 1in, y: 1in, width: 2in, height: 1in)';
const page = `\n\\page(width: 8.5in, height: 11in){\n  ${shape}\n}\n`;
const inText = '\\rectangle(anchor: free, x: 10mm, y: 2mm, width: 1in, height: 0.5in)';
const text = `\n\\paginate(text){The harbour wall ${inText} runs along the quay.}\n`;
const menu = hook('canvas.object-menu');
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const source = async () =>
            Buffer.from(
                (
                    await b.evaluate(
                        `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
                    )
                ).source,
                'base64',
            ).toString();
        const ready = () => awaitPublication(b);
        const until = async (expected) => {
            await b.wait(async () => {
                const now = await source();
                return typeof expected === 'string' ? now === expected : expected.test(now);
            });
            await ready();
        };
        // The middle of the first element `selector` names on the page, on screen, once it is
        // the element a point there reaches.
        const middle = async (selector) => {
            let at = null;
            await b.wait(
                async () =>
                    !!(at = await b.evaluate(
                        `(()=>{const f=${frame},d=f.contentDocument,o=f.getBoundingClientRect(),e=d.querySelector(${JSON.stringify(selector)});if(!e)return null;const r=e.getBoundingClientRect(),x=r.x+r.width/2,y=r.y+r.height/2;return e.contains(d.elementFromPoint(x,y))?{x:o.x+x,y:o.y+y}:null})()`,
                    )),
            );
            return at;
        };
        const shown = () =>
            b.evaluate(
                `(()=>{const m=document.querySelector(${JSON.stringify(menu)});return m?[...m.querySelectorAll('button')].filter(e=>!e.hidden).map(e=>e.querySelector('.kit-menu__label').textContent):null})()`,
            );
        const choose = async (item) => {
            await b.clickElement(item);
            await b.wait(async () => (await shown()) === null);
        };

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await awaitShownPage(b);
        await ready();
        const file = path.join(process.env.TMPDIR ?? '/tmp', 'object-menu.litryn');
        await fs.writeFile(file, page);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until(page);
        await b.clickElement(hook('view.workspace-design'));
        await b.clickElement(hook('tool.select'));

        stage = 'a shape not chosen shows no outline (Figma, Canva)';
        await queriesQuiet(b);
        const outline = () =>
            b.evaluate(
                `(()=>{const r=${frame}.contentDocument.querySelector('[data-publishing-object] rect');return r.getAttribute('stroke-opacity')+(r.hasAttribute('stroke-dasharray')?' dashed':' solid')})()`,
            );
        await b.wait(async () => (await outline()).startsWith('0'));

        stage = 'a right click on a shape selects it and opens its menu';
        const rectangle = await middle('[data-publishing-object]');
        await b.rightClick(rectangle.x, rectangle.y);
        await b.wait(async () => !!(await shown()));
        const items = await shown();
        for (const label of ['Duplicate', 'Delete', 'Rotate Left 90°', 'Show in Source'])
            assert(items.includes(label), `the menu offers ${label}: ${JSON.stringify(items)}`);
        assert.equal(
            await b.evaluate(
                `${frame}.contentDocument.querySelector('[data-publishing-object]').getAttribute('aria-pressed')`,
            ),
            'true',
            'the shape is selected',
        );
        assert.equal(await outline(), '1 solid', 'the chosen shape shows a solid outline');

        stage = 'Duplicate from the menu copies the shape, one Undo step';
        await choose(`${menu} ${hook('object-menu.duplicate')}`);
        await b.wait(async () => (await source()).split('\\rectangle(').length === 3);
        await ready();
        await b.clickElement(hook('menu-bar.undo'));
        await until(page);

        stage = 'Escape closes the menu and the keyboard goes back to the shape';
        await queriesQuiet(b);
        const again = await middle('[data-publishing-object]');
        await b.rightClick(again.x, again.y);
        await b.wait(async () => !!(await shown()));
        await b.key('Escape');
        await b.wait(async () => (await shown()) === null);
        assert.equal(
            await b.evaluate(
                `document.activeElement===${frame}&&!!${frame}.contentDocument.activeElement?.matches('[data-publishing-object]')`,
            ),
            true,
            'the shape has the keyboard again',
        );

        stage = 'Delete from the menu removes the shape';
        await b.rightClick(again.x, again.y);
        await b.wait(async () => !!(await shown()));
        await choose(`${menu} ${hook('object-menu.delete')}`);
        await until({ test: (now) => !now.includes('\\rectangle') && now.includes('\\page(') });

        stage = 'on an object in text the menu deletes it from the text';
        await fs.writeFile(file, text);
        await b.files(hook('file.open-input'), [file]);
        await until(text);
        await b.clickElement(hook('tool.select'));
        await queriesQuiet(b);
        const free = await middle('[data-publishing-free^="text "]');
        await b.rightClick(free.x, free.y);
        await b.wait(async () => !!(await shown()));
        const offered = await shown();
        assert(offered.includes('Delete'), JSON.stringify(offered));
        assert(!offered.includes('Duplicate'), 'an object in text is not duplicated from here');
        assert(!offered.includes('Bring to Front'), 'nor stacked: its text orders it');
        await choose(`${menu} ${hook('object-menu.delete')}`);
        await until({ test: (now) => !now.includes('\\rectangle') && now.includes('quay') });
        assert(!b.errors.length, JSON.stringify(b.errors));
        console.log(`PASS a right click on an object opens its menu (${route})`);
    });
} catch (error) {
    throw Error(`${stage}: ${error.message}`, { cause: error });
} finally {
    await app.close();
}
