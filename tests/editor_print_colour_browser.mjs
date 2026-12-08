// Text overprint in the running editor (LANGUAGE_12 §5), through visible UI and real input only.
// The Print colour example opens from the gallery; Styles → Edit style sets lead's Overprint in
// print to `fill`, writing `overprint: fill` in the style, one Undo step, then to `none` in place;
// a word that is no overprint is refused with Source unchanged; Undo restores the example. The
// screen shows no overprint, so the preview renders as before. Then the Print-ready example
// exports as PDF/X-4 from the Export dialog (LIVE_PUBLISHING "PDF/X-4"); without its title the
// same export is refused, problem 3227 listed, and Undo restores it. Every step checks the exact
// source bytes.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { clickExample, withEditorBrowser } from './editor_browser_driver.mjs';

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
                  path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
const example = await fs.readFile('examples/print-colour.litryn', 'utf8');
const ready_example = await fs.readFile('examples/print-ready.litryn', 'utf8');
const lead = '\\style(lead, font-size: 13pt, color: harbour)';
assert(example.includes(lead));
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector('#diagnostics').textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
                ),
            );
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await source())}`,
                );
            }
            await ready();
            const now = await state();
            assert.equal(now.renderStatus, 0, now.diagnostic);
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // A select changed with the keyboard, as a person does.
        const choose = async (selector, value) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&[...e.options].some(o=>o.value===${JSON.stringify(value)})})()`,
                ),
            );
            const index = await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.focus();return [...e.options].findIndex(o=>o.value===${JSON.stringify(value)})})()`,
            );
            await b.key('Home');
            for (let i = 0; i < index; i++) await b.key('ArrowDown');
            await b.key('Tab');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
                ),
            );
        };
        const fill = async (selector, value) => {
            await click(selector);
            await b.key('a', ['Control']);
            await b.type(value);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
                ),
            );
        };
        const said = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)})?.textContent??''`);
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector('[data-command=new]')&&!!document.querySelector('#native-frame')?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await b.wait(() => b.evaluate(`!!document.querySelector('#diagnostics')?.textContent`));
        await ready();

        stage = 'the Print colour example opens';
        await click('details.app-menu:first-of-type summary');
        await click('[data-command=examples]');
        await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
        await clickExample(b, 'Print colour');
        await until(example);

        stage = "Styles sets lead's overprint to fill, one Undo step";
        await click('#styles-open');
        await choose('#publishing-declaration', 'lead');
        await choose('#publishing-declaration-field', 'overprint');
        await fill('#publishing-declaration-text', 'fill');
        const step = (await state()).cursor;
        await click('#publishing-declaration-apply');
        const over = example.replace(
            lead,
            '\\style(lead, overprint: fill, font-size: 13pt, color: harbour)',
        );
        await until(over);
        assert.equal((await state()).cursor, step + 1, 'one history step');

        stage = 'none replaces fill in place';
        await fill('#publishing-declaration-text', 'none');
        await click('#publishing-declaration-apply');
        const knock = example.replace(
            lead,
            '\\style(lead, overprint: none, font-size: 13pt, color: harbour)',
        );
        await until(knock);
        assert.equal((await state()).cursor, step + 2, 'one more history step');

        stage = 'a word that is no overprint is refused and changes nothing';
        await fill('#publishing-declaration-text', 'maybe');
        await click('#publishing-declaration-apply');
        await b.wait(async () => (await said('#publishing-action-error')).length > 0);
        assert.equal(await source(), knock);
        assert.equal((await state()).cursor, step + 2);
        await click('#styles-close');
        await click('[data-command=undo]');
        await until(over);
        await click('[data-command=undo]');
        await until(example);
        assert.equal((await state()).cursor, step);
        console.log(
            "PASS text overprint: Styles sets lead's overprint to fill and to none in place, one " +
                'Undo step each; a word that is no overprint is refused',
        );

        stage = 'the Print-ready example exports as PDF/X-4';
        await click('details.app-menu:first-of-type summary');
        await click('[data-command=examples]');
        await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
        await clickExample(b, 'Print-ready');
        await until(ready_example);
        await click('#export-open');
        await click('#publishing-proof-pdfx');
        let pdf = null;
        await b.wait(async () => {
            for (const name of await fs.readdir(b.downloadDir)) {
                if (!name.endsWith('-x4.pdf')) continue;
                const bytes = await fs.readFile(path.join(b.downloadDir, name));
                if (bytes.subarray(-6).toString().includes('%%EOF')) {
                    pdf = bytes.toString('latin1');
                    return true;
                }
            }
            return false;
        });
        assert(pdf.startsWith('%PDF-1.6\n'), 'PDF/X-4 is PDF 1.6');
        assert(pdf.includes('/GTS_PDFXVersion (PDF/X-4)'), 'its version key');
        assert(pdf.includes('<pdfxid:GTS_PDFXVersion>PDF/X-4</pdfxid:GTS_PDFXVersion>'), 'its XMP');
        assert(pdf.includes('/S /GTS_PDFX /OutputConditionIdentifier'), 'its output intent');
        assert(!pdf.includes('/DeviceRGB'), 'no device RGB');
        await b.wait(async () => (await said('#publishing-proof-result')).includes('PDF/X-4'));
        assert.equal(await source(), ready_example, 'export leaves source as it was');

        stage = 'without a title PDF/X-4 is refused, problem 3227 listed';
        const before = (await state()).cursor;
        await click('#document-title');
        await b.key('a', ['Control']);
        await b.key('Backspace');
        await b.wait(() => b.evaluate(`document.querySelector('#document-title').value===''`));
        await click('#document-identity-apply');
        await b.wait(async () => !(await source()).includes('title: "Print-ready"'));
        await ready();
        await click('#publishing-proof-pdfx');
        await b.wait(() =>
            b.evaluate(
                '!!document.querySelector(\'#publishing-preflight-stories li[data-code="3227"]\')',
            ),
        );
        assert((await said('#publishing-proof-result')).includes('PDF/X-4 refused'));
        assert((await said('#publishing-preflight-stories')).includes('PDF/X-4 needs a title'));
        // It stands at the \document, where a title is written: Show in source selects it.
        await click('#publishing-preflight-stories li[data-code="3227"] button');
        await b.wait(() =>
            b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,s=v.state.selection.main;return v.state.sliceDoc(s.from,s.to).startsWith('\\\\document(')})()`,
            ),
        );
        await click('#export-close');
        await click('[data-command=undo]');
        await until(ready_example);
        assert.equal((await state()).cursor, before);
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS PDF/X-4: the Print-ready example exports as PDF/X-4 from the Export dialog; ' +
                'without its title the export is refused with problem 3227',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
