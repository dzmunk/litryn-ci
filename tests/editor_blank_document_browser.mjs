// A document written from File → New → Blank document with the page and its menus alone, as a word
// processor is used (EDITOR_GUIDE "A document from a blank page"): no Source, no markup typed. Page
// breaks before any text, taken back; a title made a heading from the toolbar's paragraph style list, a word made strong, a heading made
// body text and back; a table from Insert → Table…, filled with Tab, a column added from the cell's
// text menu, the header row turned off and on from the Type menu, a row added by Tab in its last
// cell; a paragraph after the table, made a list whose item Tab makes deeper and Shift+Tab
// shallower; a tab written by Tab in body text. Each step's source is checked exactly; then Undo
// goes back to the blank document and Redo forward to the finished one.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    chooseFromMenu,
    closeEditStyle,
    styleReady,
    pause,
    queriesQuiet,
    answerTableSize,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, jsFieldControl, jsHook } from './editor_hooks.mjs';
import { storySource } from './story_fixture.mjs';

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
// With LITRYN_CAPTURE=1 each step prints the source it left instead of checking it.
const capture = process.env.LITRYN_CAPTURE === '1';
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
        // A point of the first page, in inches from its corner, on screen.
        const pagePoint = (x, y) =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y}})()`,
            );
        const caret = () =>
            b.evaluate(
                `${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection ?? null`,
            );
        // The middle of the caret's line on screen.
        const caretPoint = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,l=w.document.querySelector('[data-native-edit=caret]'),m=l?.getScreenCTM();if(!m)return null;const a=new w.DOMPoint(l.x1.baseVal.value,l.y1.baseVal.value).matrixTransform(m),z=new w.DOMPoint(l.x2.baseVal.value,l.y2.baseVal.value).matrixTransform(m),r=f.getBoundingClientRect();return{x:r.x+a.x-2,y:r.y+(a.y+z.y)/2}})()`,
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const menu = async (top, item) => {
            await click(top);
            await click(item);
        };
        // The text's body as it now stands, checked (or printed, capturing) once it shows.
        const steps = [];
        const expect = async (body) => {
            const wanted = storySource('', body);
            if (capture) {
                await pause(1500);
                await ready();
                const now = await bytes();
                console.log(JSON.stringify({ stage, now }));
                steps.push(now);
                return;
            }
            await b
                .wait(async () => (await bytes()) === wanted)
                .catch(async () => {
                    throw Error(
                        `expected ${JSON.stringify(wanted)}, have ${JSON.stringify(await bytes())}`,
                    );
                });
            await ready();
            steps.push(wanted);
        };
        // The page's caret, collapsed, once it stands.
        const caretShown = () => b.wait(async () => (await caret())?.collapsed === true);

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate('window.confirm=()=>true');

        stage = 'File → New → Blank document';
        await menu(hook('menu.file'), hook('file.new'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
        await click(hook('new.create'));
        await b.wait(async () => (await bytes()) === storySource('', ''));
        await ready();
        steps.push(await bytes());

        stage = 'Make the first style from Styles, then Undo the declaration';
        await menu(hook('menu.window'), hook('menu.styles'));
        const listed = () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('styles.row')})].map(r=>r.dataset.testKey)`,
            );
        assert.deepEqual(await listed(), []);
        await click(hook('styles.create'));
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('new-style.dialog')})?.open===true`),
        );
        await b.evaluate(
            `(()=>{const e=document.querySelector(${jsFieldControl('new-style.name')});e.value="BookBody";e.dispatchEvent(new Event('input',{bubbles:true}))})()`,
        );
        await click(hook('new-style.create'));
        await styleReady(b, 'BookBody');
        await closeEditStyle(b);
        await ready();
        await b.wait(async () => (await listed()).includes('BookBody'));
        assert.deepEqual(await listed(), ['', 'BookBody']);
        assert.match(await bytes(), /\\style\(\n  BookBody,\n  font-size: 11pt,/);
        await click(hook('edit.undo'));
        await b.wait(async () => (await bytes()) === steps[0]);
        await ready();
        await b.wait(async () => (await listed()).length === 0);
        await click(hook('dock.properties'));

        stage =
            'a click on the blank page takes the caret; Ctrl+Enter twice there gives three pages';
        const top = await pagePoint(2, 1.5);
        await b.click(top.x, top.y);
        await caretShown();
        await b.key('Enter', ['Control']);
        await b.key('Enter', ['Control']);
        const turned = '\\blankline\n\n\\break(page)\n\n'.repeat(2);
        await expect(`${turned}\\blankline`);
        const pages = `${frame}.contentDocument.querySelectorAll('svg.page').length`;
        await b.wait(() => b.evaluate(`${pages}===3`));
        await b.type('Last');
        await expect(`${turned}Last`);
        while (steps.length > 1) {
            steps.pop();
            await click(hook('edit.undo'));
            await ready();
        }
        for (let i = 0; i < 6 && (await bytes()) !== steps[0]; ++i) {
            await click(hook('edit.undo'));
            await ready();
        }
        await expect('');
        steps.pop();

        stage = 'the title is typed on the first page';
        await b.click(top.x, top.y);
        await caretShown();
        await b.type('Harbour report');
        await expect('Harbour report');

        stage = 'the paragraph style list makes it Heading 1, the caret kept after its words';
        await chooseFromMenu(b, hook('toolbar.style'), 'kind:insert.heading-1');
        await expect('\\heading{Harbour report}');
        await caretShown();

        stage = 'Enter starts body text after it; a word made strong with Ctrl+B';
        await b.key('Enter');
        await b.type('The tide came in early');
        await ready();
        await b.key('ArrowLeft', ['Control', 'Shift']);
        await ready();
        await b.key('b', ['Control']);
        const opening = '\\heading{Harbour report}\n\nThe tide came in \\strong{early}';
        await expect(opening);

        stage = 'Enter keeps Strong for the next paragraph';
        await b.key('End');
        await b.key('Enter');
        await b.type('Costs');
        const costs = '\\strong{Costs}';
        await expect(`${opening}\n\n${costs}`);

        stage =
            'a paragraph made Heading 2 with Ctrl+Alt+2, body text with Ctrl+Shift+N, Heading 2 again';
        const titled = `${opening}\n\n\\heading(level: 2){${costs}}`;
        await b.key('2', ['Control', 'Alt']);
        await expect(titled);
        await b.key('N', ['Control', 'Shift']);
        await expect(`${opening}\n\n${costs}`);
        await chooseFromMenu(b, hook('toolbar.style'), 'kind:insert.heading-2');
        await expect(titled);

        stage = 'Insert → Table… 2 x 2 after it, its first word selected to type over';
        await caretShown();
        await menu(hook('menu.insert'), hook('menu.table'));
        await answerTableSize(b, 2, 0);
        const cols = `document.querySelector(${jsFieldControl('ask.columns')})`;
        const rowCount = `document.querySelector(${jsFieldControl('ask.rows')})`;
        await b.wait(() =>
            b.evaluate(
                `${rowCount}.hasAttribute('aria-invalid')&&${rowCount}===document.activeElement`,
            ),
        );
        assert.deepEqual(
            await b.evaluate(`[${cols}.value,${rowCount}.value]`),
            ['2', '0'],
            'a refused count keeps both fields',
        );
        await b.key('a', ['Control']);
        await b.type('1');
        await b.key('ArrowUp');
        await b.key('Enter');
        const head = `${titled}\n\n`;
        await expect(
            head +
                '\\table(header-rows: 1){\n  \\row{Heading | Heading}\n  \\row{Text | Text}\n}\n\n\\blankline',
        );
        await b.wait(async () => (await caret())?.collapsed === false);

        stage = 'Tab goes from cell to cell, each selected and typed over';
        await b.type('Item');
        await ready();
        for (const word of ['Cost', 'Stone', '40']) {
            await b.key('Tab');
            await ready();
            await b.wait(async () => (await caret())?.collapsed === false);
            await b.type(word);
            await ready();
        }
        const table = (rows, options = '(header-rows: 1)') =>
            `${head}\\table${options}{\n${rows.map((r) => `  \\row{${r}}\n`).join('')}}\n\n\\blankline`;
        await expect(table(['Item | Cost', 'Stone | 40']));

        stage = "the cell's text menu offers the table's commands; Insert Column Right";
        const at = await caretPoint();
        await b.rightClick(at.x, at.y);
        await click(hook('menu.column-right'));
        await expect(table(['Item | Cost | \\cell{}', 'Stone | 40 | \\cell{}']));
        await caretShown();
        await b.type('kg');
        await expect(table(['Item | Cost | \\cell{}', 'Stone | 40 | \\cell{kg}']));

        stage = 'Type → Header Row turns the header row off and on';
        await menu(hook('menu.type'), hook('menu.header-row'));
        await expect(table(['Item | Cost | \\cell{}', 'Stone | 40 | \\cell{kg}'], ''));
        await menu(hook('menu.type'), hook('menu.header-row'));
        await expect(table(['Item | Cost | \\cell{}', 'Stone | 40 | \\cell{kg}']));

        stage = 'Type → Delete Column takes the column away';
        await menu(hook('menu.type'), hook('menu.delete-column'));
        await expect(table(['Item | Cost', 'Stone | 40']));

        stage = 'Tab in the last cell adds a row, the caret in its first cell';
        await caretShown();
        await b.key('End');
        await b.key('Tab');
        await expect(table(['Item | Cost', 'Stone | 40', '\\cell{} | \\cell{}']));
        await caretShown();
        await b.type('Crane');
        await b.key('Tab');
        await ready();
        await b.type('55');
        await expect(table(['Item | Cost', 'Stone | 40', '\\cell{Crane} | \\cell{55}']));

        stage = 'a click below the table takes the empty paragraph after it';
        const below = await pagePoint(2, 6);
        await b.click(below.x, below.y);
        await caretShown();
        await b.type('Next steps');
        const rows = table(['Item | Cost', 'Stone | 40', '\\cell{Crane} | \\cell{55}']).replace(
            /\\blankline$/,
            '',
        );
        await expect(`${rows}Next steps`);

        stage =
            'Insert → List makes it a list; Tab makes the next item deeper, Shift+Tab shallower';
        await menu(hook('menu.insert'), hook('insert.list'));
        await expect(`${rows}\\list{\n  \\item{Next steps}\n}`);
        await b.key('End');
        await b.key('Enter');
        await b.type('Paint the crane');
        await expect(`${rows}\\list{\n  \\item{Next steps}\n  \\item{Paint the crane}\n}`);
        await b.key('Tab');
        await expect(
            `${rows}\\list{\n  \\item{Next steps\n    \\list{\n      \\item{Paint the crane}\n    }\n  }\n}`,
        );
        await b.key('Tab', ['Shift']);
        await expect(`${rows}\\list{\n  \\item{Next steps}\n  \\item{Paint the crane}\n}`);

        stage = 'Tab in body text writes a tab, the caret after it';
        await b.key('Enter');
        await b.key('Enter');
        await b.type('Due:Friday');
        await ready();
        for (let i = 0; i < 6; ++i) await b.key('ArrowLeft');
        await ready();
        await b.key('Tab');
        await ready();
        await b.type('next ');
        await expect(
            `${rows}\\list{\n  \\item{Next steps}\n  \\item{Paint the crane}\n}\n\nDue:\\tab()next Friday`,
        );

        stage =
            'a rectangle drawn beside the last line is selected, and Properties wraps text round it';
        const line = await caretPoint();
        const left = await pagePoint(4.5, 0);
        await click(hook('tool.rectangle'));
        await b.wait(() =>
            b.evaluate(`!!${frame}.contentDocument.querySelector('[data-publishing-draw]')`),
        );
        await queriesQuiet(b);
        await b.drag({ x: left.x, y: line.y }, { x: left.x + 90, y: line.y + 60 });
        await b.wait(async () => (await bytes()).includes('\\rectangle('));
        await ready();
        const drawn = await bytes();
        const shape = /\\rectangle\(anchor: free, x: [^)]*\)/.exec(drawn)?.[0];
        assert(shape, `a free rectangle written in text: ${JSON.stringify(drawn)}`);
        assert.equal(
            drawn.replace(`\n${shape}\n`, '\n'),
            steps.at(-1),
            'the rectangle on a line of its own is all that changed',
        );
        await chooseFromMenu(b, fieldControl('wrap.choice'), 'bounds');
        const wrapped = drawn.replace(shape, shape.replace(/\)$/, ', wrap: bounds)'));
        await b.wait(async () => (await bytes()) === wrapped);
        await ready();
        steps.push(await bytes());

        stage =
            'a click in text takes the caret back from the shape; Insert → Contents on an empty paragraph takes its place';
        const start = await pagePoint(1.2, 0);
        await b.click(start.x, line.y);
        await caretShown();
        await b.key('End', ['Control']);
        await b.key('Enter');
        await ready();
        await menu(hook('menu.insert'), hook('menu.contents'));
        await b.wait(async () => (await bytes()).includes('\\contents'));
        await ready();
        const done = await bytes();
        const ended = '\n\n\\contents(depth: 3)\n\n\\blankline\n}\n';
        assert.equal(done, steps.at(-1).replace(/\n\}\n$/, ended));

        stage = 'Undo goes back to the blank document, Redo forward to the finished one';
        const finished = done;
        for (let i = 0; i < 200 && (await bytes()) !== steps[0]; ++i) {
            await click(hook('edit.undo'));
            await ready();
        }
        assert.equal(await bytes(), steps[0], 'Undo reaches the blank document');
        for (let i = 0; i < 200 && (await bytes()) !== finished; ++i) {
            await click(hook('edit.redo'));
            await ready();
        }
        assert.equal(await bytes(), finished, 'Redo reaches the finished document');
        if (capture) console.log(JSON.stringify({ final: finished }));
    });
    console.log(JSON.stringify({ test: 'editor_blank_document_browser', route, ok: true }));
} catch (error) {
    console.error(`editor_blank_document_browser (${route}) failed at: ${stage}`);
    throw error;
} finally {
    await app.close();
}
