// A change pressed on the page or in Pages while typed text still lands (every command reply held
// 600 ms here) waits for that text and the reading at the session's revision, then is written on
// what it was pressed on, never refused for the work in flight (EDITOR_APP "A change pressed on an
// object"): a rectangle drawn on a page while text typed before it gives its paginate another
// page in front of it, Add Page pressed while text typed on the page lands, a picture placed, a
// picture replaced and Delete Page. Each writes exactly the source asked, after the text, and one
// Undo takes back that change alone. A heading referred to from its row in the Outline meanwhile is
// the one pressed, and a row pressed there or in Pages chooses its heading or its page once the text
// has landed. A row of Pages pressed straight after Undo chooses its page too, over the text Undo
// brings back, and one pressed while pages of an unchanged text are still being set, at once.
// argv: worker, browser.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    holdReads,
    openSourcePane,
    queriesQuiet,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook, jsRefusal } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
});
// Seventeen one-line paragraphs fill the paginate's first A6 page; an eighteenth takes a second.
const lines = Array.from({ length: 17 }, (_, at) => `Line ${at + 1}`).join('\n\n');
const opened = `\\paginate(text, size: a6, margin: 12mm){${lines}}\n\n\\page(size: a6)\n`;
const digest = async (file) =>
    createHash('sha256')
        .update(await fs.readFile(file))
        .digest('hex');
