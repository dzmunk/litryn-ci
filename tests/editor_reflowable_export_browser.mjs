// Reflowable export from the editor (OUTPUT "HTML and EPUB", EDITOR_GUIDE "Export an EPUB book"):
// File → Export… → Download EPUB downloads an EPUB 3 book of the open document, its mimetype first
// and stored, which EPUBCheck passes where its jar is (LITRYN_EPUBCHECK_JAR, default
// /usr/share/java/epubcheck.jar); the dialog says the drawn figure is written as its alternative
// text, and how many; the controls are disabled while it works and the keyboard returns to the
// button. Download HTML (.zip) downloads the page, index.html first. Text typed just before an
// export is in it: export waits for that publication. The dialog's text is unclipped at 1280x720,
// 1024x768 and 125% zoom of 1280x720 (a 1024x576 CSS viewport).
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import { execFile } from 'node:child_process';
import fs from 'node:fs/promises';
import path from 'node:path';
import { promisify } from 'node:util';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { clearDownloads, openSourcePane, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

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
const jar = process.env.LITRYN_EPUBCHECK_JAR || '/usr/share/java/epubcheck.jar';
const book = [
    '\\document(title: "The Lower River", language: "en-GB")',
    '\\style(for: \\heading(level: 1), numbering: "Chapter {n}{tab}")',
    '\\artwork(tide){\\rectangle(width: 2in, height: 0.6in, fill: (r: 40, g: 70, b: 120))}',
    '\\paginate(text){',
    '\\heading{The river}',
    '',
    'The lower river runs slow past the weir.\\footnote{The gauge reads in feet.}',
    '',
    '\\figure{\\group(width: 2in, height: 0.6in, alt: "A bar for high water"){\\tide}',
    '\\caption{High water at the quay.}}',
    '}',
    '',
].join('\n');
const directory = temporaryDirectory('litryn-reflowable-');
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
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                ),
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const result = () =>
            b.evaluate(`document.querySelector(${jsHook('export.result')}).textContent`);
        const error = () =>
            b.evaluate(`document.querySelector(${jsHook('export.error')}).textContent`);
        // Every text of the open dialog shown whole: none wider than its box, none past the
        // dialog's sides, the dialog inside the window's width.
        const unclipped = () =>
            b.evaluate(
                `(()=>{const d=document.querySelector(${jsHook('export.controls')}).closest('dialog'),r=d.getBoundingClientRect(),bad=[];if(r.left<0||r.right>innerWidth+0.5)bad.push('dialog '+r.left+'..'+r.right+' of '+innerWidth);for(const e of d.querySelectorAll('button,legend,label,p,li,input')){if(!e.getClientRects().length)continue;const q=e.getBoundingClientRect();if(e.scrollWidth>e.clientWidth+1||q.left<r.left-0.5||q.right>r.right+0.5)bad.push((e.dataset.test||e.tagName)+' '+JSON.stringify(e.textContent.trim().slice(0,40))+' '+e.scrollWidth+'/'+e.clientWidth);}return bad})()`,
            );
        const EPUB = { name: 'EPUB', selector: hook('export.epub'), query: jsHook('export.epub') };
        const HTML = { name: 'HTML', selector: hook('export.html'), query: jsHook('export.html') };
        // A download of `suffix` that the folder did not hold, whole.
        const downloaded = async ({ name: control, selector, query }, suffix) => {
            await clearDownloads(b.downloadDir, suffix);
            const before = new Set(await fs.readdir(b.downloadDir));
            // The controls' disabled state while the export works, recorded as it changes.
            await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('export.controls')});window.litrynBusy=[];new MutationObserver(()=>window.litrynBusy.push(f.disabled)).observe(f,{attributes:true,attributeFilter:['disabled']})})()`,
            );
            await click(selector);
            // Whole once no partial file stands beside it and its size holds at two looks running.
            let found = null,
                last = '';
            await b
                .wait(async () => {
                    const said = await error();
                    if (said) throw Error(`the export refused: ${said}`);
                    const names = await fs.readdir(b.downloadDir);
                    const name = names.find((n) => n.endsWith(suffix) && !before.has(n));
                    const at = name && path.join(b.downloadDir, name);
                    const size =
                        at && !names.some((n) => /\.(part|crdownload)$/.test(n))
                            ? (await fs.stat(at).catch(() => null))?.size
                            : undefined;
                    const seen = size ? `${at}:${size}` : '';
                    if (seen && seen === last) found = at;
                    last = seen;
                    return !!found;
                })
                .catch(async (failure) => {
                    throw Error(
                        `${failure.message}; the dialog says ${JSON.stringify(await result())}; the folder holds ${JSON.stringify(await fs.readdir(b.downloadDir))}`,
                    );
                });
            await b.wait(async () => (await result()).startsWith('Exported'));
            const busy = await b.evaluate('window.litrynBusy');
            assert(busy.includes(true), `${control}: the controls are disabled while it works`);
            assert.equal(
                await b.evaluate(`document.querySelector(${jsHook('export.controls')}).disabled`),
                false,
                `${control}: and enabled after`,
            );
            assert(
                await b.evaluate(`document.activeElement===document.querySelector(${query})`),
                `${control}: the keyboard is back on the button`,
            );
            return fs.readFile(found);
        };

        await b.viewport(1280, 720);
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
        await ready();

        stage = 'the book opens';
        const at = path.join(directory, 'Lower River.litryn');
        await fs.writeFile(at, book);
        await b.files(hook('file.open-input'), [at]);
        await b.wait(async () => (await source()) === book);
        await ready();

        stage = 'the Export dialog is unclipped at each size';
        await click(hook('export.open'));
        for (const [width, height] of [
            [1280, 720],
            [1024, 768],
            [1024, 576],
        ]) {
            await b.viewport(width, height);
            await b
                .wait(async () => (await unclipped()).length === 0)
                .catch(async () => {
                    throw Error(`at ${width}x${height}: ${JSON.stringify(await unclipped())}`);
                });
            if (process.env.LITRYN_EXPORT_SCREENSHOTS)
                await b.screenshot(
                    path.join(
                        process.env.LITRYN_EXPORT_SCREENSHOTS,
                        `export-${width}x${height}.png`,
                    ),
                );
        }
        await b.viewport(1280, 720);

        stage = 'Download EPUB';
        const epub = await downloaded(EPUB, '.epub');
        assert.equal(epub.subarray(0, 4).toString('latin1'), 'PK\x03\x04');
        assert.equal(epub.subarray(30, 58).toString(), 'mimetypeapplication/epub+zip');
        assert(epub.includes('The lower river runs slow past the weir.'));
        assert(epub.includes('The Lower River'), 'the book has its title');
        assert.match(
            await result(),
            /^Exported Lower River\.epub\. One picture is not an image file, so the book shows its alternative text instead\.$/,
        );
        const epubAt = path.join(directory, 'book.epub');
        await fs.writeFile(epubAt, epub);
        let checked = 'skipped: no EPUBCheck';
        if (await fs.stat(jar).catch(() => null)) {
            const { stdout, stderr } = await promisify(execFile)('java', ['-jar', jar, epubAt]);
            assert.match(`${stdout}${stderr}`, /0 fatals \/ 0 errors \/ 0 warnings/);
            checked = 'EPUBCheck passes it';
        }

        if (process.env.LITRYN_EXPORT_SCREENSHOTS)
            await b.screenshot(path.join(process.env.LITRYN_EXPORT_SCREENSHOTS, 'exported.png'));
        stage = 'Download HTML (.zip)';
        const zip = await downloaded(HTML, '-html.zip');
        assert.equal(zip.subarray(0, 4).toString('latin1'), 'PK\x03\x04');
        assert.equal(zip.subarray(30, 40).toString(), 'index.html');
        assert(zip.includes('The lower river runs slow past the weir.'));

        stage = 'text typed just before an export is in it';
        await click(hook('export.close'));
        await openSourcePane(b);
        const offset = book.indexOf('The lower river');
        const p = await b.evaluate(
            `(()=>{const k=document.querySelector('.cm-content').cmTile.root.view.coordsAtPos(${offset});if(!k)throw Error('Source position not shown');return{x:k.left+0.5,y:(k.top+k.bottom)/2}})()`,
        );
        await b.click(p.x, p.y);
        await b.type('Zebra ');
        await b.wait(async () => (await source()).includes('Zebra The lower'));
        await click(hook('export.open'));
        const edited = await downloaded(EPUB, '.epub');
        assert(edited.includes('Zebra The lower river'), 'the export holds the edit');

        assert(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            `PASS Download EPUB and HTML (.zip) from the Export dialog (${route}): archives in order, ` +
                `the figure written as text said, busy and focus states, unclipped at three sizes, ` +
                `an edit just made exported; ${checked}`,
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
