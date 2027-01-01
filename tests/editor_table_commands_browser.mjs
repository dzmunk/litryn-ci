// The table commands on a table written by hand (EDITOR_APP "Tables from the page"): comments among
// its cells, a cell over two columns, widths, a header row in a row below another table's. From a
// caret or selected text on the page, by the text menu, the Type menu and Tab, and from a caret in
// Source: rows and columns put in and taken out, the header row, cells turned and merged, the table
// taken away. After each the source is exactly what the command writes, every other byte as it was, and a
// letter typed goes where the caret then stands; one Undo takes the command back and one Redo makes
// it again. The only column of a table is not taken away: the notice says why and what to do.
// Ctrl+Enter behind the text before a table starts the table on the next page.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    openSourcePane,
    sourceTextPoint,
    withEditorBrowser,
    wordPlaces,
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
// Each word stands once on the page, in this order.
const words = ['Stores', 'Cordage', 'Keys', 'Rope', 'Twine', 'Locks', 'Alone', 'Signed'];
const head = String.raw`\document(width: 6in, height: 5in, margin: 0.5in, font-size: 14pt, hyphenate: false)
\paginate(story){Stores

`;
const both = '\\row{\n    -- both halves\n    \\cell(span: 2){Cordage} | Keys\n  }';
const tail = '\n\n\\table{\\row[[Alone]]}\n\nSigned}\n';
/** The document with this for its first table. */
const holding = (table) => `${head}${table}${tail}`;
const table = (rows, options = '(column-widths: [1fr, 2fr, 1fr])') =>
    `\\table${options}{\n${rows.map((row) => `  ${row}\n`).join('')}}`;
