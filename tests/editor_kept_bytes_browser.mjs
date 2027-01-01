// A file holding bytes that are not text opens (EDITING "Bytes are authority"), on either engine
// route: Source draws each atom, and each run of control characters, as a box of its bytes, labelled
// and titled; Backspace beside one takes its bytes whole and typing writes UTF-8, the problem going;
// Undo restores the bytes; every byte left alone is kept exactly. Beside its name the document says
// how it stands to its file, and only changes in no file are asked about before Open replaces them.
import path from 'node:path';
import fs from 'node:fs/promises';
import os from 'node:os';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    awaitPublication,
    awaitShownPage,
} from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
// The example, with two control characters in its first paragraph.
const example = await fs.readFile('examples/kept-bytes.litryn');
const controls = example.indexOf('Its menu');
const original = Buffer.concat([
    example.subarray(0, controls),
    Buffer.from([0x0b, 0x1b]),
    example.subarray(controls),
]);
const standing = `document.querySelector(${jsHook('status.save-state')}).textContent`;
const folder = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-kept-'));
const file = path.join(folder, 'kept-bytes.litryn');
await fs.writeFile(file, original);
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
try {
    await withEditorBrowser(browser, async (b) => {
        // The session's state as the page reads it, on either route.
        let state = null;
        const read = async () =>
            (state = await b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            ));
        const bytes = async () => Buffer.from((await read()).source, 'base64');
        const problems = () => state.problems.filter((p) => p.code === 3380).length;
        await b.navigate(app.url);
        await b.wait(() =>
            b.evaluate('!!document.querySelector(".cm-content")').catch(() => false),
        );
        await awaitShownPage(b);
        // Nothing is lost with a document in which nothing was written: Open asks nothing.
        await b.evaluate('(window.asked=0,window.confirm=()=>(window.asked++,window.allowed))');
        const asked = () => b.evaluate('window.asked');
        const said = async (text) =>
            b
                .wait(async () => (await b.evaluate(standing)) === text)
                .catch(async () => {
                    throw Error(`${text}: the title says ${await b.evaluate(standing)}`);
                });
        await said('No file yet');
        let opened = (await read()).document;
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await read()).document !== opened);
        await awaitPublication(b);
        check((await bytes()).equals(original), 'Open keeps every byte of the file');
        await said('No changes');
        check((await asked()) === 0, 'An untouched new document is replaced without a question');
        const atoms = state.atoms;
        const e9 = original.indexOf(0xe9),
            nul = original.indexOf(0);
        check(
            atoms.length === 9 && atoms[1] === e9 && atoms[2] === 1 && atoms[7] === nul,
            `Each run and the NUL is one atom: ${JSON.stringify(atoms)}`,
        );
        check(problems() === 4, 'Each run is a problem on the page, the NUL and the controls too');
        // Its mark stands round the one character it is set as.
        const marks = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page g[data-problems] rect.native-problem')].map((r)=>{const {x,y,width,height}=r.getBoundingClientRect();return{x,y,width,height}})`,
            );
        await b.wait(async () => (await marks()).length === 4);
        const marked = await marks();
        check(
            marked.every(({ width, height }) => width > 0 && width < 2 * height) &&
                new Set(marked.map(({ x, y }) => `${x} ${y}`)).size === 4,
            `The page marks each run at its character: ${JSON.stringify(marked)}`,
        );
        await openSourcePane(b);
        // The boxes the visible lines hold, in order: the heading's, the paragraph's two, the NUL.
        const boxes = () =>
            b.evaluate(
                `[...document.querySelectorAll('.cm-atom')].map((e)=>[e.textContent,e.getAttribute('aria-label'),e.dataset.tooltip])`,
            );
        await b.wait(async () => (await boxes()).length === 4);
        const drawn = await boxes();
        check(
            drawn.map((d) => d[0]).join() === 'E9,E9,0B 1B,00' &&
                drawn[0][1] === 'invalid byte E9' &&
                drawn[2][1] === 'invalid bytes 0B 1B' &&
                drawn[0][2].includes('keeps them exactly'),
            `Source draws each run as a box of its bytes: ${JSON.stringify(drawn)}`,
        );
        // Backspace after the heading's atom takes its byte; typing writes UTF-8.
        const revision = BigInt((await read()).revision);
        await caretAtOffset(b, atoms[0] + 1);
        await b.key('Backspace');
        await b.wait(async () => (await bytes()).length === original.length - 1);
        // Changed, it asks, and stays when the answer is no.
        await said('Unsaved changes');
        opened = state.document;
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await asked()) === 1);
        check((await read()).document === opened, 'What was changed stays when Open is declined');
        const mended = Buffer.concat([
            original.subarray(0, e9),
            Buffer.from('é'),
            original.subarray(e9 + 1),
        ]);
        await b.type('é');
        await b.wait(async () => (await bytes()).equals(mended));
        await awaitPublication(b);
        await b.wait(async () => (await read()) && problems() === 3);
        check(
            BigInt(state.revision) === revision + 2n,
            'The deletion and the typing are each one source transaction',
        );
        await b.wait(async () => (await boxes()).length === 3);
        // Ctrl+Z twice in Source restores the byte exactly.
        await b.key('z', ['Control']);
        await b.wait(async () => (await bytes()).length === original.length - 1);
        await b.key('z', ['Control']);
        await b.wait(async () => (await bytes()).equals(original));
        await b.wait(async () => (await boxes()).length === 4);
        await said('No changes');
        // So does Backspace after the control characters: both go, and both come back.
        await caretAtOffset(b, new TextDecoder().decode(original.subarray(0, controls + 2)).length);
        await b.key('Backspace');
        await b.wait(async () => (await bytes()).equals(example));
        await b.key('z', ['Control']);
        await b.wait(async () => (await bytes()).equals(original));
        await b.wait(async () => (await boxes()).length === 4);
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({ browser: b.version, route, atoms: atoms.length / 3, mended: true }),
        );
    });
} finally {
    await app.close();
    await fs.rm(folder, { recursive: true, force: true });
}
