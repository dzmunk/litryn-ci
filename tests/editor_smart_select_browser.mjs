// The Text tool reaches objects too (EDITOR_APP "One tool for text and objects"): a click on text
// over a background box places the caret; a click on the box outside the text frame chooses the
// box; Alt with the click chooses the box behind the text; Escape in the frame's text chooses the
// frame and Enter goes back into its text; a picture placed over the text is chosen by a click on
// it. argv: worker, browser, route (native or wasm).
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
const river = path.resolve('examples/resources/river.png');
// A filled box, painted first; a text frame inside it, painted above it.
const page =
    '\n\\page(width: 8.5in, height: 11in){\n' +
    '  \\rectangle(x: 1in, y: 1in, width: 5in, height: 3in, fill: yellow)\n' +
    '  \\frame(x: 1.5in, y: 1.5in, width: 4in, height: 1.5in){Harbour boats rock against the quay.}\n' +
    '}\n';
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const preview = `${frame}.contentWindow.litrynPreview`;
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
        // Page 1's point (x, y) in inches, on screen.
        const at = (x, y) =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),o=f.getBoundingClientRect(),m=s.getScreenCTM();return{x:o.x+m.a*${x}+m.c*${y}+m.e,y:o.y+m.b*${x}+m.d*${y}+m.f}})()`,
            );
        const textTool = jsHook('tool.text');
        const textToolPressed = () =>
            b.evaluate(`document.querySelector(${textTool}).getAttribute('aria-pressed')`);
        const selectTool = jsHook('tool.select');
        const toolIs = (selector) =>
            b.wait(() =>
                b.evaluate(
                    `document.querySelector(${selector}).getAttribute('aria-pressed')==='true'`,
                ),
            );
        // The kind the Select tool has chosen, by its handle's name ("rectangle", "Image", ...).
        const chosen = () =>
            b.evaluate(
                `${frame}.contentDocument.querySelector('[data-publishing-object][aria-pressed="true"]')?.getAttribute('aria-label').split(/[ .]/)[0]??null`,
            );
        const caret = () =>
            b.evaluate(`${preview}?.selectionState().nativeSelection?.collapsed===true`);
        const clickAt = async (x, y, modifiers = []) => {
            const p = await at(x, y);
            await b.click(p.x, p.y, { modifiers });
        };
        const toText = async () => {
            await b.clickElement(hook('tool.text'));
            await toolIs(textTool);
            await queriesQuiet(b);
        };

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await awaitShownPage(b);
        await ready();
        const file = path.join(process.env.TMPDIR ?? '/tmp', 'smart-select.litryn');
        await fs.writeFile(file, page);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await source()) === page);
        await ready();
        await b.clickElement(hook('view.workspace-design'));
        await toText();

        stage = 'a click on text over the box places the caret';
        await clickAt(1.7, 1.62);
        await b.wait(caret);
        assert.equal(await textToolPressed(), 'true', 'the Text tool stays');

        stage = 'a click between the lines of the frame, over the box, stays the text’s';
        await clickAt(3, 2.6);
        await new Promise((r) => setTimeout(r, 300));
        assert.equal(await textToolPressed(), 'true', 'the Text tool stays');
        assert.equal(await chosen(), null, 'nothing is chosen');

        stage = 'a click on the box outside the frame chooses the box';
        await clickAt(1.2, 3.6);
        await toolIs(selectTool);
        await b.wait(async () => (await chosen()) === 'rectangle');
        assert.equal(await caret(), false, 'the caret is gone');

        stage = 'Alt with a click in the frame chooses the box behind the text';
        await toText();
        await clickAt(3, 2.6, ['Alt']);
        await toolIs(selectTool);
        await b.wait(async () => (await chosen()) === 'rectangle');

        stage = 'Escape in the frame’s text chooses the frame';
        await toText();
        await clickAt(1.7, 1.62);
        await b.wait(caret);
        await b.key('Escape');
        await toolIs(selectTool);
        await b.wait(async () => (await chosen()) === 'Text');
        await b.wait(() =>
            b.evaluate(
                `${frame}.contentDocument.activeElement?.matches('[data-publishing-frame]')===true`,
            ),
        );

        stage = 'Enter on the chosen frame goes back into its text';
        await b.key('Enter');
        await toolIs(textTool);
        await b.wait(caret);
        assert.equal(await source(), page, 'nothing changed the source');

        stage = 'a picture placed over the text is chosen by a click on it';
        await b.clickElement(hook('tool.select'));
        await b.files(hook('image.place-file'), [river]);
        await toolIs(jsHook('tool.image'));
        await ready();
        await b.drag(await at(3, 1.55), await at(4, 2.2));
        await b.wait(async () => (await source()).includes('\\image('));
        await ready();
        await toText();
        await clickAt(3.5, 1.7);
        await toolIs(selectTool);
        await b.wait(async () => (await chosen()) === 'Image');
    });
    console.log(`PASS the Text tool reaches objects (${route})`);
} catch (error) {
    throw Error(`${stage}: ${error.message}`, { cause: error });
} finally {
    await app.close();
}
