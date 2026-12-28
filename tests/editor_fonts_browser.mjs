// Fonts into the project in the running editor (LANGUAGE "Fonts"), through visible UI only. File ›
// Dependencies › Add font files… takes Tinos Regular and Bold together and writes one \font each as
// the files describe themselves (the bold with font-weight: 700), one Undo step; its PDF is the
// reference. In Chromium, Add fonts from this computer… (local font access, here a stand-in for
// queryLocalFonts lending the same two faces) writes the same source and exports the same PDF
// bytes; in Firefox, which lends no fonts, the control is absent. A face whose licence (OS/2
// fsType) restricts embedding is listed as such, and PDF export refuses at its \font with problem
// 3360 and Show in source; a face licensed for preview and print exports, and Download Project
// carries it with warning 4065 in its message. A font collection (.ttc) is copied once and declares
// each face it holds with its index, exporting the same PDF; in Chromium a face lent from a
// collection declares only itself, found by its PostScript name.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { clearDownloads, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const directory = temporaryDirectory('litryn-fonts-');
const tinos = (face) => path.resolve(`dependencies/fonts/tinos/Tinos-${face}.ttf`);
// Tinos Regular with its OS/2 fsType set: the same face under another licence.
const licensed = async (type, name) => {
    const bytes = await fs.readFile(tinos('Regular'));
    for (let i = 0; i < bytes.readUInt16BE(4); ++i)
        if (bytes.toString('latin1', 12 + 16 * i, 16 + 16 * i) === 'OS/2')
            bytes.writeUInt16BE(type, bytes.readUInt32BE(12 + 16 * i + 8) + 8);
    const at = path.join(directory, name);
    await fs.writeFile(at, bytes);
    return at;
};
const plain = [
    '\\style(basic, font-family: "Tinos", font-size: 11pt)',
    '\\document(style: basic, size: a5, margin: 20mm)',
    '',
    '\\paginate(text){Licensed text.}',
    '',
].join('\n');
// The \font lines follow the document's last declaration.
const declared = (...lines) => plain + lines.join('\n') + '\n';
const pair = declared(
    '\\font("Tinos", file: "fonts/Tinos-Regular.ttf")',
    '\\font("Tinos", file: "fonts/Tinos-Bold.ttf", font-weight: 700)',
);
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        if (!b.firefox) {
            // Downloads, not the save picker; and a stand-in for the browser's local font access
            // lending the faces the journey sets in window.journeyFaces.
            await b.call('Page.addScriptToEvaluateOnNewDocument', {
                source:
                    'Object.defineProperty(window,"showSaveFilePicker",{value:undefined});' +
                    'window.queryLocalFonts=async()=>Object.entries(window.journeyFaces||{}).map(([postscriptName,f])=>({family:f.family,postscriptName,blob:async()=>new Blob([Uint8Array.from(atob(f.bytes),(c)=>c.charCodeAt(0))])}));',
            });
        }
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const said = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)})?.textContent??''`);
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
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
        const dependencies = async () => {
            await click(hook('menu.file'));
            await click(hook('file.dependencies'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('dependencies.dialog')}).open`),
            );
        };
        const closeDependencies = () =>
            b.evaluate(`document.querySelector(${jsHook('dependencies.close')}).click()`);
        // The faces chosen with Add font files…, declared in one Undo step.
        const addFiles = async (files, expected) => {
            const step = (await state()).cursor;
            await dependencies();
            await b.files(hook('dependencies.font-file'), files);
            await until(expected);
            assert.equal((await state()).cursor, step + 1, 'one history step');
        };
        const undo = async (expected) => {
            await closeDependencies();
            await click(hook('edit.undo'));
            await until(expected);
        };
        // The PDF proof downloaded from the Export dialog.
        const exportPdf = async () => {
            await clearDownloads(b.downloadDir);
            await click(hook('export.open'));
            await click(hook('export.pdf-proof'));
            let pdf = null;
            await b.wait(async () => {
                const names = await fs.readdir(b.downloadDir);
                const name = names.find((n) => n.endsWith('.pdf'));
                if (!name || names.some((n) => /\.(part|crdownload)$/.test(n))) return false;
                const bytes = await fs
                    .readFile(path.join(b.downloadDir, name))
                    .catch((error) => (error.code === 'ENOENT' ? null : Promise.reject(error)));
                if (!bytes || !bytes.subarray(-32).toString().trimEnd().endsWith('%%EOF'))
                    return false;
                pdf = bytes;
                return true;
            });
            await click(hook('export.close'));
            return pdf;
        };

        await b.viewport(1440, 1000);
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
        const opened = path.join(directory, 'licensed.litryn');
        await fs.writeFile(opened, plain);
        await b.files(hook('file.open-input'), [opened]);
        await until(plain);

        stage = 'font files are declared as they describe themselves';
        await addFiles([tinos('Regular'), tinos('Bold')], pair);
        await b.wait(async () =>
            (await said(hook('dependencies.message'))).includes('Declared 2 faces of Tinos.'),
        );
        await closeDependencies();
        const reference = await exportPdf();
        await undo(plain);

        stage = "a collection's file declares each face it holds";
        const collection = path.resolve('examples/resources/Tinos-Pair.ttc');
        await addFiles(
            [collection],
            declared(
                '\\font("Tinos", file: "fonts/Tinos-Pair.ttc", index: 0)',
                '\\font("Tinos", file: "fonts/Tinos-Pair.ttc", index: 1, font-weight: 700)',
            ),
        );
        await closeDependencies();
        assert(
            Buffer.compare(await exportPdf(), reference) === 0,
            'the same PDF as the same faces in their own files',
        );
        await undo(plain);

        stage = 'fonts from this computer';
        const local = await b.evaluate(
            `!!document.querySelector(${jsHook('dependencies.font-local')})`,
        );
        assert.equal(local, !b.firefox, 'the control is there where the browser lends fonts');
        if (!b.firefox) {
            const face = async (name) => ({
                family: 'Tinos',
                bytes: (await fs.readFile(tinos(name))).toString('base64'),
            });
            await b.evaluate(
                `window.journeyFaces=${JSON.stringify({
                    'Tinos-Regular': await face('Regular'),
                    'Tinos-Bold': await face('Bold'),
                    Arimo: { family: 'Arimo', bytes: Buffer.from('wOF2').toString('base64') },
                })}`,
            );
            const step = (await state()).cursor;
            await dependencies();
            await click(hook('dependencies.font-local'));
            const family = hook('dependencies.font-local-family') + ' .kit-dropdown__trigger';
            await b.wait(async () =>
                b.evaluate(
                    `(document.querySelector(${JSON.stringify(family)})?.choices??[]).map((o)=>o.value).join()==='Arimo,Tinos'`,
                ),
            );
            await b.evaluate(
                `(()=>{const s=document.querySelector(${JSON.stringify(family)});s.value='Tinos';s.dispatchEvent(new Event('change'))})()`,
            );
            await click(hook('dependencies.font-local-add'));
            await until(pair);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await closeDependencies();
            assert(
                Buffer.compare(await exportPdf(), reference) === 0,
                'the same PDF as the same faces given as files',
            );
            await undo(plain);
            // A file that is no font is refused, naming it, and nothing is declared.
            await dependencies();
            await click(hook('dependencies.font-local'));
            await b.evaluate(
                `(()=>{const s=document.querySelector(${JSON.stringify(family)});s.value='Arimo';s.dispatchEvent(new Event('change'))})()`,
            );
            await click(hook('dependencies.font-local-add'));
            await b.wait(async () =>
                (await said(hook('dependencies.message'))).includes(
                    'Arimo is not a TrueType or OpenType font.',
                ),
            );
            assert.equal(await source(), plain);
            await closeDependencies();
            // A face lent from a collection arrives as the whole file: only its face is declared.
            await b.evaluate(
                `window.journeyFaces=${JSON.stringify({
                    'Tinos-Bold': {
                        family: 'Tinos',
                        bytes: (await fs.readFile(collection)).toString('base64'),
                    },
                })}`,
            );
            await dependencies();
            await click(hook('dependencies.font-local'));
            await b.wait(async () =>
                b.evaluate(
                    `(document.querySelector(${JSON.stringify(family)})?.choices??[]).map((o)=>o.value).join()==='Tinos'`,
                ),
            );
            await click(hook('dependencies.font-local-add'));
            // The text's regular face is now missing, so the source alone is awaited.
            const lent = declared(
                '\\font("Tinos", file: "fonts/Tinos.ttc", index: 1, font-weight: 700)',
            );
            await b.wait(async () => (await source()) === lent);
            await undo(plain);
        }

        stage = 'a face whose licence restricts embedding refuses PDF export at its \\font';
        const restricted = declared('\\font("Tinos", file: "fonts/Tinos-Restricted.ttf")');
        await addFiles([await licensed(2, 'Tinos-Restricted.ttf')], restricted);
        await b.wait(async () =>
            (await said(hook('dependencies.message'))).includes(
                "fonts/Tinos-Restricted.ttf's licence does not allow embedding",
            ),
        );
        await b.wait(async () =>
            (await said(hook('dependencies.list'))).includes('Licence forbids embedding'),
        );
        await closeDependencies();
        await clearDownloads(b.downloadDir);
        await click(hook('export.open'));
        await click(hook('export.pdf-proof'));
        const reason = hook('export.preflight-blockers') + ' li[data-code="3360"]';
        await b.wait(() => b.evaluate(`!!document.querySelector(${JSON.stringify(reason)})`));
        assert(
            (await said(hook('export.result'))).includes(
                'PDF cannot be made, for the reason below.',
            ),
        );
        assert((await said(reason)).includes("This font's licence does not let its outlines"));
        assert.deepEqual(
            (await fs.readdir(b.downloadDir)).filter((n) => n.endsWith('.pdf')),
            [],
            'nothing is downloaded',
        );
        await click(`${reason} button`);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,s=v.state.selection.main;return v.state.sliceDoc(s.from,s.to).startsWith('\\\\font(')})()`,
            ),
        );

        stage = "a licence to embed the restricted file is this computer's, and withdrawable";
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('export.dialog')}).open`),
            false,
            'Show in Source closed Export',
        );
        await click(hook('export.open'));
        const sourceBefore = await source();
        await b.evaluate(
            '(()=>{window.asserted=[];window.confirm=(q)=>{window.asserted.push(q);return true}})()',
        );
        await click(hook('export.embedding-licence'));
        await b.wait(async () => (await fs.readdir(b.downloadDir)).some((n) => n.endsWith('.pdf')));
        assert.match(
            (await b.evaluate('window.asserted'))[0],
            /hold a licence that allows fonts\/Tinos-Restricted\.ttf to be embedded/,
        );
        assert.equal(await source(), sourceBefore, 'the source is unchanged');
        await click(hook('export.close'));
        await dependencies();
        await b.wait(async () =>
            (await said(hook('dependencies.list'))).includes(
                'Restricted — embedding licensed on this computer',
            ),
        );
        await click(hook('dependencies.withdraw-licence'));
        await b.wait(async () =>
            (await said(hook('dependencies.list'))).includes('Licence forbids embedding'),
        );
        await closeDependencies();
        await clearDownloads(b.downloadDir);
        await click(hook('export.open'));
        await click(hook('export.pdf-proof'));
        await b.wait(() => b.evaluate(`!!document.querySelector(${JSON.stringify(reason)})`));
        await click(hook('export.close'));
        await undo(plain);

        stage = 'a face licensed for preview and print exports, and a project warns';
        const preview = declared('\\font("Tinos", file: "fonts/Tinos-Preview.ttf")');
        await addFiles([await licensed(4, 'Tinos-Preview.ttf')], preview);
        await closeDependencies();
        assert((await exportPdf()).subarray(0, 5).toString() === '%PDF-');
        await clearDownloads(b.downloadDir);
        await click(hook('menu.file'));
        await click(hook('file.save-project'));
        await b.wait(async () =>
            (await said(hook('status.notice'))).includes(
                "Tinos (fonts/Tinos-Preview.ttf): This font's licence lets it be embedded for preview and print only",
            ),
        );
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS fonts: Add font files… declares Tinos Regular and Bold as their files describe ' +
                'them, one Undo step; a collection declares each face by its index and exports ' +
                'the same PDF bytes; ' +
                (b.firefox
                    ? 'Firefox lends no fonts, so the file chooser is the way; '
                    : 'Add fonts from this computer… declares the same faces and exports the same ' +
                      'PDF bytes, refuses a file that is no font, and declares only the lent face ' +
                      'of a collection; ') +
                'a restricted face refuses PDF export at its \\font (3360, Show in source), ' +
                'exports once its embedding is licensed on this computer, refuses once withdrawn; a ' +
                'preview-and-print face exports and Download Project warns (4065)',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
