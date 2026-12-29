// Properties fits its panel for every kind of subject at every workspace width: text, a text
// frame, a shape, an image, a page, each object written in text (a group, an artwork's use) and a
// table (a caret in a cell), each at 1440, 1280, 900 and 640 pixels wide, every section open. Nothing in the panel scrolls
// sideways or reaches past its edge: a row too wide would give the panel a sideways scrollbar,
// which takes a press meant for the field under it. No label, choice or value is cut short either:
// text wider than its box by any part of a pixel would end in an ellipsis.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    clickExample,
    closeSourcePane,
    openSourcePane,
    queriesQuiet,
    selectObject,
    sourceTextPoint,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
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
        // What reaches past the panel's edge, and how far the panel scrolls sideways; choosing a
        // subject opens the panel where a narrow window makes it a drawer.
        const overflow = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('properties.body')}),r=p.getBoundingClientRect();if(!r.width||!p.checkVisibility())return{hidden:true};const right=r.left+p.clientLeft+p.clientWidth+0.5,d=(e)=>e.tagName.toLowerCase()+(e.dataset.test?'['+e.dataset.test+']':'')+(e.dataset.testKey?'{'+e.dataset.testKey+'}':''),wide=[...p.querySelectorAll('*')].filter((e)=>{const b=e.getBoundingClientRect();return b.width>0&&b.right>right&&e.checkVisibility()}).filter((e,k,all)=>!all.includes(e.parentElement)).slice(0,8).map((e)=>d(e)+' '+Math.round(e.getBoundingClientRect().right-right)+'px');return{width:p.clientWidth,scroll:p.scrollWidth-p.clientWidth,wide}})()`,
            );
        // Each text narrower than its words need, with the width it needs and has. Its words are
        // measured as laid out (a range), as a rounded scrollWidth misses a part of a pixel. An
        // image's alternative text is the person's own sentence, of any length, and scrolls.
        const cut = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('properties.body')}).closest('[role=tabpanel]')??document.querySelector(${jsHook('properties.body')}),pen=document.createElement('canvas').getContext('2d'),found=[];for(const e of p.querySelectorAll('*')){if(e.closest('svg')||!e.checkVisibility()||e.clientWidth<=2)continue;const s=getComputedStyle(e),box=e.getBoundingClientRect().width-parseFloat(s.paddingLeft)-parseFloat(s.paddingRight)-parseFloat(s.borderLeftWidth)-parseFloat(s.borderRightWidth);let need,text;if(e.tagName==='INPUT'){if(!['text','search'].includes(e.type)||e.getAttribute('aria-label')==='Alternative text'||e.labels?.[0]?.textContent==='Alternative text')continue;text=e.value||e.placeholder;pen.font=s.font;need=pen.measureText(text).width}else{if(s.overflowX==='visible'||![...e.childNodes].some((n)=>n.nodeType===3&&n.data.trim()))continue;const r=document.createRange();r.selectNodeContents(e);need=r.getBoundingClientRect().width;text=e.textContent}if(need>box+0.05)found.push((e.closest('[data-test]')?.dataset.test??'')+' '+JSON.stringify(text.trim())+' needs '+need.toFixed(1)+'px, has '+box.toFixed(1))}return found})()`,
            );
        const openSections = async () => {
            await b.evaluate(
                `document.querySelectorAll(${jsHook('properties.body', ' .kit-section__head[aria-expanded=false]')}).forEach((head)=>head.click())`,
            );
            await ready();
        };
        // Every overflow met, reported together once every kind has been seen.
        const overflows = [];
        const fits = async (kind) => {
            await openSections();
            for (const [width, height] of WIDTHS) {
                stage = `${kind} at ${width}x${height}`;
                await b.viewport(width, height);
                // The panel lays out its new width before it is measured.
                await b.evaluate(
                    'new Promise((done)=>requestAnimationFrame(()=>requestAnimationFrame(()=>done(true))))',
                );
                const seen = await overflow();
                console.log(JSON.stringify({ stage, ...seen }));
                assert(!seen.hidden, `${stage}: Properties does not show the subject`);
                if (seen.scroll > 0 || seen.wide.length)
                    overflows.push(
                        `${stage}: the panel scrolls ${seen.scroll}px sideways; past its edge: ${seen.wide.join(', ')}`,
                    );
                for (const text of await cut()) overflows.push(`${stage}: ${text}`);
            }
            await b.viewport(...WIDTHS[0]);
        };
        const frameDoc = `document.querySelector(${jsHook('preview.frame')}).contentDocument`;
        // The Select tool's handles on the shown pages: each one's key and canvas label.
        const handles = async (attribute) => {
            await click(hook('tool.select'));
            await ready();
            // This inventory covers the whole example, including objects on later pages.
            await queriesQuiet(b);
            return b.evaluate(
                `[...${frameDoc}.querySelectorAll('[${attribute}]')].map((e)=>[e.getAttribute(${JSON.stringify(attribute)}),e.getAttribute('aria-label')??''])`,
            );
        };
        // The narrow panel may still be a drawer after the viewport is restored. Check
        // both sides of the iframe boundary before sending one press to the real handle.
        const selectInText = async (key) => {
            stage = `selecting ${key}`;
            const handle = JSON.stringify(`[data-publishing-in-text=${JSON.stringify(key)}] rect`);
            await b.clickAt(`(first)=>{
                const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument;
                const g=d.querySelector(${handle});
                if(!g)return null;
                if(first)g.scrollIntoView({block:'center',inline:'nearest'});
                const r=g.getBoundingClientRect(),o=f.getBoundingClientRect();
                const x=r.left+r.width/2,y=r.top+r.height/2;
                if(!g.parentElement.contains(d.elementFromPoint(x,y)))return null;
                return {x:o.left+x,y:o.top+y,within:f};
            }`);
            const own = JSON.stringify(hookKey('properties.in-text', key));
            await b.wait(() => b.evaluate(`document.querySelector(${own})?.hidden===false`));
        };
        // Wrapping can put these words outside CodeMirror's rendered lines. Scroll to them
        // without changing the selection, then place the caret with one real click.
        const clickSource = async (text) => {
            const view = "document.querySelector('.cm-content').cmTile.root.view";
            const offset = await b.evaluate(`(()=>{
                const v=${view},at=v.state.doc.toString().indexOf(${JSON.stringify(text)});
                if(at<0)return null;
                v.dispatch({effects:v.constructor.scrollIntoView(at+2,{y:'center'})});
                return at+2;
            })()`);
            assert.notEqual(offset, null, `${text} in Source`);
            await b.clickAt(sourceTextPoint(text, 2));
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const s=${view}.state.selection.main;return s.empty&&s.head===${offset}})()`,
                ),
            );
        };
        const checked = new Set();
        // Each kind, by its Properties title in lower case, is checked once, where it is first met.
        const once = async (kind) => {
            if (checked.has(kind)) return;
            checked.add(kind);
            await fits(kind);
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
        await once('page');

        stage = 'objects on the page';
        for (const [key, label] of await handles('data-publishing-object')) {
            const kind = label.startsWith('Text frame')
                ? 'Text frame'
                : label.startsWith('Image')
                  ? 'Image'
                  : label.charAt(0).toUpperCase() + label.split(/[ .]/)[0].slice(1);
            const scope = kind === 'Text frame' || kind === 'Image' ? kind.toLowerCase() : 'shape';
            if (checked.has(scope)) continue;
            stage = `a ${scope}`;
            await selectObject(b, key);
            await shown(kind);
            await once(scope);
        }

        stage = 'text';
        await openSourcePane(b);
        await clickSource('The river begins here');
        await shown('Text');
        await once('text');
        await closeSourcePane(b);

        stage = 'Anchored objects opens';
        // One click on a painted object can ask for its current source while later
        // pages are pending. A retry after completion would hide a refused read.
        await b.evaluate('window.litrynCompletionHeld=true');
        try {
            await open('Anchored objects');
            stage = 'first object before completion';
            await click(hook('tool.select'));
            await ready();
            await selectInText('story 0');
            await shown('Group');
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.pendingPages()`,
                ),
            );
        } finally {
            await b.evaluate('delete window.litrynCompletionHeld');
        }
        stage = 'objects in text';
        for (const [key] of await handles('data-publishing-in-text')) {
            await selectInText(key);
            await once((await title()).toLowerCase());
        }

        stage = 'a table';
        // A caret in a cell: Properties shows its text, in the table.
        await openSourcePane(b);
        await clickSource('High water');
        await shown('Text');
        await once('table');
        await closeSourcePane(b);

        stage = 'every kind';
        assert.deepEqual(overflows, []);
        for (const kind of ['page', 'text', 'text frame', 'shape', 'image', 'group', 'table'])
            assert(checked.has(kind), `${kind} was not met; met ${[...checked].join(', ')}`);
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS Properties fits its panel and shows every text whole for text, a frame, a shape, an image, a group, a table and a page at every workspace width',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
