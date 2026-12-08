// Screenshots of the editor's key views, for comparing the look before and after a change to the
// interface (design tokens, the component kit, a rebuilt dialog). Presentation only: it opens
// panels and dialogs as a person does and grants or tests no authority.
//
//   node tests/editor_views_browser.mjs <worker> <browser> <out-dir> [<earlier-dir>] [dark]
//
// Writes <out-dir>/<browser>-<view>.png for every view at 1440×900. With <earlier-dir> it also
// writes <out-dir>/<browser>-diff.json: per view, how many pixels differ from the earlier capture
// of the same view and browser, and the box holding them. `dark` captures with the dark theme
// (data-theme="dark" on the root) as well, as <browser>-dark-<view>.png.
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    clickExample,
    awaitPublication,
    openSourcePane,
    closeSourcePane,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
const [worker, browser = 'google-chrome', out, earlier = '', theme = ''] = process.argv.slice(2);
if (!out) throw Error('Usage: editor_views_browser.mjs <worker> <browser> <out-dir> [earlier]');
await fs.mkdir(out, { recursive: true });
const tag = /firefox/.test(browser) ? 'firefox' : 'chrome';
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const captured = [];
try {
    await withEditorBrowser(browser, async (b) => {
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        // No caret blink, transition or focus ring in the picture: the same view, captured twice,
        // is the same pixels.
        const still = () =>
            b.evaluate(
                `(()=>{if(document.querySelector('style[data-views-still]'))return;const s=document.createElement('style');s.dataset.viewsStill='';s.textContent='*,*::before,*::after{transition:none!important;animation:none!important;caret-color:transparent!important}.cm-cursor{display:none!important}:focus,:focus-visible{outline:none!important}';document.head.append(s);document.activeElement?.blur?.();})()`,
            );
        const shoot = async (name) => {
            await awaitPublication(b, app);
            await still();
            await b.evaluate(
                'new Promise((r)=>requestAnimationFrame(()=>requestAnimationFrame(r)))',
            );
            await new Promise((r) => setTimeout(r, 400));
            for (const dark of theme === 'dark' ? [false, true] : [false]) {
                await b.evaluate(
                    dark
                        ? "void (document.documentElement.dataset.theme='dark')"
                        : "document.documentElement.removeAttribute('data-theme')",
                );
                await new Promise((r) => setTimeout(r, 200));
                const file = `${tag}-${dark ? 'dark-' : ''}${name}.png`;
                await b.screenshot(path.join(out, file));
                captured.push(file);
            }
            await b.evaluate("document.documentElement.removeAttribute('data-theme')");
        };
        const escape = async () => {
            await b.key('Escape');
            await new Promise((r) => setTimeout(r, 150));
        };
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await shoot('start');
        await click(hook('menu.file'));
        await shoot('menu-file');
        await click(hook('file.new'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
        await shoot('new');
        await escape();
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await shoot('examples');
        await clickExample(b, 'Editorial publication');
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('examples.dialog')}).open`),
        );
        await shoot('document');
        await openSourcePane(b);
        await shoot('split');
        await click(hook('menu.find'));
        await shoot('find');
        await escape();
        await closeSourcePane(b);
        await click(hook('view.workspace-design'));
        await shoot('design');
        // A side panel may already be open in Design: open it only when it is closed.
        const shown = (selector) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&e.getClientRects().length>0;})()`,
            );
        const panel = async (name, open, close) => {
            if (!(await shown(close))) await click(open);
            await shoot(name);
            if (await shown(close)) await click(close);
        };
        await panel('pages', hook('pages.toggle'), hook('pages.close'));
        // Properties has no close button: Window › Properties shows and hides it.
        if (!(await shown(hook('properties.panel')))) await click(hook('properties.toggle'));
        await shoot('properties');
        await click(hook('properties.toggle'));
        // File › Document Settings: Properties with nothing selected, Composition among it.
        await click(hook('menu.file'));
        await click(hook('file.document-settings'));
        await b.reveal(hook('composition.form'));
        await shoot('composition');
        await click(hook('properties.toggle'));
        // Window › Styles shows the hidden Properties column with the dock at its foot.
        await click(hook('menu.styles'));
        await shoot('styles');
        await click(hook('export.open'));
        await shoot('export');
        await click(hook('export.close'));
        await click(hook('problems.toggle'));
        await shoot('problems');
        await click(hook('problems.close'));
        await click(hook('menu.file'));
        await click(hook('file.dependencies'));
        await shoot('dependencies');
        await click(hook('dependencies.close'));
        // The Trust notice: a document holding Lua, opened from a file, is not trusted (bundled
        // examples open trusted), so Trust stands above its pages and Dependencies says where
        // its Lua is. Nothing is trusted here.
        const opened = app.snapshot().document;
        await b.files(hook('file.open-input'), [path.resolve('examples/generated-report.litryn')]);
        await b.wait(
            async () =>
                app.snapshot().document !== opened &&
                (await b.evaluate(`!document.querySelector(${jsHook('scripts.trust')}).hidden`)),
        );
        await shoot('trust');
        await click(hook('menu.file'));
        await click(hook('file.dependencies'));
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('dependencies.dialog')}).open`),
        );
        await shoot('trust-dependencies');
        await click(hook('dependencies.close'));
    });
} finally {
    await app.close();
}
if (earlier) {
    // PNG pixels through the browser-free route: Python's Pillow, the one image reader the
    // validation machines have.
    const { execFileSync } = await import('node:child_process');
    const report = execFileSync(
        'python3',
        [
            '-c',
            `import json,sys
from PIL import Image, ImageChops
out={}
for f in sys.argv[3:]:
    a=Image.open(sys.argv[1]+'/'+f).convert('RGB')
    try: b=Image.open(sys.argv[2]+'/'+f).convert('RGB')
    except FileNotFoundError: out[f]={'earlier':None}; continue
    if a.size!=b.size: out[f]={'size':[a.size,b.size]}; continue
    d=ImageChops.difference(a,b).convert('L').point(lambda v:255 if v else 0)
    out[f]={'pixels':sum(1 for v in d.getdata() if v),'box':d.getbbox()}
print(json.dumps(out,indent=1))`,
            out,
            earlier,
            ...captured,
        ],
        { encoding: 'utf8' },
    );
    await fs.writeFile(path.join(out, `${tag}-diff.json`), report);
    console.log(report);
}
console.log(JSON.stringify({ views: captured.length, out }));
