// Text overprint in the running editor (LANGUAGE §5), through visible UI and real input only.
// The Print colour example opens from the gallery; Type › Edit Style sets lead's Overprint to
// `fill`, writing `overprint: fill` in the style, one Undo step, then to `none` in place;
// a word that is no overprint is refused with Source unchanged; Undo restores the example. The
// screen shows no overprint, so the preview renders as before. Then the Print-ready example
// exports as PDF/X-4 from the Export dialog (OUTPUT "PDF/X-4"); without its title the
// same export is refused, problem 3227 listed, and Undo restores it. Every step checks the exact
// source bytes.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    clickExample,
    closeEditStyle,
    openEditStyle,
    setStyleField,
    styleRefusal,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { pdfText } from './pdf_streams.mjs';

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
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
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
        const said = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)})?.textContent??''`);
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('file.new')})&&!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await b.wait(() =>
            b.evaluate(`!!document.querySelector(${jsHook('problems.diagnostics')})?.textContent`),
        );
        await ready();

        stage = 'the Print colour example opens';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Print colour');
        await until(example);

        stage = "Edit Style sets lead's overprint to fill, one Undo step";
        await openEditStyle(b, 'lead');
        const step = (await state()).cursor;
        await setStyleField(b, 'overprint', 'fill');
        const over = example.replace(
            lead,
            '\\style(lead, overprint: fill, font-size: 13pt, color: harbour)',
        );
        await until(over);
        assert.equal((await state()).cursor, step + 1, 'one history step');

        stage = 'none replaces fill in place';
        await openEditStyle(b, 'lead');
        await setStyleField(b, 'overprint', 'none');
        const knock = example.replace(
            lead,
            '\\style(lead, overprint: none, font-size: 13pt, color: harbour)',
        );
        await until(knock);
        assert.equal((await state()).cursor, step + 2, 'one more history step');

        stage = 'a word that is no overprint is refused and changes nothing';
        await openEditStyle(b, 'lead');
        await setStyleField(b, 'overprint', 'maybe');
        await b.wait(async () => (await styleRefusal(b)).length > 0);
        assert.equal(await source(), knock);
        assert.equal((await state()).cursor, step + 2);
        await closeEditStyle(b);
        await click(hook('edit.undo'));
        await until(over);
        await click(hook('edit.undo'));
        await until(example);
        assert.equal((await state()).cursor, step);
        console.log(
            "PASS text overprint: Edit Style sets lead's overprint to fill and to none in place, one " +
                'Undo step each; a word that is no overprint is refused',
        );

        stage = 'the Print-ready example exports as PDF/X-4';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Print-ready');
        await until(ready_example);
        await click(hook('export.open'));
        await click(hook('export.pdf-x4'));
        let pdf = null;
        await b.wait(async () => {
            for (const name of await fs.readdir(b.downloadDir)) {
                if (!name.endsWith('-x4.pdf')) continue;
                const bytes = await fs.readFile(path.join(b.downloadDir, name));
                if (bytes.subarray(-6).toString().includes('%%EOF')) {
                    // Read with every compressed stream inflated: no device RGB in content either.
                    pdf = pdfText(bytes);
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
        await b.wait(async () => /^Exported .*-x4\.pdf\.$/.test(await said(hook('export.result'))));
        assert.equal(await source(), ready_example, 'export leaves source as it was');

        stage = 'without a title PDF/X-4 is refused, problem 3227 listed';
        const before = (await state()).cursor;
        await click(hook('export.close'));
        await click(hook('file.document-settings'));
        // Document Settings shows the page scope's sections: the field is revealed once shown.
        const title = hook('identity.title') + ' input';
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(title)}).getBoundingClientRect().width>0`,
            ),
        );
        await click(title);
        await b.key('a', ['Control']);
        await b.key('Backspace');
        await b.key('Enter');
        await b.wait(async () => !(await source()).includes('title: "Print-ready"'));
        await ready();
        await click(hook('export.open'));
        await click(hook('export.pdf-x4'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('export.preflight-blockers', ' li[data-code="3227"]')})`,
            ),
        );
        assert((await said(hook('export.result'))).includes('PDF/X-4 cannot be made'));
        assert((await said(hook('export.preflight-blockers'))).includes('PDF/X-4 needs a title'));
        // It stands at the \document, where a title is written: Show in source selects it.
        await click(`${hook('export.preflight-blockers')} li[data-code="3227"] button`);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,s=v.state.selection.main;return v.state.sliceDoc(s.from,s.to).startsWith('\\\\document(')})()`,
            ),
        );
        await click(hook('export.close'));
        await click(hook('edit.undo'));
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
