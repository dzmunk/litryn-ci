// Save beside what else goes on (EDITOR_APP "Application and files"), on either engine route: a file
// slow to write while the person saves again, exports a PDF, types and undoes; a file that cannot be
// written; answers lost on their way; a project packed while Source is typed in; another document
// opened, and the page left, before the file is closed. Each file holds the document as it was when
// Save asked, only the document written counts as saved, and Undo back to a file's bytes says so.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    awaitPublication,
    awaitShownPage,
    downloadedProject,
    openSourcePane,
    pdfCheck,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { caretAtOffset } from './story_fixture.mjs';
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
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${face}.ttf`),
              ),
          });

const first = (typed = '', noted = '') =>
    `\\paginate(text){\nAlpha words${typed}\n}\r\n-- end${noted}\n`;
const second = '\\paginate(text){\nBeta words\n}\n';
/** The browser's file picker, whose files stay on the page (`__files`): each is written at once, or
 * while `__slow`, once its `go` is called, with whether the disk fails. And the page's wire, which
 * loses the next answer to each command named in `__lose` after the engine gave it, keeps an answer
 * named in `__keep` until `__keep[kind]()`, and answers nothing more once `__cut` names it. */
const FIXTURE = `(()=>{
    window.confirm=()=>{window.__questions=(window.__questions??0)+1;return true};
    window.__files=[];window.__slow=false;window.__lose=[];window.__keep={};window.__cut=null;window.__sent=[];
    window.showSaveFilePicker=async({suggestedName})=>{
        const file={bytes:null,closed:false};
        window.__files.push(file);
        return{name:'Chosen '+suggestedName,createWritable:async()=>({
            write:async(bytes)=>{
                file.bytes=btoa(Array.from(bytes,(byte)=>String.fromCharCode(byte)).join(''));
                if(window.__slow)await new Promise((resolve,reject)=>{file.go=(fail)=>fail?reject(Error('Fixture write failure')):resolve()});
            },
            close:async()=>{file.closed=true},
        })};
    };
    const real=window.fetch;let off=false;
    window.fetch=async(at,...rest)=>{
        const asked=String(at?.url??at).split('?')[0].split('/').pop();
        const kind=asked==='command'?JSON.parse(rest[0].body).kind:asked;
        if(window.__cut===kind)off=true;
        if(off&&(asked==='command'||asked==='state'))throw new TypeError('Failed to fetch');
        const answer=await real(at,...rest);
        if(['export','mark'].includes(kind)){
            window.__sent.push(rest[0].body);
            if(window.__lose.includes(kind)){window.__lose.splice(window.__lose.indexOf(kind),1);throw new TypeError('Failed to fetch')}
            if(window.__keep[kind]===true)await new Promise((resolve)=>{window.__keep[kind]=resolve});
        }
        return answer;
    };
})()`;

const directory = temporaryDirectory('litryn-save-overlap-');
let stage = 'startup';
try {
    const files = {};
    for (const [name, source] of [
        ['First', first()],
        ['Second', second],
    ]) {
        files[name] = path.join(directory, `${name}.litryn`);
        await fs.writeFile(files[name], source);
    }
    await withEditorBrowser(browser, async (b) => {
        const text = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)}).textContent`);
        const state = () => b.evaluate('(async()=>(await fetch("state")).json())()');
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        /** Waits until `read` gives `expected`, and says what it gives where it never does. */
        const becomes = async (read, expected) => {
            await b
                .wait(async () => (await read()) === expected)
                .catch(async () => assert.equal(await read(), expected, stage));
        };
        const notice = () => text(hook('status.notice'));
        const standing = () => text(hook('status.save-state'));
        const count = () => b.evaluate('window.__files.length');
        const written = async (n) =>
            Buffer.from(await b.evaluate(`window.__files.at(${n}).bytes`), 'base64');
        /** Saves with the keyboard to a slow file, and waits until its bytes are on their way. */
        const saveSlowly = async () => {
            const before = await count();
            await b.evaluate('window.__slow=true');
            await b.key('s', ['Control']);
            await b.wait(() => b.evaluate(`!!window.__files[${before}]?.go`));
        };
        const finish = (fail = false) =>
            b.evaluate(`(window.__slow=false,window.__files.at(-1).go(${fail}))`);
        const open = async (name, expected) => {
            await b.files(hook('file.open-input'), [files[name]]);
            await becomes(source, expected);
            await awaitPublication(b);
        };
        const toPage = async () => {
            const point = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=1.2;p.y=1.1;const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y}})()`,
            );
            await b.click(point.x, point.y);
            await b.key('End');
        };
        const type = async (letters, expected) => {
            await b.type(letters);
            await becomes(source, expected);
        };
        const undoTo = async (expected, steps) => {
            for (let k = 0; k < steps && (await source()) !== expected; k++) {
                const before = await source();
                await b.key('z', ['Control']);
                await b.wait(async () => (await source()) !== before);
            }
            assert.equal(await source(), expected, stage);
        };
        /** Whether leaving the page would ask. */
        const asks = () =>
            b.evaluate(`!dispatchEvent(new Event('beforeunload',{cancelable:true}))`);

        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await awaitShownPage(b);
        await b.evaluate(FIXTURE);
        await open('First', first());

        stage = 'the page left while an untouched file is written';
        assert.equal(await asks(), false, 'Nothing is lost with an untouched file');
        await saveSlowly();
        assert.equal(await asks(), true, 'The file is not left half written');
        await finish();
        await becomes(notice, 'Saved.');
        assert.equal(await asks(), false);
        assert.equal((await written(-1)).toString(), first());

        stage = 'a slow file';
        await toPage();
        await type('!', first('!'));
        await saveSlowly();
        const running = await count();
        await b.key('s', ['Control']);
        await becomes(notice, 'A save is still running: wait for it to finish.');
        assert.equal(await count(), running, 'No second file is asked for');
        // A PDF asked for meanwhile is made, and is no save.
        await b.reveal(hook('export.open'));
        await b.clickElement(hook('export.open'));
        await b.clickElement(hook('export.pdf-proof'));
        await b.wait(pdfCheck(b.downloadDir));
        await b.clickElement(hook('export.close'));
        assert.equal((await state()).saved, false, 'Not saved before the file is closed');
        // Typed and undone meanwhile, the text is the file's again.
        await toPage();
        await type('x', first('!x'));
        await undoTo(first('!'), 1);
        await finish();
        await becomes(notice, 'Saved.');
        await becomes(standing, 'Saved');
        assert.equal((await written(-1)).toString(), first('!'));

        stage = 'a file that cannot be written';
        await type('a', first('!a'));
        await saveSlowly();
        await type('b', first('!ab'));
        await finish(true);
        await becomes(notice, 'The document was not saved.');
        await becomes(standing, 'Unsaved changes');
        // The last file written still holds the text before both letters.
        await undoTo(first('!'), 2);
        await becomes(standing, 'Saved');

        stage = 'answers lost on their way';
        await type('c', first('!c'));
        await b.evaluate(`(window.__sent=[],window.__lose=['export','mark'],true)`);
        await b.key('s', ['Control']);
        await becomes(notice, 'Saved.');
        await becomes(standing, 'Saved');
        const sent = await b.evaluate('window.__sent');
        assert.equal(sent.length, 4, 'Each command is asked again as it was');
        assert.equal(sent[0], sent[1]);
        assert.equal(sent[2], sent[3]);
        assert.equal((await written(-1)).toString(), first('!c'));

        stage = 'a project packed while Source is typed in';
        await openSourcePane(b);
        await b.evaluate('(window.__keep.export=true)');
        await b.reveal(hook('file.save-project'));
        await b.clickElement(hook('file.save-project'));
        await b.wait(() => b.evaluate(`typeof window.__keep.export==='function'`));
        const end = await b.evaluate(
            `document.querySelector('.cm-content').cmTile.root.view.state.doc.length`,
        );
        await caretAtOffset(b, end - 1);
        await b.type(' noted');
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('.cm-content').textContent.includes('-- end noted')`,
            ),
        );
        await b.evaluate('window.__keep.export()');
        await becomes(
            notice,
            'Downloaded, but without your latest changes: download again to include them.',
        );
        await becomes(source, first('!c', ' noted'));
        const { project } = await downloadedProject(b);
        assert.equal(
            Buffer.from(project.entries.get('source.litryn')).toString(),
            first('!c'),
            'The project holds the text as it was when it was asked for',
        );
        await becomes(standing, 'Unsaved changes');

        stage = 'another document before the file is closed';
        await awaitPublication(b);
        await saveSlowly();
        const questions = await b.evaluate('window.__questions??0');
        await open('Second', second);
        assert.equal(await b.evaluate('window.__questions'), questions + 1, 'Open asks');
        await finish();
        await becomes(notice, 'The file was written for the document open before this one.');
        assert.equal((await written(-1)).toString(), first('!c', ' noted'));
        const other = await state();
        assert.equal(other.name, 'Second.litryn', 'The name chosen for the first is not taken');
        assert.equal(other.saved, false);
        assert.equal(other.savedRevision, '0');
        assert.equal(await standing(), 'No changes');
        await b.key('s', ['Control']);
        await becomes(notice, 'Saved.');
        assert.equal((await written(-1)).toString(), second);
        await becomes(async () => (await state()).name, 'Chosen Second.litryn');

        stage = 'the connection lost before the file is marked';
        await toPage();
        await b.type('?');
        await becomes(source, second.replace('words', 'words?'));
        await b.evaluate(`(window.__cut='mark')`);
        await b.key('s', ['Control']);
        await becomes(
            notice,
            'The file was written, but the document could not be marked saved: save again.',
        );
        assert.equal((await written(-1)).toString(), second.replace('words', 'words?'));
        assert.equal(await standing(), 'Unsaved changes');
        assert.equal(await asks(), true);
        console.log(JSON.stringify({ browser: b.version, route, files: await count() }));
    });
} catch (error) {
    console.error(JSON.stringify({ stage, route }));
    throw error;
} finally {
    await app.close();
}