const source = holding(table([both, '\\row{Rope | Twine | Locks}']));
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
        const notice = () =>
            b.evaluate(`document.querySelector(${jsHook('status.notice')})?.textContent ?? ''`);
        const until = async (expected) => {
            await b
                .wait(async () => (await bytes()) === expected)
                .catch(async (error) => {
                    throw Error(
                        `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}, notice ${JSON.stringify(await notice())}`,
                    );
                });
            await ready();
        };
        const collapsed = async (wanted) =>
            b.wait(
                async () =>
                    (await b.evaluate(
                        `${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection?.collapsed`,
                    )) === wanted,
            );
        const placed = async (word) => (await wordPlaces(b, words))[word];
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const fromMenu = async (item) => {
            await click(hook('menu.type'));
            await click(item);
        };
        const caretIn = async (word) => {
            const { start } = await placed(word);
            await b.click(start.x, start.y);
            await collapsed(true);
        };
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
        /** The table once `command` has run, `^` where its caret stands: a letter goes there; the
         * command goes back in one Undo, again in one Redo, and back. */
        const makes = async (command, wanted) => {
            const made = holding(wanted.replace('^', ''));
            await command();
            await until(made);
            await collapsed(true);
            await b.type('x');
            await until(holding(wanted.replace('^', 'x')));
            await b.key('z', [ctrl]);
            await until(made);
            await b.key('z', [ctrl]);
            await until(source);
            await b.key('y', [ctrl]);
            await until(made);
            await b.key('z', [ctrl]);
            await until(source);
        };

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate('window.confirm=()=>true');
        const file = path.join(b.downloadDir, 'table-commands.litryn');
        await fs.writeFile(file, source);
        await b.files(hook('file.open-input'), [file]);
        await until(source);

        stage = 'Delete Column in the text menu of the cell beside one over two columns';
        const keys = await placed('Keys');
        await makes(
            async () => {
                await b.rightClick(keys.start.x, keys.start.y);
                await click(hook('menu.delete-column'));
            },
            table(
                [
                    '\\row{\n    -- both halves\n    \\cell(span: 2){^Cordage}\n  }',
                    '\\row{Rope | Twine}',
                ],
                '(column-widths: [1fr, 2fr])',
            ),
        );

        stage = 'Insert Column Left there';
        await caretIn('Keys');
        await makes(
            () => fromMenu(hook('menu.column-left')),
            table(
                [
                    '\\row{\n    -- both halves\n    \\cell(span: 2){Cordage} | \\cell{^} | Keys\n  }',
                    '\\row{Rope | Twine | \\cell{} | Locks}',
                ],
                '(column-widths: [1fr, 2fr, 1fr, 1fr])',
            ),
        );

        stage = 'Insert Row Above and Delete Row';
        await caretIn('Twine');
        await makes(
            () => fromMenu(hook('menu.row-above')),
            table([both, '\\row{\\cell{^} | \\cell{} | \\cell{}}', '\\row{Rope | Twine | Locks}']),
        );
        await caretIn('Twine');
        await makes(
            () => fromMenu(hook('menu.delete-row')),
            table(['\\row{\n    -- both halves\n    \\cell(span: 2){^Cordage} | Keys\n  }']),
        );

        stage = 'Header Row, ticked in the Type menu while the table has one';
        const ticked = async (wanted) => {
            await click(hook('menu.type'));
            await b.wait(
                async () =>
                    (await b.evaluate(
                        `document.querySelector(${jsHook('menu.header-row')})?.getAttribute('aria-checked')`,
                    )) === String(wanted),
            );
        };
        const rows = [both, '\\row{Rope | Twine | Locks}'];
        await caretIn('Locks');
        await ticked(false);
        await click(hook('menu.header-row'));
        const headed = holding(table(rows, '(column-widths: [1fr, 2fr, 1fr], header-rows: 1)'));
        await until(headed);
        await caretIn('Locks');
        await ticked(true);
        await click(hook('menu.header-row'));
        await until(source);
        await b.key('z', [ctrl]);
        await until(headed);
        await b.key('z', [ctrl]);
        await until(source);

        stage = 'Keep Table Together, ticked while the table stays in one column';
        const tickedWhole = async (wanted) => {
            await click(hook('menu.type'));
            await b.wait(
                async () =>
                    (await b.evaluate(
                        `document.querySelector(${jsHook('menu.keep-table')})?.getAttribute('aria-checked')`,
                    )) === String(wanted),
            );
        };
        await caretIn('Locks');
        await tickedWhole(true);
        await click(hook('menu.keep-table'));
        await until(holding(table(rows, '(column-widths: [1fr, 2fr, 1fr], keep-together: false)')));
        await caretIn('Locks');
        await tickedWhole(false);
        await click(hook('menu.keep-table'));
        await until(source);

        const { start } = await placed('Rope');
        const { end } = await placed('Twine');
        const twoCells = async () => {
            await b.drag(start, end);
            await collapsed(false);
        };

        stage = 'Turn Table Cell over text selected in two cells, ticked as they stand';
        /** Opens the four ways a cell's text can stand and gives the hooks of those ticked. */
        const ways = async () => {
            await fromMenu(hook('menu.cell-rotation'));
            return b.evaluate(
                `[...document.querySelectorAll('[data-test^="cell-rotation."][aria-checked=true]')].map((e)=>e.dataset.test).join(' ')`,
            );
        };
        const standing = async (wanted) => {
            await b.wait(async () => {
                const found = await ways();
                if (found === wanted) return true;
                await b.key('Escape');
                await b.key('Escape');
                return false;
            });
        };
        await twoCells();
        await standing('cell-rotation.upright');
        await click(hook('cell-rotation.left'));
        const turned =
            '\\row{\\cell(rotation: 90deg){Rope} | \\cell(rotation: 90deg){Twine} | Locks}';
        await until(holding(table([both, turned])));
        await collapsed(false);
        await standing('cell-rotation.left');
        await click(hook('cell-rotation.upright'));
        await until(holding(table([both, '\\row{\\cell{Rope} | \\cell{Twine} | Locks}'])));
        await b.key('z', [ctrl]);
        await until(holding(table([both, turned])));
        await b.key('z', [ctrl]);
        await until(source);

        stage = 'Merge Table Cells over text selected in two cells';
        await twoCells();
        await makes(
            () => fromMenu(hook('menu.merge-cells')),
            table([both, '\\row{\\cell(span: 2){^Rope\n\nTwine} | Locks}']),
        );

        stage = "Tab and Shift+Tab select the next and the previous cell's text, typed over";
        await caretIn('Keys');
        await b.key('Tab');
        await collapsed(false);
        await b.key('Tab', ['Shift']);
        await collapsed(false);
        await b.key('Tab', ['Shift']);
        await collapsed(false);
        await b.type('y');
        await until(source.replace('Cordage', 'y'));
        await b.key('z', [ctrl]);
        await until(source);

        stage = 'the only column of a table stays, and the notice says what to do';
        await caretIn('Alone');
        await fromMenu(hook('menu.delete-column'));
        await b.wait(async () => (await notice()).includes('choose Delete Table'));
        assert.equal(await bytes(), source, 'the document is as it was');

        stage = 'Delete Table at the caret that still stands there, then in the text after it';
        await collapsed(true);
        await fromMenu(hook('menu.delete-table'));
        const gone = source.replace('\\table{\\row[[Alone]]}\n\n', '');
        await until(gone);
        await collapsed(true);
        await b.type('x');
        await until(gone.replace('Signed', 'xSigned'));
        await b.key('z', [ctrl]);
        await until(gone);
        await b.key('z', [ctrl]);
        await until(source);

        stage = 'Ctrl+Enter before a table starts it on the next page';
        const broken = source.replace('Stores\n\n', 'Stores\n\n\\break(page)\n\n');
        await caretIn('Stores');
        await b.key('End');
        await b.key('Enter', [ctrl]);
        await until(broken);
        // The first page is left with that word alone.
        await wordPlaces(b, ['Stores']);
        await collapsed(true);
        await b.type('x');
        await until(broken.replace('Cordage', 'xCordage'));
        await b.key('z', [ctrl]);
        await until(broken);
        await b.key('z', [ctrl]);
        await until(source);

        stage = 'Insert Column Right at a caret in Source';
        await openSourcePane(b);
        await b.clickAt(sourceTextPoint('Twine', 2));
        await fromMenu(hook('menu.column-right'));
        await until(
            holding(
                table(
                    [
                        '\\row{\n    -- both halves\n    \\cell(span: 2){Cordage} | \\cell{} | Keys\n  }',
                        '\\row{Rope | Twine | \\cell{} | Locks}',
                    ],
                    '(column-widths: [1fr, 2fr, 2fr, 1fr])',
                ),
            ),
        );
        await b.key('z', [ctrl]);
        await until(source);

        assert.deepEqual(b.errors, []);
        console.log(
            `PASS rows, columns, the header row, turned and merged cells and the whole table changed from the page and from Source in a table with comments and a cell over two columns: exact bytes, the caret, one Undo and one Redo each; Tab and Shift+Tab from cell to cell; the only column refused with what to do; a page break before the table moves it (${route}, ${browser})`,
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
