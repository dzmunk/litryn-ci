// Pages lists owners (EDITOR_APP "Pages: text flows and pages"): a paginate is one "Text flow"
// head over the pages its text makes, which folds them away; a designed page stands under its own.
// A text flow's page offers Go to Page and its flow's verbs but no Delete; a designed page's
// offers Delete. Move Text Flow Earlier from the flow's head moves the whole paginate, one Undo
// step; the Page menu names the owner it acts on. argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { awaitShownPage, awaitPublication, withEditorBrowser } from './editor_browser_driver.mjs';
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
const paragraph =
    'The harbour lay quiet under a grey sky while the boats rocked against the old stone quay. '.repeat(
        6,
    );
const cover =
    '\\page(cover, width: 8.5in, height: 11in){\n  \\frame(x: 1in, y: 1in, width: 4in, height: 1in){Cover}\n}\n';
const flow = `\\paginate(guide){${Array.from({ length: 24 }, () => paragraph).join('\n\n')}}\n`;
const document_ = `\n${cover}\n${flow}`;
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () => awaitPublication(b);
        const list = hook('pages.list');
        // The heads: their text, whether each folds (a text flow's), and whether it is open.
        const heads = () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('pages.group')})].map(h=>({text:h.textContent,flow:h.localName==='button',open:h.getAttribute('aria-expanded')}))`,
            );
        // The page buttons shown, by page number.
        const shown = () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('pages.select')})].filter(e=>!e.hidden&&!e.closest('li').hidden&&e.getClientRects().length).length`,
            );
        const menuItems = (menu) =>
            b.evaluate(
                `(()=>{const m=document.querySelector(${menu});return m?[...m.querySelectorAll('button')].filter(e=>!e.hidden).map(e=>e.querySelector('.kit-menu__label').textContent):null})()`,
            );
        // The context menu of the page button `n` (1-based), opened from the keyboard.
        const pageMenu = async (n) => {
            const button = `${list} li:nth-child(${n}) ${hook('pages.select')}`;
            await b.clickElement(button);
            await b.evaluate(`document.querySelector(${JSON.stringify(button)}).focus()`);
            await b.key('F10', ['Shift']);
            await b.wait(async () => !!(await menuItems(jsHook('pages.menu'))));
            return menuItems(jsHook('pages.menu'));
        };

        const selection = () => b.evaluate(`${frame}.contentWindow.litrynPreview.selectionState()`);
        const chosen = () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('pages.select')})].findIndex(e=>e.getAttribute('aria-current')==='page')+1`,
            );
        // The native selection lands in the page before the editor has shown it in Pages.
        async function follows(n) {
            await b
                .wait(async () => (await chosen()) === n)
                .catch(async (error) => {
                    throw Error(
                        `Pages shows ${await chosen()}, expected ${n} at ${JSON.stringify(await selection())}`,
                        { cause: error },
                    );
                });
        }
        const caretOn = async (n) => {
            const here = await selection();
            return here.nativeSelection?.collapsed && here.focusPage === n - 1;
        };
        // Hit the first letter with ink on page n. Scroll the page into view before asking for
        // its marks, as a distant page can be pending until it is shown.
        async function takeText(n) {
            await b.clickElement(hook('tool.text'));
            const at = `${frame}.contentDocument.querySelectorAll('svg.page')[${n - 1}]`;
            await b.evaluate(`${at}.scrollIntoView({block:'start'})`);
            const first = `w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication)?.find(g=>g.page===${n - 1}&&g.ink)`;
            await b.wait(() =>
                b.evaluate(`(()=>{const w=${frame}.contentWindow;return !!${first}})()`),
            );
            const point = await b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,g=${first},svg=${at},p=svg.createSVGPoint(),fr=f.getBoundingClientRect();p.x=g.ink[0]+(g.ink[2]-g.ink[0])/4;p.y=(g.ink[1]+g.ink[3])/2;const s=p.matrixTransform(svg.getScreenCTM());return{x:fr.x+s.x,y:fr.y+s.y}})()`,
            );
            await b.click(point.x, point.y);
            await b.wait(() => caretOn(n));
        }
        // The global menu describes the page or text flow, including its number or name.
        async function checkPageMenu(n, flow = '') {
            await follows(n);
            await b.clickElement(hook('menu.page'));
            const [move, settings, remove] = await b.evaluate(
                `[${jsHook('page-menu.earlier')},${jsHook('page-menu.settings')},${jsHook('page-menu.delete')}].map(s=>{const e=document.querySelector(s);return{label:e.querySelector('.kit-menu__label').textContent,disabled:e.disabled}})`,
            );
            const unit = flow ? 'Text Flow' : 'Page';
            assert.equal(move.label, `Move ${unit} Earlier · ${flow || n}`);
            assert.equal(settings.label, `${unit} Settings · ${flow || n}`);
            assert.deepEqual(remove, { label: `Delete Page · ${n}`, disabled: !!flow });
        }
        async function undoTo(original) {
            await b.clickElement(hook('menu-bar.undo'));
            await b.wait(async () => (await source()) === original);
            await ready();
        }

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await awaitShownPage(b);
        await ready();
        const file = path.join(process.env.TMPDIR ?? '/tmp', 'text-flow.litryn');
        await fs.writeFile(file, document_);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await source()) === document_);
        await ready();
        await b.clickElement(hook('view.workspace-design'));
        if (
            await b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('pages.panel')})).display==='none'`,
            )
        )
            await b.clickElement(hook('pages.toggle'));

        stage = 'Pages shows a designed page and a text flow, each under its owner';
        let count = 0;
        await b.wait(async () => {
            const now = await heads();
            count = now.length === 2 ? Number(/(\d+)\u00a0pages/.exec(now[1].text)?.[1] ?? 0) : 0;
            return count >= 2;
        });
        const [pageHead, flowHead] = await heads();
        assert.equal(pageHead.flow, false, JSON.stringify(pageHead));
        assert.match(pageHead.text, /cover · page/);
        assert.equal(flowHead.flow, true, JSON.stringify(flowHead));
        // No break inside "Text flow" or the count.
        assert.match(flowHead.text, /^Text\u00a0flow · guide · \d+\u00a0pages/);
        assert.equal(flowHead.open, 'true');
        assert.equal(await shown(), count + 1, 'every page shows');

        stage = 'the flow’s head folds its pages away and back';
        const head = `${list} li:nth-child(2) ${hook('pages.group')}`;
        await b.clickElement(head);
        await b.wait(async () => (await shown()) === 1);
        assert.equal((await heads())[1].open, 'false');
        await b.clickElement(head);
        await b.wait(async () => (await shown()) === count + 1);

        stage = 'a text flow’s page offers its flow’s verbs and no Delete';
        const flowed = await pageMenu(2);
        for (const label of ['Go to Page', 'Text Flow Settings…', 'Move Text Flow Earlier'])
            assert(flowed.includes(label), `${label}: ${JSON.stringify(flowed)}`);
        assert(!flowed.includes('Delete Page'), JSON.stringify(flowed));
        await b.key('Escape');

        stage = 'the Page menu names the text flow it acts on';
        await b.clickElement(hook('menu.page'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('page-menu.earlier')})?.textContent.includes('Move Text Flow Earlier')===true`,
            ),
        );
        await b.key('Escape');

        stage = 'a designed page offers Delete Page';
        const designed = await pageMenu(1);
        assert(designed.includes('Delete Page'), JSON.stringify(designed));
        assert(designed.includes('Move Page Later'), JSON.stringify(designed));
        await b.key('Escape');
        await b.clickElement(hook('menu.page'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('page-menu.earlier')})?.textContent.includes('Move Page Earlier')===true`,
            ),
        );
        await b.key('Escape');

        stage =
            'Move Text Flow Earlier from the flow’s head moves the whole paginate, one Undo step';
        const cursor = (await state()).cursor;
        await b.evaluate(`document.querySelector(${JSON.stringify(head)}).focus()`);
        await b.key('F10', ['Shift']);
        await b.wait(async () => !!(await menuItems(jsHook('pages.flow-menu'))));
        await b.clickElement(`${hook('pages.flow-menu')} ${hook('pages.menu-earlier')}`);
        await b.wait(async () => {
            const now = await source();
            return now.indexOf('\\paginate(guide)') < now.indexOf('\\page(cover');
        });
        assert.equal((await state()).cursor, cursor + 1, 'one Undo step');
        await ready();
        stage = 'the caret in a frame changes the page used by Settings, Move and Delete';
        await takeText(count + 1);
        await checkPageMenu(count + 1);
        await b.clickElement(hook('page-menu.settings'));
        assert.equal(await chosen(), count + 1);
        await undoTo(document_);

        stage = 'a caret moving through a text flow follows its page and names its flow';
        await takeText(2);
        await follows(2);
        await b.key('End', ['Control']);
        await b.wait(() => caretOn(count + 1));
        await checkPageMenu(count + 1, 'guide');

        stage = 'Add Page chooses the new page, Delete removes it, each one Undo step';
        await b.clickElement(hook('page-menu.add'));
        await b.wait(async () => (await source()) !== document_);
        await ready();
        const withPage = await source();
        assert.equal((await state()).cursor, cursor + 1);
        await follows(count + 2);
        assert.equal((await selection()).nativeSelection, null);
        await checkPageMenu(count + 2);
        await b.clickElement(hook('page-menu.delete'));
        await b.wait(async () => (await source()) !== withPage);
        await ready();
        assert.equal((await state()).cursor, cursor + 2);
        assert.equal((await source()).trim(), document_.trim());
        await undoTo(withPage);
        await undoTo(document_);

        stage = 'Add Text Flow places the caret in the new text for the next key';
        await b.clickElement(hook('menu.page'));
        await b.clickElement(hook('page-menu.add-paginate'));
        await b.wait(async () => (await source()) !== document_);
        await ready();
        await b.wait(() => caretOn(count + 2));
        await follows(count + 2);
        const withFlow = await source();
        assert.match(withFlow, /\\paginate(?:\([^)]*\))?\{\n\n\}\n$/);
        assert.equal((await state()).cursor, cursor + 1);
        await b.type('Z');
        await b.wait(async () => (await source()) === withFlow.slice(0, -3) + 'Z\n}\n');
        await undoTo(withFlow);
        await undoTo(document_);
    });
    console.log(`PASS Pages lists text flows and pages (${route})`);
} catch (error) {
    throw Error(`${stage}: ${error.message}`, { cause: error });
} finally {
    await app.close();
}