const gradient = path.resolve('examples/resources/gradient.png');
const river = path.resolve('examples/resources/river.png');
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const bytes = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=${frame}?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&!e.closest('[hidden]')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const title = () =>
            b.evaluate(
                `document.querySelector(${jsHook('properties.title')})?.textContent.trim() ?? ''`,
            );
        const said = () => b.evaluate(jsRefusal);
        const pages = () =>
            b.evaluate(`${frame}.contentDocument.querySelectorAll('svg.page').length`);
        // A point of page `n` (from 1), in inches from its corner, on screen.
        const point = (x, y, n) =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelectorAll('svg.page')[${n - 1}];s.scrollIntoView({block:'center'});const p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y}})()`,
            );
        // A real click at that point once it stands still: Undo may scroll the page into view.
        const clickPage = (x, y, n) =>
            b.clickAt(
                `(first)=>{const f=${frame},s=f.contentDocument.querySelectorAll('svg.page')[${n - 1}];if(!s)return null;if(first)s.scrollIntoView({block:'center'});const p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y,within:f}}`,
            );
        // Every command's reply held `ms` (0: none): what is typed meanwhile is still landing.
        const hold = (ms) => b.evaluate(`window.litrynTestHold=${ms}`);
        // Once nothing is held, the source is `expected` and the page and its readings show it.
        const landed = async (expected) => {
            await hold(0);
            await b
                .wait(async () => (await bytes()) === expected, 1200)
                .catch(async (error) => {
                    console.error(JSON.stringify({ source: await bytes(), said: await said() }));
                    throw error;
                });
            await ready();
            await queriesQuiet(b);
            assert.equal(await bytes(), expected, stage);
            assert.equal(await said(), '', `${stage}: nothing refused`);
        };
        // One Undo takes back the change alone: the source is `before`.
        const undoOnce = async (before) => {
            const at = (await state()).cursor;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).cursor === at - 1);
            await ready();
            assert.equal(await bytes(), before, `${stage}: one Undo takes back the change alone`);
        };
        // End stops at a visual line. The first source line can wrap after X lands.
        const sourceLineEnd = async (line) => {
            await b.evaluate(`document.querySelector('.cm-content').focus()`);
            await b.key('Home', ['Control']);
            for (let at = 1; at < line; at++) await b.key('ArrowDown');
            await b.key('End');
            const state = "document.querySelector('.cm-content').cmTile.root.view.state";
            const end = await b.evaluate(`${state}.doc.line(${line}).to`);
            const head = () => b.evaluate(`${state}.selection.main.head`);
            let at = await head();
            while (at < end) {
                await b.key('ArrowDown');
                await b.key('End');
                const next = await head();
                assert(next > at, `Source stopped at ${at} before the end of line ${line}`);
                at = next;
            }
            assert.equal(at, end, `the end of Source line ${line}`);
            assert(await b.evaluate(`${state}.selection.main.empty`));
        };

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate(
            `(()=>{const o=window.fetch.bind(window);window.litrynTestHold=0;window.fetch=async(...a)=>{const r=await o(...a);if(String(a[0])==='command'&&window.litrynTestHold)await new Promise(q=>setTimeout(q,window.litrynTestHold));return r;};})()`,
        );
        await b.evaluate('window.confirm=()=>true');
        const file = path.join(b.downloadDir, 'pages.litryn');
        await fs.writeFile(file, opened);
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await bytes()) === opened);
        await ready();
        await click(hook('view.workspace-design'));
        await openSourcePane(b);
        assert.equal(await pages(), 2, 'the paginate fills one page; the designed page follows');

        stage = 'a rectangle drawn while typed text gives the paginate a page before it';
        await click(hook('tool.rectangle'));
        await b.wait(() =>
            b.evaluate(`!!${frame}.contentDocument.querySelector('[data-publishing-draw]')`),
        );
        await queriesQuiet(b);
        // The end of "Line 17", before the paginate's closing brace.
        await sourceLineEnd(33);
        await b.key('ArrowLeft');
        await hold(600);
        await b.key('Enter');
        await b.key('Enter');
        await b.type('More');
        const mark = (x, y, page) => point(x / 25.4, y / 25.4, page);
        await b.drag(await mark(25.5, 25.5, 2), await mark(51, 51, 2));
        const typed = opened.replace('Line 17}', 'Line 17\n\nMore}');
        const drawn = typed.replace(
            '\\page(size: a6)\n',
            '\\page(size: a6){\n  \\rectangle(\n    x: 25.5mm, y: 25.5mm, width: 25.5mm, height: 25.5mm\n  )\n}\n',
        );
        await landed(drawn);
        assert.equal(await pages(), 3, `${stage}: the paginate has a second page`);
        await undoOnce(typed);

        stage = 'Add Page pressed while text typed on the page lands';
        await click(hook('tool.text'));
        await queriesQuiet(b);
        await clickPage(0.6, 0.62, 1);
        await b.wait(() =>
            b.evaluate(
                `!!${frame}.contentWindow.litrynPreview.selectionState().nativeSelection?.collapsed`,
            ),
        );
        await b.key('End');
        await hold(600);
        await b.type('X');
        await click(hook('pages.add'));
        const onPage = typed.replace('Line 1\n', 'Line 1X\n');
        const added = `${onPage}\\page(width: 105mm, height: 148mm)\n`;
        await landed(added);
        await undoOnce(onPage);

        stage = 'a picture placed while typed text lands';
        await b.files(hook('image.place-file'), [gradient]);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('tool.image')}).getAttribute('aria-pressed')==='true'`,
            ),
        );
        await queriesQuiet(b);
        await sourceLineEnd(1);
        await hold(600);
        await b.type('Z');
        await b.drag(await mark(25.5, 25.5, 3), await mark(76, 51, 3));
        const beforePicture = onPage.replace('Line 1X\n', 'Line 1XZ\n');
        const picture = (sha) =>
            beforePicture.replace(
                '\\page(size: a6)\n',
                `\\page(size: a6){\n  \\image(\n    "images/${sha}.png",\n    x: 25.5mm, y: 25.5mm, width: 50.5mm\n  )\n}\n`,
            );
        const placed = picture(await digest(gradient));
        await landed(placed);
        await undoOnce(beforePicture);
        await click(hook('edit.redo'));
        await b.wait(async () => (await bytes()) === placed);
        await ready();

        stage = 'a picture replaced while typed text lands';
        await click(hook('tool.select'));
        await queriesQuiet(b);
        await clickPage(1.5, 1.2, 3);
        await b.wait(async () => (await title()) === 'Image');
        await sourceLineEnd(1);
        await hold(600);
        await b.type('R');
        await b.files(hook('placement.replace-file'), [river]);
        const beforeReplace = placed.replace('Line 1XZ\n', 'Line 1XZR\n');
        const replaced = beforeReplace.replace(await digest(gradient), await digest(river));
        await landed(replaced);
        await undoOnce(beforeReplace);

        stage = 'Delete Page pressed while typed text lands';
        await clickPage(1.5, 1.2, 3);
        await b.wait(async () => (await title()) === 'Image');
        await sourceLineEnd(1);
        await hold(600);
        await b.type('D');
        await click(hook('menu.page'));
        await click(hook('page-menu.delete'));
        const beforeDelete = beforeReplace.replace('Line 1XZR\n', 'Line 1XZRD\n');
        const deleted = beforeDelete.slice(0, beforeDelete.indexOf('\\page(size: a6)'));
        await landed(deleted);
        await undoOnce(beforeDelete);

        stage = 'Insert Reference to an entry pressed while text typed before its heading lands';
        const headed = `\\paginate(text, size: a6, margin: 12mm){\\heading{Weir}\n\nOne.\n\n\\heading{Quay}\n\nTwo.}\n\n\\page(size: a6)\n`;
        const outlined = path.join(b.downloadDir, 'headings.litryn');
        await fs.writeFile(outlined, headed);
        await b.files(hook('file.open-input'), [outlined]);
        await b.wait(async () => (await bytes()) === headed);
        await ready();
        await click(hook('left.outline'));
        const entry = (label) =>
            `(()=>{const e=[...document.querySelectorAll(${jsHook('outline.entry')})].find((x)=>x.textContent.includes(${JSON.stringify(label)}));if(!e)return null;const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2};})()`;
        await b.wait(() => b.evaluate(`!!${entry('Quay')}`));
        await click(hook('tool.text'));
        await queriesQuiet(b);
        // The caret at the end of "One.", the line under the first heading.
        await clickPage(0.6, 0.6, 1);
        await b.wait(() =>
            b.evaluate(
                `!!${frame}.contentWindow.litrynPreview.selectionState().nativeSelection?.collapsed`,
            ),
        );
        await b.key('ArrowDown');
        await b.key('End');
        await queriesQuiet(b);
        await hold(1500);
        await b.type('X');
        await b.evaluate(
            `(()=>{const e=[...document.querySelectorAll(${jsHook('outline.entry')})].find((x)=>x.textContent.includes('Quay')),r=e.getBoundingClientRect();e.dispatchEvent(new MouseEvent('contextmenu',{bubbles:true,cancelable:true,clientX:r.x+r.width/2,clientY:r.y+r.height/2}))})()`,
        );
        await click(hook('outline.reference'));
        const referred = headed.replace('One.', 'One.X');
        await landed(
            referred
                .replace('One.X', 'One.X\\ref(quay)')
                .replace('\\heading{Quay}', '\\heading(quay){Quay}'),
        );
        await undoOnce(referred);

        stage = 'an Outline row pressed while text typed before its heading lands';
        await queriesQuiet(b);
        await hold(600);
        await b.type('Y');
        const quay = await b.evaluate(entry('Quay'));
        await b.click(quay.x, quay.y);
        const refused = () =>
            b.evaluate(`document.querySelector(${jsHook('structure.error')}).textContent`);
        const subject = () =>
            b.evaluate(`document.querySelector(${jsHook('structure.subject')}).textContent`);
        const between = headed.replace('One.', 'One.XY');
        await landed(between);
        assert.equal(await refused(), '', `${stage}: nothing refused`);
        await b.wait(async () => (await subject()) === 'Heading level 1: Quay');
        await b.wait(() =>
            b.evaluate(
                `${frame}.contentWindow.litrynPreview.selectionState().nativeSelection?.collapsed===false`,
            ),
        );
        // The heading's words are selected on the page: a key goes over them.
        await b.type('Q');
        await landed(between.replace('Quay', 'Q'));

        stage = 'a Pages row pressed while typed text lands';
        await click(hook('left.pages'));
        await queriesQuiet(b);
        await hold(600);
        await b.type('ay');
        const row = (n) => `${hook('pages.list')} li:nth-child(${n}) ${hook('pages.select')}`;
        // The page chosen: its row is the current one, and Properties shows it.
        const chosen = async (n) => {
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(row(n))}).getAttribute('aria-current')==='page'`,
                ),
            );
            await b.wait(async () => (await title()) === 'Page');
        };
        await click(row(2));
        await landed(between.replace('Quay', 'Qay'));
        await chosen(2);

        stage = 'a Pages row pressed straight after Undo';
        const undone = async (press) => {
            await click(row(1));
            await chosen(1);
            await queriesQuiet(b);
            const steps = (await state()).cursor;
            await press();
            await b.wait(async () => (await state()).cursor === steps - 1);
            await landed(await bytes());
            await chosen(2);
        };
        await undone(async () => {
            await hold(600);
            await click(hook('edit.undo'));
            await click(row(2));
        });

        stage = 'a Pages row pressed while the pages Undo gave are still read';
        await undone(async () => {
            const reads = await holdReads(b, 'publishing-state');
            await click(hook('edit.undo'));
            await b.wait(async () => (await reads.held()) > 0);
            await click(row(2));
            await reads.release();
        });

        stage = 'a Pages row pressed while pages are still being set';
        const long = `\\paginate(text, size: a6, margin: 12mm){${Array.from({ length: 400 }, (_, at) => `Line ${at + 1}`).join('\n\n')}}\n`;
        const paged = path.join(b.downloadDir, 'long.litryn');
        await fs.writeFile(paged, long);
        await b.evaluate('window.litrynCompletionHeld=true');
        await b.files(hook('file.open-input'), [paged]);
        await b.wait(async () => (await bytes()) === long);
        await ready();
        // Only the pages in view are set so far; the others have their rows.
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${JSON.stringify(row(3))})&&!!${frame}.contentWindow.litrynPreview.pendingPages?.()`,
            ),
        );
        const renders = await holdReads(b, 'render');
        await b.evaluate('delete window.litrynCompletionHeld');
        await b.wait(async () => (await renders.held()) > 0);
        await click(row(3));
        await chosen(3);
        assert.equal(await renders.held(), 1, `${stage}: chosen before the pages have come`);
        await renders.release();
        await ready();
        await chosen(3);
    });
    console.log(
        `PASS changes while typing (${browser}): a rectangle, Add Page, a picture placed, Replace and Delete Page, each pressed while typed text landed, wrote exactly what was asked after it, one Undo each, a reference from the Outline too; a row of the Outline and one of Pages chose its heading and its page`,
    );
} catch (error) {
    console.error(`stage: ${stage}`);
    throw error;
} finally {
    await app.close();
}
