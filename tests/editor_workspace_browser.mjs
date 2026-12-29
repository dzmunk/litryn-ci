// Canvas-first workspace layout and keyboard/accessibility checks on the real
// editor: canvas budget, no document-level horizontal scrolling and every menu, tool and
// status control inside the window at desktop, narrow and zoom-equivalent widths and a
// phone's, named controls, visible keyboard focus and reduced motion. Presentation checks
// only; they grant and test no authority.
import assert from 'node:assert/strict';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { jsHook } from './editor_hooks.mjs';
const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const shots = process.env.LITRYN_AUTHORING_SCREENSHOTS || '';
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
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                    );
                } catch {
                    return false;
                }
            });
        const layout = () =>
            b.evaluate(`(()=>{const f=document.querySelector(${jsHook('preview.frame')}).getBoundingClientRect(),visible=e=>{const r=e.getBoundingClientRect();return r.width>0&&r.height>0&&getComputedStyle(e).visibility!=='hidden';};
  const essential=[${jsHook('menu.file')},${jsHook('menu.edit')},${jsHook('menu.insert')},${jsHook('menu.type')},${jsHook('menu.view')},${jsHook('menu.window')},${jsHook('menu.help')},${jsHook('tool.palette', ' button')},${jsHook('view.source-pane')},${jsHook('view.workspace-write')},${jsHook('view.workspace-design')},${jsHook('view.workspace-review')},${jsHook('view.zoom')},${jsHook('view.fit-page')},${jsHook('view.fit-width')},${jsHook('problems.toggle')}].flatMap(s=>[...document.querySelectorAll(s)]).filter(visible).map(e=>{const r=e.getBoundingClientRect();return{id:e.id||e.textContent.trim().slice(0,20),left:r.left,right:r.right,top:r.top,bottom:r.bottom};});
  return{canvas:{width:f.width,height:f.height,left:f.left,right:f.right},scroll:document.scrollingElement.scrollWidth,inner:innerWidth,innerHeight,essential,sourcePane:document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane};})()`);
        for (const [width, height, minimum] of [
            [1440, 1000, [900, 760]],
            [1280, 800, [760, 640]],
            [900, 700, [600, 500]],
            [640, 400, [400, 200]],
            [390, 844, [300, 500]],
        ]) {
            stage = `layout-${width}x${height}`;
            await b.viewport(width, height);
            if (width === 1440) {
                await b.navigate(app.url);
            }
            await ready();
            await new Promise((resolve) => setTimeout(resolve, 300));
            const l = await layout();
            console.log(
                JSON.stringify({ stage, canvas: l.canvas, scroll: l.scroll, inner: l.inner }),
            );
            assert.equal(l.sourcePane, 'closed');
            assert(
                l.canvas.width >= minimum[0] && l.canvas.height >= minimum[1],
                `${stage}: canvas ${l.canvas.width}x${l.canvas.height} below ${minimum}`,
            );
            assert(l.scroll <= l.inner, `${stage}: no document-level horizontal scrolling`);
            for (const e of l.essential)
                assert(
                    e.left >= 0 && e.right <= l.inner + 0.5 && e.bottom <= l.innerHeight,
                    `${stage}: essential control ${e.id} is reachable without scrolling`,
                );
            if (shots)
                await b.screenshot(
                    path.join(
                        shots,
                        `${route}-${b.firefox ? 'firefox' : 'chrome'}-${width}x${height}-workspace.png`,
                    ),
                );
        }
        stage = 'accessible-names';
        await b.viewport(1280, 800);
        await ready();
        const unnamed =
            await b.evaluate(`(()=>{const name=e=>(e.getAttribute('aria-label')||e.getAttribute('title')||(e.id&&document.querySelector('label[for="'+e.id+'"]')?.textContent)||e.closest('label')?.textContent||(e.getAttribute('aria-labelledby')&&document.getElementById(e.getAttribute('aria-labelledby'))?.textContent)||e.textContent||'').trim();
  return [...document.querySelectorAll('button,select,input:not([type=hidden]),summary,textarea')].filter(e=>{const r=e.getBoundingClientRect();return r.width>0&&r.height>0;}).filter(e=>!name(e)).map(e=>e.outerHTML.slice(0,120));})()`);
        assert.deepEqual(unnamed, [], 'every visible control has an accessible name');
        stage = 'keyboard-traversal';
        // Start from the first header control so every browser begins at the same place.
        await b.evaluate(
            `(()=>{document.querySelector(${jsHook('app.home')}).focus();return document.activeElement.classList.contains("brand");})()`,
        );
        const reached = new Set(),
            unfocused = [];
        // One forward pass through the page; leaving the document ends the pass
        // (browsers may drop keyboard focus-visible after focus visits browser chrome).
        let seen = 0;
        for (let i = 0; i < 150; i++) {
            await b.key('Tab');
            const atBody = await b.evaluate(
                'document.activeElement===document.body||!document.hasFocus()',
            );
            if (atBody && seen) break;
            const f = await b.evaluate(
                `(()=>{const e=document.activeElement;if(!e||e===document.body)return null;return{tag:e.tagName,id:e.id,menu:!!e.closest(${jsHook('menu.file')}+','+${jsHook('menu.edit')}+','+${jsHook('menu.view')}),tool:!!e.closest(${jsHook('tool.palette')}),inspector:!!e.closest(${jsHook('properties.panel')}),pages:!!e.closest(${jsHook('pages.panel')}),frame:e.matches(${jsHook('preview.frame')}),indicator:[e,e.parentElement].some(x=>{const c=getComputedStyle(x);return (x===e||x.matches(':focus-within'))&&(c.outlineStyle!=='none'&&parseFloat(c.outlineWidth)>0||c.boxShadow!=='none')})};})()`,
            );
            if (!f) continue;
            seen++;
            for (const k of ['menu', 'tool', 'inspector', 'pages', 'frame'])
                if (f[k]) reached.add(k);
            // A field's ring may be its box's (a kit field, Find a property): the parent's.
            if (!f.frame && !f.indicator) unfocused.push(f.id || f.tag);
        }
        console.log(JSON.stringify({ stage, reached: [...reached], unfocused }));
        for (const k of ['menu', 'tool', 'inspector', 'pages'])
            assert(reached.has(k), `Tab reaches ${k}`);
        assert.deepEqual(unfocused, [], 'keyboard focus is visible on every reached control');
        stage = 'reduced-motion';
        if (!b.firefox) {
            await b.call('Emulation.setEmulatedMedia', {
                features: [{ name: 'prefers-reduced-motion', value: 'reduce' }],
            });
            assert.equal(
                await b.evaluate(
                    `(()=>{const e=document.querySelector(${jsHook('preview.progress')});const was=e.hidden;e.hidden=false;const a=getComputedStyle(e,'::before').animationName;e.hidden=was;return matchMedia('(prefers-reduced-motion: reduce)').matches&&a;})()`,
                ),
                'none',
            );
        }
        assert.deepEqual(b.errors, []);
        console.log(
            JSON.stringify({
                browser: b.version,
                route,
                workspaceLayout: true,
                accessibleNames: true,
                keyboardFocus: true,
                reducedMotion: !b.firefox,
            }),
        );
    });
} catch (error) {
    console.error(JSON.stringify({ stage, route }));
    throw error;
} finally {
    await app.close();
}
