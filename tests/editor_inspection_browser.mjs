// What a publication tells of itself beside its page: the transcript of its text, and for a command
// chosen on the page its presentation, its contributors and the bytes of its source (PUBLISHING
// "Update transport"). An edit's publication leaves them out, and its page asks for them when one is
// opened and never before: not as text is typed, nor as a command's text is pressed. Each publication
// answers for itself, once: after an edit made while they were closed, after one made while they were
// open, and after one that lands while an answer is on its way, which nothing then shows. The editor
// hides these parts, so they are opened in the page's own document. argv: worker, browser, route
// (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    awaitPublication,
    pageDrawn,
    queriesQuiet,
    withEditorBrowser,
    wordPlaces,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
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
const typed = (letters) =>
    "\\command(stamp){ return doc.text('Stamped') }\n" +
    storySource('', `${letters}Alpha beta.\n\nBefore \\stamp after.`);
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`,
            page = `${frame}.contentWindow`;
        const state = () => b.evaluate("(async()=>(await fetch('state')).json())()");
        const reaches = async (source) => {
            await b.wait(async () => (await state()).projection === source);
            await awaitPublication(b);
            await queriesQuiet(b);
        };
        // The part titled so and what it has written, opened with `open`: its button, or its header.
        const part = (title) =>
            `[...${page}.document.querySelectorAll('aside details')].find((d)=>d.querySelector('summary').textContent.startsWith(${JSON.stringify(title)}))`;
        const written = (title) =>
            b.evaluate(
                `(()=>{const d=${part(title)};return d?{open:d.open,text:d.querySelector('div').innerText??'',pre:d.querySelector('pre')?.textContent??null}:null;})()`,
            );
        const opened = async (title) => {
            await b.evaluate(`void(${part(title)}.open=true)`);
            await b.wait(async () => (await written(title)).pre !== null);
            return written(title);
        };
        const TRANSCRIPT = 'Read-only logical text transcript',
            RANGES = 'Presentation and contribution ranges';
        const asked = () => b.evaluate(`${page}.litrynAsked`);
        const inspector = () =>
            b.evaluate(`${page}.document.querySelector('#inspector').textContent`);
        const choose = async (word, words) => {
            const { start } = (await wordPlaces(b, words))[word];
            await b.click(start.x, start.y);
            await b.evaluate(pageDrawn);
        };
        const words = (letters) => [`${letters}Alpha`, 'beta.', 'Before', 'Stamped', 'after.'];
        // The letter `letter` typed at the start of the text, after those there.
        const types = async (letter, before) => {
            await choose(`${before}Alpha`, words(before));
            await b.key('Home');
            for (let i = 0; i < before.length; i++) await b.key('ArrowRight');
            await b.type(letter);
            await reaches(typed(before + letter));
        };
        const text = (letters) => `${letters}Alpha beta.\n\nBefore Stamped after.`;

        stage = 'open the document';
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await b.evaluate('window.confirm=()=>true');
        const file = path.join(b.downloadDir, 'inspection.litryn');
        await fs.writeFile(file, typed(''));
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await state()).projection === typed(''));
        if (!(await state()).authorized) await b.clickElement(hook('scripts.trust'));
        await b.wait(async () => (await state()).authorized);
        await reaches(typed(''));
        // Hold the answer after reading it. Cancelling an unfinished fetch on retirement
        // cannot by itself protect the inspector from a reply that has already arrived.
        await b.evaluate(
            `(()=>{const w=${page},send=w.fetch;w.litrynAsked=[];w.fetch=async(...args)=>{
                const at=new URL(args[0],w.location.href).pathname;
                if(!at.endsWith('/inspection.json'))return send(...args);
                const reply=await send(...args),body=await reply.text();
                w.litrynAsked.push(at);
                await w.litrynAnswers;
                if(w.litrynWrong){
                    const wrong=JSON.parse(body);
                    wrong.stories[0].evaluation=wrong.stories[0].evaluation==='1'?'2':'1';
                    return new w.Response(JSON.stringify(wrong));
                }
                return new w.Response(body,{status:reply.status});
            };})()`,
        );

        stage = 'an edit made while they are closed';
        await types('x', '');
        await choose('Stamped', words('x'));
        assert.match(await inspector(), /Written command: stamp/, "a press on the command's text");
        assert.deepEqual(await asked(), [], 'nothing asked while nothing is opened');
        assert.equal((await opened(TRANSCRIPT)).pre, text('x'));
        const ranges = await opened(RANGES);
        assert.match(ranges.text, /Contributors: 1 records/);
        assert.match(ranges.text, /requested family "Tinos"/);
        const [stamped] = JSON.parse(ranges.pre);
        assert.deepEqual(
            [stamped.paragraph, stamped.start, stamped.length],
            [1, text('x').replace('\n\n', '').indexOf('Stamped'), 'Stamped'.length],
        );
        const showSource = () =>
            b.evaluate(
                `[...${page}.document.querySelectorAll('#inspector button')].find((e)=>e.textContent==='Show invocation source').click()`,
            );
        await showSource();
        const source = () => b.evaluate(`${page}.document.querySelector('#source').textContent`);
        await b.wait(async () => (await source()) !== '');
        const at = typed('x').lastIndexOf('\\stamp'),
            { revision } = await state();
        assert.match(
            await source(),
            new RegExp(`revision ${revision}, bytes \\[${at}, ${at + 6}\\)`),
        );
        assert(((await source()).split('\n')[1] ?? '').startsWith('\\stamp'), await source());
        const first = await asked();
        assert.equal(first.length, 1, `one answer serves them all: ${first}`);

        stage = 'an edit made while they are open';
        await types('y', 'x');
        const closed = await written(TRANSCRIPT);
        assert.deepEqual(
            [closed.open, closed.pre],
            [false, null],
            'the next publication is its own',
        );
        assert.deepEqual(await asked(), first, 'nor does the edit ask');
        assert.equal((await opened(TRANSCRIPT)).pre, text('xy'));
        const second = await asked();
        assert.equal(second.length, 2);
        assert.notEqual(second[1], second[0], 'asked at its own address');

        stage = 'an edit that lands while an answer is on its way';
        await types('z', 'xy');
        await b.evaluate(
            `(()=>{const w=${page};w.litrynAnswers=new Promise((r)=>(w.litrynAnswer=r));w.litrynLeft=${part(TRANSCRIPT)};w.litrynLeft.open=true;})()`,
        );
        await b.wait(async () => (await asked()).length === 3);
        await types('w', 'xyz');
        await b.evaluate(`(()=>{const w=${page};delete w.litrynAnswers;w.litrynAnswer();})()`);
        await b.evaluate(pageDrawn);
        assert.equal(await b.evaluate(`${page}.litrynLeft.querySelector('div').textContent`), '');
        assert.equal((await written(TRANSCRIPT)).pre, null);
        assert.equal((await opened(TRANSCRIPT)).pre, text('xyzw'));
        assert.equal((await asked()).length, 4);

        stage = 'selection cleared while its source is on the way';
        await types('a', 'xyzw');
        await choose('Stamped', words('xyzwa'));
        await b.evaluate(
            `(()=>{const w=${page};w.litrynAnswers=new Promise((r)=>(w.litrynAnswer=r));})()`,
        );
        await showSource();
        await b.wait(async () => (await asked()).length === 5);
        await choose('Before', words('xyzwa'));
        await b.evaluate(`(()=>{const w=${page};delete w.litrynAnswers;w.litrynAnswer();})()`);
        assert.equal((await opened(TRANSCRIPT)).pre, text('xyzwa'));
        assert.equal(await source(), '', 'clearing a selection also retires its source request');
        assert.equal((await asked()).length, 5);

        stage = 'refuse a different evaluation and try again';
        await types('b', 'xyzwa');
        await b.evaluate(`(()=>{${page}.litrynWrong=true;${part(TRANSCRIPT)}.open=true;})()`);
        await b.wait(async () => (await written(TRANSCRIPT)).text.includes('Inspection refused'));
        assert.equal((await written(TRANSCRIPT)).pre, null);
        await b.evaluate(`(()=>{delete ${page}.litrynWrong;${part(TRANSCRIPT)}.open=false;})()`);
        await b.evaluate(pageDrawn);
        assert.equal((await opened(TRANSCRIPT)).pre, text('xyzwab'));
        assert.equal((await asked()).length, 7);
        assert(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            'PASS inspection: transcript, contexts, contributors and source are asked for when opened, and are of the publication shown',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
