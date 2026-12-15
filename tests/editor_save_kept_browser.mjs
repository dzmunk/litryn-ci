// Save without the engine (EDITOR_APP "Application and files"): the engine ends, answers nonsense
// or goes silent under an open document that has a byte order mark, NUL, bytes that are no text
// and mixed line endings. Save still writes the ordinary source file: every byte the person did
// not edit as it was, what Source took since, and no more; the letter typed on the page that the
// engine never took is named, and the document stays unsaved, and Problems keeps it to copy:
// marked not yet in the document while a silent engine may answer, gone once it does and the
// letter lands, kept once the engine is lost. Before that, with the engine well, the file holds
// the session's own bytes.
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
    openSourcePane,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { caretAtOffset } from './story_fixture.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const launch = () =>
    route === 'wasm'
        ? launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${face}.ttf`),
              ),
          });

const HEAD = Buffer.concat([
    Buffer.from([0xef, 0xbb, 0xbf]),
    Buffer.from('-- '),
    Buffer.from([0x00, 0xff, 0xc3]),
    Buffer.from(' odd\r\n-- \u6f22\ud83d\ude00\r'),
]);
const BEFORE = '\\paginate(text){\nAlpha words',
    AFTER = '\n}\r\n-- end\n';
/** The file with `typed` after its words and `noted` at its end. */
const file = (typed = '', noted = '') =>
    Buffer.concat([HEAD, Buffer.from(BEFORE + typed + AFTER + noted)]);

/** A page's requests for a command, answered as `answer` says. */
const answering = (answer) =>
    `(()=>{const real=window.fetch;window.fetch=(at,...rest)=>/(^|\\/)(command|exchange)$/.test(String(at?.url??at).split('?')[0])?(${answer})():real(at,...rest)})()`;
/** The page's requests for a command held until `__release`: then sent, or failed as a network
 * fails. */
const holding = `(()=>{const real=window.fetch,held=[];window.__release=(fail)=>{window.fetch=real;for(const go of held.splice(0))go(fail)};window.fetch=(at,...rest)=>/(^|\\/)(command|exchange)$/.test(String(at?.url??at).split('?')[0])?new Promise((resolve,reject)=>held.push((fail)=>fail?reject(new TypeError('Failed to fetch')):real(at,...rest).then(resolve,reject))):real(at,...rest)})()`;
/** Each way the engine is lost, and how long Save then takes to say so. */
const WAYS = {
    native: {
        killed: (app) =>
            new Promise((resolve) => {
                app.worker.child.once('exit', resolve);
                app.worker.child.kill('SIGKILL');
            }),
        'answering nonsense': (app) => {
            const held = app.worker,
                { request } = held;
            held.request = (...asked) => {
                const reply = request.apply(held, asked);
                held.receive(Buffer.from([0, 0, 0, 4, 1, 2, 3, 4]));
                return reply;
            };
        },
        'silent, then answering': (app) => app.worker.child.kill('SIGSTOP'),
        'silent, then lost': (app) => app.worker.child.kill('SIGSTOP'),
    },
    wasm: {
        // The page's own handle on the engine, taken as the page next asks it something.
        ended: async (app, b) => {
            await b.evaluate(
                `(()=>{const post=Worker.prototype.postMessage;Worker.prototype.postMessage=function(...said){Worker.prototype.postMessage=post;this.terminate();window.__ended=true;}})()`,
            );
            await b.evaluate('void fetch("state")');
            await b.wait(() => b.evaluate('window.__ended===true'));
        },
        'answering nonsense': (app, b) =>
            b.evaluate(
                answering(
                    `()=>Promise.resolve(new Response('{"status":',{headers:{'Content-Type':'application/json'}}))`,
                ),
            ),
        'silent, then answering': (app, b) => b.evaluate(holding),
        'silent, then lost': (app, b) => b.evaluate(holding),
    },
}[route];
/** After a Save with the engine silent: it answers at last, or it is lost. */
const THEN = {
    native: {
        'silent, then answering': (app) => app.worker.child.kill('SIGCONT'),
        'silent, then lost': (app) =>
            new Promise((resolve) => {
                app.worker.child.once('exit', resolve);
                app.worker.child.kill('SIGKILL');
            }),
    },
    wasm: {
        'silent, then answering': (app, b) => b.evaluate('window.__release(false)'),
        'silent, then lost': (app, b) => b.evaluate('window.__release(true)'),
    },
}[route];

const directory = temporaryDirectory('litryn-save-kept-');
let stage = 'startup';
try {
    const opened = path.join(directory, 'Kept.litryn');
    await fs.writeFile(opened, file());
    const failures = [];
    const rounds = [
        ...Object.entries(WAYS),
        ...Array.from({ length: 10 }, () => ['silent, then lost', WAYS['silent, then lost']]),
    ];
    for (const [round, [way, lose]] of rounds.entries()) {
        const app = await launch();
        try {
            await withEditorBrowser(browser, async (b) => {
                stage = `${way}: start`;
                const notice = () =>
                    b.evaluate(`document.querySelector(${jsHook('status.notice')}).textContent`);
                const state = () => b.evaluate('(async()=>(await fetch("state")).json())()');
                const source = async () => Buffer.from((await state()).source, 'base64');
                /** Saves with the keyboard, and gives the bytes the chosen file received. */
                const save = async () => {
                    await b.evaluate('window.__file=null');
                    await b.key('s', ['Control']);
                    // A silent engine is waited for longer than one wait lasts.
                    const closed = () => b.evaluate('!!window.__file?.closed');
                    for (let i = 0; i < 3 && !(await closed()); i++)
                        await b.wait(closed).catch(() => {});
                    if (!(await closed()))
                        assert.fail(
                            `${stage}: nothing was saved; said ${JSON.stringify(await notice())}, keyboard in ${await b.evaluate('document.activeElement?.className||document.activeElement?.tagName')}`,
                        );
                    return Buffer.from(await b.evaluate('window.__file.bytes'), 'base64');
                };
                const same = (bytes, expected) =>
                    assert.equal(bytes.toString('latin1'), expected.toString('latin1'), stage);
                await b.viewport(1440, 900);
                await b.navigate(app.url);
                await awaitEditorLoaded(b);
                await awaitShownPage(b);
                // Opening over the unsaved starter asks to discard it.
                await b.evaluate(
                    `(()=>{window.confirm=()=>true;window.showSaveFilePicker=async()=>({name:'Kept.litryn',createWritable:async()=>({write:async(bytes)=>{window.__file={bytes:btoa(Array.from(bytes,(byte)=>String.fromCharCode(byte)).join(''))}},close:async()=>{window.__file.closed=true}})})})()`,
                );
                await b.files(hook('file.open-input'), [opened]);
                await b.wait(async () => (await source()).equals(file()));
                await awaitPublication(b);

                stage = `${way}: the engine well`;
                const point = await b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=1.2;p.y=1.1;const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y}})()`,
                );
                await b.click(point.x, point.y);
                await b.key('End');
                await b.type('!');
                await b.wait(async () => (await source()).equals(file('!')));
                await awaitPublication(b);
                same(await save(), file('!'));
                await b.wait(async () => (await notice()) === 'Saved.');
                await b.wait(async () => (await state()).saved);

                stage = `${way}: a letter on the page`;
                await b.evaluate('globalThis.__trail = [["lose", performance.now() | 0]]');
                await lose(app, b);
                await b.type('Q');
                stage = `${way}: an edit in Source`;
                await openSourcePane(b);
                const end = await b.evaluate(
                    `document.querySelector('.cm-content').cmTile.root.view.state.doc.length`,
                );
                await caretAtOffset(b, end);
                await b.type('-- kept \u00e9');
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector('.cm-content').textContent.includes('-- kept \u00e9')`,
                    ),
                );
                stage = `${way}: Save`;
                await b.evaluate('globalThis.__trail.push(["save", performance.now() | 0])');
                same(await save(), file('!', '-- kept \u00e9'));
                await b
                    .wait(async () => (await notice()).startsWith('Saved from this page'))
                    .catch(async () => assert.fail(`${stage}: said ${await notice()}`));
                const said = await notice();
                assert.match(said, /still counts as not saved/, stage);
                assert.match(said, /Not in the file: \u201cQ\u201d/, stage);
                // What the file lacks stays in Problems, to copy: marked not yet in the document
                // while a silent engine may still answer it.
                const problems = () =>
                    b.evaluate(
                        `(()=>{const q=(h)=>document.querySelector(h);return{shown:!q(${jsHook('problems.unsent')}).hidden,text:q(${jsHook('problems.unsent-text')}).value,notYet:!q(${jsHook('problems.unsent-not-yet')}).hidden}})()`,
                    );
                const silent = way.startsWith('silent');
                // A worker ended from outside sends nothing more, as a silent one: the page cannot
                // tell them apart, and nothing it asked has failed.
                const unknown = silent || way === 'ended';
                const at = await problems();
                if (at.shown !== true || at.text !== 'Q' || at.notYet !== unknown) {
                    const trail = await b.evaluate('JSON.stringify(globalThis.__trail ?? null)');
                    const now = await b.evaluate('performance.now() | 0');
                    console.error('ROUND-FAILED', round, way, JSON.stringify(at), now, trail);
                    await new Promise((resolve) => setTimeout(resolve, 500));
                    console.error('LATER', JSON.stringify(await problems()), JSON.stringify(await notice()));
                    failures.push(round);
                    return;
                }
                if (round === 0 || round === 4) console.error('TRAIL-PASS', round, way, await b.evaluate('JSON.stringify(globalThis.__trail ?? null)'));
                // Again, at once: the file is not marked, and nothing is held by the first Save.
                same(await save(), file('!', '-- kept \u00e9'));
                if (!silent) return;
                // The engine answers at last: the letter lands and Problems lets it go. Or it is
                // lost: the letter stays there, kept as for an engine killed.
                stage = way;
                await THEN[way](app, b);
                const answers = way.endsWith('answering');
                await b
                    .wait(async () => {
                        const now = await problems();
                        return answers ? !now.shown : now.shown && !now.notYet;
                    })
                    .catch(async () =>
                        assert.fail(`${stage}: ${JSON.stringify(await problems())}`),
                    );
                if (answers)
                    await b.wait(async () => (await source()).equals(file('!Q', '-- kept \u00e9')));
                else
                    assert.deepEqual(
                        await problems(),
                        { shown: true, text: 'Q', notYet: false },
                        stage,
                    );
            });
        } finally {
            app.worker?.child.kill('SIGKILL');
            await app.close();
        }
        console.log(`PASS ${route} ${browser}: Save with the engine ${way}`);
    }
    console.error('ROUNDS-FAILED', JSON.stringify(failures));
    assert.deepEqual(failures, [], 'every round');
} catch (error) {
    console.error(`FAIL ${route} ${browser} at ${stage}`);
    throw error;
} finally {
    await fs.rm(directory, { recursive: true, force: true });
}
