// Properties fits its panel for every kind of subject at every workspace width: text, a text
// frame, a shape, an image, a group, a table in text and a page, each at 1440, 1280, 900 and 640
// pixels wide. Nothing in the panel scrolls sideways or reaches past its edge: a row too wide
// would give the panel a sideways scrollbar, which takes a press meant for the field under it.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { clickExample, selectObject, withEditorBrowser } from './editor_browser_driver.mjs';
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
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
// The workspace widths the workspace journey holds the layout to.
const WIDTHS = [
    [1440, 1000],
    [1280, 800],
    [900, 700],
    [640, 400],
];
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                ),
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        const title = () =>
            b.evaluate(`document.querySelector(${jsHook('properties.title')}).textContent`);
        const shown = async (kind) => {
            try {
                await b.wait(async () => (await title()) === kind);
            } catch (error) {
                throw Error(`${error.message}: Properties shows ${JSON.stringify(await title())}`);
            }
        };
        // What reaches past the panel's content edge, and how far the panel scrolls sideways;
        // a panel the width hides has nothing to check.
        const overflow = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('properties.body')}),r=p.getBoundingClientRect();if(!r.width||!p.checkVisibility())return{hidden:true};const s=getComputedStyle(p),right=r.left+p.clientWidth-parseFloat(s.paddingRight)+0.5,d=(e)=>e.tagName.toLowerCase()+(e.dataset.test?'['+e.dataset.test+']':'')+(e.dataset.testKey?'{'+e.dataset.testKey+'}':''),wide=[...p.querySelectorAll('*')].filter((e)=>{const b=e.getBoundingClientRect();return b.width>0&&b.right>right&&e.checkVisibility()}).filter((e,k,all)=>!all.includes(e.parentElement)).slice(0,8).map((e)=>d(e)+' '+Math.round(e.getBoundingClientRect().right-right)+'px');return{width:p.clientWidth,scroll:p.scrollWidth-p.clientWidth,wide}})()`,
            );
        const fits = async (kind) => {
            for (const [width, height] of WIDTHS) {
                stage = `${kind} at ${width}x${height}`;
                await b.viewport(width, height);
                // The panel lays out its new width before it is measured.
                await b.evaluate(
                    'new Promise((done)=>requestAnimationFrame(()=>requestAnimationFrame(()=>done(true))))',
                );
                const seen = await overflow();
                console.log(JSON.stringify({ stage, ...seen }));
                if (seen.hidden) continue;
                assert(
                    seen.scroll <= 0 && seen.wide.length === 0,
                    `${stage}: the panel scrolls ${seen.scroll}px sideways; past its edge: ${seen.wide.join(', ')}`,
                );
            }
            await b.viewport(...WIDTHS[0]);
        };
        // The first object on the page whose canvas label begins with `label`.
        const objectNamed = async (label) => {
            const ids = await b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-publishing-object]')].map((e)=>[e.dataset.publishingObject,e.getAttribute('aria-label')??''])`,
            );
            const found = ids.find(([, name]) => name.startsWith(label));
            assert(found, `no ${label} on the page among ${JSON.stringify(ids.map(([, n]) => n))}`);
            return found[0];
        };
        const open = async (example) => {
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, example);
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await ready();
        };

        await b.viewport(...WIDTHS[0]);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('file.new')})`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await ready();

        stage = 'Field Notes opens';
        await open('Field Notes — four pages');

        stage = 'a page';
        await click(hook('menu.file'));
        await click(hook('file.document-settings'));
        await shown('Page');
        await fits('page');

        for (const [kind, label] of [
            ['Text frame', 'Text frame'],
            ['Image', 'Image'],
            ['Group', 'Group'],
        ]) {
            stage = `a ${kind.toLowerCase()}`;
            await selectObject(b, await objectNamed(label));
            await shown(kind);
            await fits(kind.toLowerCase());
        }

        stage = 'a shape';
        {
            const shape = await b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-publishing-object]')].map((e)=>e.getAttribute('aria-label')??'').find((n)=>/^(Rectangle|Ellipse|Line)/.test(n))??''`,
            );
            assert(shape, 'a shape on the page');
            await selectObject(b, await objectNamed(shape));
            await shown(shape.split(' ')[0]);
            await fits('shape');
        }

        stage = 'text';
        await click(hook('tool.text'));
        {
            const id = await objectNamed('Text frame');
            const at = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),g=f.contentDocument.querySelector(${JSON.stringify(`[data-publishing-object=${JSON.stringify(id)}]`)});g.scrollIntoView({block:'center'});const o=f.getBoundingClientRect(),r=g.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+Math.min(r.height/2,24)}})()`,
            );
            await b.click(at.x, at.y);
        }
        await shown('Text');
        await fits('text');

        stage = 'Anchored objects opens';
        await open('Anchored objects');
        stage = 'a table in text';
        await selectObject(b, await objectNamed('Table'));
        await shown('Table');
        await fits('table');

        assert.deepEqual(b.errors, []);
        console.log(
            'PASS Properties fits its panel for text, a frame, a shape, an image, a group, a table and a page at every workspace width',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
