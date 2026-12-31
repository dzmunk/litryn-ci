// Source's completion list and its notes in the real editor, natively and with the browser's own
// engine, before trust: the document's Lua would fail if it ever ran, so a working list proves that
// the language service only reads. What can be written at the caret comes from the language and from
// the document; a letter narrows the list; what is chosen is written as typing is, and an option's
// name is followed by its values; Escape and a press elsewhere leave the list; a name under the
// pointer says what it is, and F12, the menu and Ctrl+click show where it is declared.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    openSourcePane,
    pause,
    sourceTextPoint,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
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
const written = String.raw`\let(rust: (r: 180, g: 80, b: 40))
\style(Lead, font-size: 14pt, color: rust)
\command(note, inputs: (kind: \choice([info, warn]), size: 11pt), subject: kind, takes: inline){
  error('must not run')
}
\lua{error('must not run')}
\paginate(text){
\heading(id: start){A beginning}

Some words, (as they stand).
}
`;
const directory = temporaryDirectory('litryn-completion-');
const file = path.join(directory, 'Completion.litryn');
await fs.writeFile(file, written);
let stage = 'open';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const text = async () => Buffer.from((await state()).source, 'base64').toString();
        /** The text of Source once it holds `part`. */
        const holds = (part) => b.wait(async () => (await text()).includes(part));
        const listed = () =>
            b.evaluate(
                `Array.from(document.querySelectorAll(${jsHook('completion.list', ' li b')})).map((e)=>e.textContent)`,
            );
        /** Waits for the list `fits` takes, and says what stood there instead. */
        const showing = async (fits) => {
            const wanted = Array.isArray(fits)
                ? (l) => JSON.stringify(l) === JSON.stringify(fits)
                : fits;
            await b
                .wait(async () => wanted(await listed()))
                .catch(async (error) => {
                    throw Error(`${error.message}: listed ${JSON.stringify(await listed())}`);
                });
            return listed();
        };
        const chosen = () =>
            b.evaluate(
                `document.querySelector(${jsHook('completion.list', ' [aria-selected=true] b')})?.textContent??null`,
            );
        const said = (hooked) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${hooked});return e&&!e.hidden?e.innerText:null})()`,
            );
        const gone = () => showing([]);

        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await holds('Some words');
        assert.equal((await state()).trusted, false);
        await openSourcePane(b);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({selection:{anchor:${written.indexOf('stand).') + 7}}})})()`,
        );

        stage = 'commands';
        await b.type('\n\n\\');
        const commands = await showing((l) => l.includes('heading'));
        assert.equal(commands[0], 'note', "the document's own come first");
        for (const name of ['strong', 'list', 'figure', 'ref'])
            assert(commands.includes(name), `${name} may stand in the text`);
        assert(!commands.includes('let'), 'a declaration may not');
        assert.equal(await chosen(), null, 'none is chosen by itself');
        await b.type('hea');
        await showing(['heading']);
        assert.equal(await chosen(), 'heading');
        assert.match(await said(jsHook('completion.about')), /^A heading/);
        await b.key('Enter');
        await holds('\\heading\n}');
        await gone();

        stage = 'options';
        await b.type('(');
        const options = await showing((l) => l.includes('style'));
        assert(options.includes('level') && options.includes('id'), options.join());
        await b.type('sty');
        await b.wait(async () => (await chosen()) === 'style');
        await b.key('Tab');
        await holds('\\heading(style: ');
        assert.deepEqual(await showing((l) => l.includes('Lead')), ['Lead'], 'its values follow');
        await b.type('L');
        await b.key('Enter');
        await holds('\\heading(style: Lead\n}');
        await gone();
        await b.type('){More}\n\n\\note(');
        await holds('\\note(\n}');
        await showing(['info', 'warn', 'kind', 'size']);
        await b.type('ki');
        await showing(['kind']);
        await b.key('Tab');
        await holds('\\note(kind: ');
        await showing(['info', 'warn']);

        stage = 'choosing';
        // Asked for, the first is chosen; what is chosen since stands when the answer comes late.
        await b.key(' ', ['Control']);
        await b.wait(async () => (await chosen()) === 'info');
        await b.key('ArrowDown');
        await b.wait(async () => (await chosen()) === 'warn');
        await pause(500);
        assert.equal(await chosen(), 'warn');
        await b.key('Enter');
        await holds('\\note(kind: warn\n}');

        stage = 'escape';
        await b.type(',');
        await showing(['size']);
        await b.type(' ');
        await holds('\\note(kind: warn, \n}');
        assert.deepEqual(await listed(), ['size'], 'space before it is not of the name');
        await b.key('Escape');
        await gone();
        // Nor does a late answer open a list that was left, which would take this Enter.
        await pause(500);
        assert.deepEqual(await listed(), []);
        await b.key('Enter');
        await holds('\\note(kind: warn, \n\n}');
        await b.type('){Seen}');
        await holds('){Seen}\n}');

        stage = 'prose';
        // A comma in the prose offers nothing; a target's name is what \ref takes.
        await b.type(' Words, (more), as they come.');
        await holds('as they come.');
        await pause(500);
        assert.deepEqual(await listed(), []);
        await b.type(' \\ref(');
        const targets = await showing((l) => l.includes('start'));
        assert(targets.includes('text'), 'the text itself may be referred to');
        // A press on the page leaves the text and the list.
        await b.click(
            ...(await b.evaluate(
                `(()=>{const r=document.querySelector(${jsHook('preview.frame')}).getBoundingClientRect();return [r.right-60,r.top+80]})()`,
            )),
        );
        await gone();

        stage = 'note';
        const place = (scrolled) =>
            b.evaluate(
                `(()=>{const p=(${sourceTextPoint('\\note(kind', 3)})(${scrolled});return [p.x,p.y]})()`,
            );
        await place(true);
        const [x, y] = await place(false);
        await b.move(x - 12, y);
        await b.move(x, y);
        await b.wait(async () => !!(await said(jsHook('completion.note'))));
        assert.match(await said(jsHook('completion.note')), /note\(kind/);
        await b.move(2, 2);
        await b.wait(async () => (await said(jsHook('completion.note'))) === null);

        stage = 'declaration';
        /** What Source's selection holds, once it is `wanted`, and the text before it. */
        const selects = async (wanted, before) => {
            const selected = () =>
                b.evaluate(
                    `(()=>{const {doc,selection:{main}}=document.querySelector('.cm-content').cmTile.root.view.state;return [doc.sliceString(main.from,main.to),doc.sliceString(0,main.from).split('\\n').pop()]})()`,
                );
            await b
                .wait(async () => {
                    const [text, line] = await selected();
                    return text === wanted && line === before;
                })
                .catch(async (error) => {
                    throw Error(`${error.message}: selected ${JSON.stringify(await selected())}`);
                });
        };
        const caretIn = (words, offset) =>
            b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({selection:{anchor:v.state.doc.toString().indexOf(${JSON.stringify(words)})+${offset}}})})()`,
            );
        const notice = () =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${jsHook('status.notice')});return e&&!e.hidden?e.textContent:''})()`,
            );
        await caretIn('color: rust', 9);
        await b.key('F12');
        await selects('rust', '\\let(');
        await caretIn('style: Lead', 9);
        await b.clickElement(hook('menu.edit'));
        await b.clickElement(hook('source.show-declaration'));
        await selects('Lead', '\\style(');
        await place(true);
        const [px, py] = await place(false);
        await b.click(px, py, { modifiers: ['Control'] });
        await selects('note', '\\command(');
        assert.equal(await notice(), '');
        await caretIn('Some words', 7);
        await b.key('F12');
        await b.wait(async () => /declares nothing/.test(await notice()));

        const last = await state();
        assert.equal(last.trusted, false);
        assert.doesNotMatch(last.diagnostic || '', /must not run/);
    });
    console.log(
        `PASS Source offers what can be written at the caret, says what a name is and shows where it is declared, before trust (${route})`,
    );
} catch (error) {
    console.error(`stage: ${stage}`);
    throw error;
} finally {
    await app.close();
    await fs.rm(directory, { recursive: true, force: true });
}
