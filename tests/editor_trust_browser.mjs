// What trusting a document covers (SCRIPTING "Trust"), on either engine route, whose Lua runtimes
// are not the same: a document with Lua of its own, a chapter's and a library's opens as a project,
// and none of it runs. The notice over its pages leads to File › Dependencies, which names the three
// files, says what one grant covers and what ends it, and gives it. That runs all three. Text
// typed asks nothing; the library's Lua changed there ends the grant for all three, and its old
// bytes bring it back. The project downloaded and opened again has not run.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { encodeProject, writeProjectEntries } from '../apps/editor/host/project.mjs';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitPublication,
    awaitShownPage,
    downloadedProject,
    openSourcePane,
    shownParagraphs,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { caretAtOffset } from './story_fixture.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${face}.ttf`),
              ),
          });
const declares = (name, says) => `\\command(${name}){ return doc.text('${says}') }\n`;
const FILES = ['chapters/tide.litryn', 'styles/house.litryn'];
const document =
    '\\use(house, file: "styles/house.litryn")\n' +
    declares('total', 'document ran') +
    '\n\\paginate(opening){\nHere \\total and \\house.stamp stand.\n}\n\n\\include("chapters/tide.litryn")\n';
const chapter = declares('tide', 'chapter ran') + '\n\\paginate(tides){\nThere \\tide stands.\n}\n';
const library = declares('stamp', 'library ran');
const RAN = ['document ran', 'chapter ran', 'library ran'];
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // The words of the pages: which of the three files' Lua ran, or that each call stands as a
        // block that needs trust. They are asked for once the page shows what is published: asked of a
        // publication already replaced, the browser logs a 404, which counts as an error here.
        const words = async () => ((await shownParagraphs(b)) ?? []).join('\n');
        const shows = async (texts, no) => {
            await awaitPublication(b);
            await b
                .wait(async () => {
                    const said = await words();
                    return (
                        texts.every((t) => said.includes(t)) && !no.some((t) => said.includes(t))
                    );
                })
                .catch(async () => {
                    throw Error(`the pages say ${JSON.stringify(await words())}`);
                });
        };
        const hidden = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)}).hidden`);
        // What File › Dependencies says of the Lua, once it says whether it runs.
        const said = async (runs) => {
            const read = () =>
                b.evaluate(
                    `document.querySelector(${jsHook('dependencies.trust')}).textContent.trim()`,
                );
            await b.wait(async () => (await read()).includes(runs ? ' runs: ' : ' has not run: '));
            const text = await read();
            for (const file of FILES) assert(text.includes(file), `${file}: ${text}`);
            assert.match(text, /^Lua in \S[^,]*, \S+ and \S+ /, 'and the document itself');
            assert.match(text, /when any of that Lua changes/, 'what ends it');
            assert.match(text, /no file, network or clock/, 'what it reaches');
            assert.equal(
                await hidden(hook('dependencies.run')),
                runs,
                'Trust beside it until it runs',
            );
        };
        const opens = async (file) => {
            const { document: before } = await state();
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await state()).document !== before);
            await awaitPublication(b);
        };

        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() =>
            b.evaluate('!!document.querySelector(".cm-content")').catch(() => false),
        );
        await awaitShownPage(b);
        await b.evaluate('window.confirm=()=>true');
        await click(hook('menu.file'));
        await click(hook('file.save-project'));
        const blank = await downloadedProject(b);
        await fs.rm(blank.at);
        const [chapterPath, libraryPath] = FILES;
        // The faces the profile names travel with it, as in the project it comes from.
        const { manifest, entries } = blank.project;
        const project = await writeProjectEntries({
            source: Buffer.from(document),
            profile: entries.get('profile.json'),
            fonts: manifest.fonts.map((r) => entries.get(r.path)),
            licenses: manifest.licenses.map((r) => entries.get(r.path)),
            libraries: [
                { path: chapterPath, bytes: Buffer.from(chapter) },
                { path: libraryPath, bytes: Buffer.from(library) },
            ],
        });
        const file = path.join(b.downloadDir, 'Tides.litryn-project');
        await fs.writeFile(file, await encodeProject(project));

        stage = 'opened, none of its Lua has run';
        await opens(file);
        await fs.rm(file);
        assert.equal((await state()).authorized, false);
        await shows(['Needs trust'], RAN);

        stage = 'the notice leads to what Trust runs';
        await click(hook('scripts.what'));
        await said(false);
        await click(hook('dependencies.run'));
        await said(true);
        assert.equal((await state()).trusted, true);
        await click(hook('dependencies.close'));
        await shows(RAN, ['Needs trust']);
        assert.equal(await hidden(hook('preview.stale')), true, 'no notice over the pages');

        stage = 'text typed asks nothing';
        await openSourcePane(b);
        await caretAtOffset(b, document.indexOf(' stand.'));
        await b.type(' now');
        await b.wait(async () => (await source()).includes('\\house.stamp now stand.'));
        await awaitPublication(b);
        await shows([...RAN, 'now stand.'], ['Needs trust']);
        assert.equal((await state()).trusted, true);

        stage = "the library's Lua changed ends it for every file, and its old bytes bring it back";
        const button = (label) =>
            `[...document.querySelectorAll(${jsHook('dependencies.list', ' button')})].find((e)=>e.textContent===${JSON.stringify(label)})`;
        const press = async (label) => {
            await b.wait(() => b.evaluate(`!!${button(label)}`));
            await b.evaluate(`${button(label)}.click()`);
        };
        await click(hook('menu.file'));
        await click(hook('file.dependencies'));
        await press('Edit');
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('dependencies.text')}).value.includes('library ran')`,
            ),
        );
        await b.evaluate(
            `(()=>{const t=document.querySelector(${jsHook('dependencies.text')});t.value=t.value.replace('library ran','library ran again');document.querySelector(${jsHook('dependencies.editor')}).requestSubmit()})()`,
        );
        await said(false);
        assert.equal((await state()).authorized, false);
        await shows(['Needs trust'], RAN);
        await press('Undo library change');
        await said(true);
        await click(hook('dependencies.close'));
        await shows(RAN, ['Needs trust', 'again']);

        stage = 'the same bytes opened again have not run';
        const kept = await source();
        await click(hook('menu.file'));
        await click(hook('file.save-project'));
        const again = await downloadedProject(b);
        await opens(again.at);
        assert.equal(await source(), kept);
        assert.equal((await state()).authorized, false);
        await shows(['Needs trust'], RAN);
        await click(hook('scripts.trust'));
        await b.wait(async () => (await state()).trusted);
        await shows(RAN, ['Needs trust']);
        assert.deepEqual(b.errors, []);
    });
    console.log(JSON.stringify({ browser, route, trust: 'ok' }));
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
