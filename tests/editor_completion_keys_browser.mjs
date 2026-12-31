// Keys typed while the pages an edit left pending are completed (PUBLISHING "Pending pages"): the
// completion runs by itself once the session is quiet, so a person's next key may come at any point
// of it. Its reply is held here while text, Enter, Backspace and text over a selection are typed:
// the page keeps showing the same text, each key waits for the page the completion brings, and all
// land in order at the caret, none refused and nothing said. Commands take their turn among them:
// Strong, Undo, Cut, Ctrl+Backspace, Ctrl+Delete and Ctrl+A pressed between keys leave the bytes
// they leave when each is pressed once the one before it shows. What the person did since stands: a
// view scrolled away stays where it was put, and a caret taken away stays away.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    NEAR,
    awaitPublication,
    pause,
    stillScroll,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { documentSource, paragraph } from './editor_prose_fixtures.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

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
const source = documentSource(
    Array.from({ length: 160 }, (_, i) => `Paragraph ${i}. ${paragraph}`).join('\n\n'),
);
// The source with `text` in place of the first paragraph's first word.
const starting = (text) => source.replace('Paragraph 0.', `${text} 0.`);
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = jsHook('preview.frame');
        const preview = `document.querySelector(${frame})?.contentWindow?.litrynPreview`;
        const bytes = () => app.snapshot().projection;
        const notices = () => b.evaluate('window.__notices');
        const reads = async (expected, what) => {
            try {
                await b.wait(() => bytes() === starting(expected));
            } catch (error) {
                throw Error(
                    `${error.message}: ${what}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(bytes().slice(0, 160))}; notices ${JSON.stringify(await notices())}`,
                );
            }
        };
        const whole = () => b.wait(() => b.evaluate(`${preview}?.pendingNear(${NEAR})===false`));
        await b.viewport(1280, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!${preview}`));
        await awaitPublication(b);
        stage = 'open';
        const file = path.join(b.downloadDir, 'completion.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(() => bytes() === source);
        await awaitPublication(b);
        await whole();
        // The document's caret stands at its first text, with the keyboard.
        await b.wait(() =>
            b.evaluate(`${preview}.selectionState().nativeSelection?.collapsed===true`),
        );
        await pause(200);
        // A completion's reply (a render that states its `complete` pages) is held while
        // `__hold`; every notice shown is recorded.
        await b.evaluate(
            `(()=>{window.__held=0;window.__hold=false;window.__completions=0;const original=window.fetch.bind(window);window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='render'&&JSON.parse(args[1].body).complete!==undefined){window.__completions++;while(window.__hold){window.__held++;await new Promise(r=>setTimeout(r,20));}}return response;};const n=document.querySelector(${jsHook('status.notice')});window.__notices=[];new MutationObserver(()=>{if(n.textContent)window.__notices.push(n.textContent)}).observe(n,{childList:true,characterData:true,subtree:true});})()`,
        );
        // Runs `edit`, which leaves later pages pending, and waits until their completion is in
        // flight, its reply held.
        const completing = async (edit, expected) => {
            await b.evaluate('(window.__held=0,window.__hold=true)');
            await edit();
            await reads(expected, 'the edit landed');
            await b.wait(() => b.evaluate(`window.__held>0&&${preview}?.pendingNear(${NEAR})`));
        };
        const release = async (held, expected, what) => {
            assert.equal(bytes(), starting(held), `${stage}: nothing lands while it is held`);
            await b.evaluate('window.__hold=false');
            await reads(expected, what);
            await awaitPublication(b);
            await whole();
            assert.deepEqual(await notices(), [], `${stage}: no key refused, nothing said`);
        };

        stage = 'text, Backspace and Enter typed while pages complete';
        await b.type('N');
        await reads('NParagraph', 'the first key');
        await awaitPublication(b);
        await whole();

        stage = 'a view scrolled away while pages complete stays where it was put';
        await completing(() => b.key('Enter'), 'N\n\nParagraph');
        const scroll = () => b.evaluate(`document.querySelector(${frame}).contentWindow.scrollY`);
        const caretShown = () =>
            b.evaluate(
                `(()=>{const d=document.querySelector(${frame}).contentDocument,c=d.querySelector('[data-native-edit=caret]')?.getBoundingClientRect();return!!c&&c.bottom>0&&c.top<d.documentElement.clientHeight})()`,
            );
        assert(await caretShown(), `${stage}: the caret starts in view`);
        const at = await b.evaluate(
            `(()=>{const r=document.querySelector(${frame}).getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2}})()`,
        );
        await b.wheel(at.x, at.y, 3000);
        await b.wait(async () => !(await caretShown()));
        const put = await stillScroll(scroll);
        await release('N\n\nParagraph', 'N\n\nParagraph', 'no key');
        await pause(500);
        assert.equal(await scroll(), put, `${stage}: their completion moves nothing`);
        await b.key('z', [process.platform === 'darwin' ? 'Meta' : 'Control']);
        await reads('NParagraph', 'Undo');
        await awaitPublication(b);
        await whole();

        stage = 'text, Backspace and Enter typed while pages complete';
        await completing(() => b.key('Enter'), 'N\n\nParagraph');
        await b.type('ab');
        await b.key('Backspace');
        await b.key('Enter');
        await b.type('c');
        await release('N\n\nParagraph', 'N\n\na\n\ncParagraph', 'each key in order');

        stage = 'text typed over a selection made while pages complete';
        await completing(() => b.key('Enter'), 'N\n\na\n\nc\n\nParagraph');
        await b.key('ArrowRight', ['Shift']);
        await b.key('ArrowRight', ['Shift']);
        await b.type('Q');
        await release('N\n\na\n\nc\n\nParagraph', 'N\n\na\n\nc\n\nQragraph', 'the range replaced');

        // `steps` pressed one at a time, each once the one before it shows, then again all at once
        // while a completion is held: both leave the same bytes. Enter is pressed first, as often
        // as it takes to leave pages pending.
        const inOrder = async (name, steps) => {
            stage = name;
            const shows = async () => {
                await pause(150);
                await awaitPublication(b);
                await whole();
            };
            const before = bytes();
            const enter = async () => {
                const was = bytes();
                await b.key('Enter');
                try {
                    await b.wait(() => bytes() !== was);
                } catch (error) {
                    throw Error(
                        `${error.message}: Enter changes nothing at ${JSON.stringify(was.slice(0, 400))}: ${JSON.stringify(await b.evaluate(`${preview}?.selectionState()`))}; notices ${JSON.stringify(await notices())}`,
                    );
                }
            };
            await b.key('Home', ['Control']);
            await b.evaluate('(window.__completions=0)');
            let enters = 0;
            while (!(await b.evaluate('window.__completions'))) {
                assert.ok(enters < 40, `${stage}: an Enter leaves pages pending`);
                await enter();
                await shows();
                enters++;
            }
            const entered = bytes();
            for (const step of steps) {
                await step();
                await shows();
            }
            const expected = bytes();
            assert.notEqual(expected, entered, `${stage}: the steps change the text`);
            for (let i = 0; i < enters + 12 && bytes() !== before; ++i) {
                await b.key('z', ['Control']);
                await shows();
            }
            assert.equal(bytes(), before, `${stage}: undone`);
            await b.key('Home', ['Control']);
            await pause(50);
            for (let i = 1; i < enters; ++i) {
                await enter();
                await shows();
            }
            await b.evaluate('(window.__notices=[],window.__held=0,window.__hold=true)');
            await enter();
            try {
                await b.wait(() => b.evaluate(`window.__held>0&&${preview}?.pendingNear(${NEAR})`));
            } catch (error) {
                const seen = await b.evaluate(
                    `({held:window.__held,pending:${preview}?.pendingPages(),near:${preview}?.pendingNear(${NEAR}),selection:${preview}?.selectionState()})`,
                );
                throw Error(
                    `${error.message}: no completion held; entered ${bytes() === entered}, unchanged ${bytes() === before}: ${JSON.stringify(seen)}; notices ${JSON.stringify(await notices())}`,
                );
            }
            assert.equal(bytes(), entered, `${stage}: the same start`);
            for (const step of steps) await step();
            await pause(100);
            assert.equal(bytes(), entered, `${stage}: nothing lands while it is held`);
            await b.evaluate('window.__hold=false');
            try {
                await b.wait(() => bytes() === expected);
            } catch (error) {
                const at = [...expected].findIndex((c, i) => bytes()[i] !== c);
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected.slice(Math.max(0, at - 40), at + 80))}, have ${JSON.stringify(bytes().slice(Math.max(0, at - 40), at + 80))}; notices ${JSON.stringify(await notices())}`,
                );
            }
            await shows();
            const refused = (await notices()).filter((text) => text !== 'Cut to the clipboard.');
            assert.deepEqual(refused, [], `${stage}: nothing refused`);
        };
        const select = (count) => async () => {
            for (let i = 0; i < count; ++i) await b.key('ArrowRight', ['Shift']);
        };
        await inOrder('Strong over a selection, then text', [
            () => b.key('ArrowRight'),
            select(3),
            () => b.key('b', ['Control']),
            () => b.type('S'),
        ]);
        await inOrder('text, Undo, then text', [
            () => b.type('a'),
            () => b.key('z', ['Control']),
            () => b.type('b'),
        ]);
        await inOrder('Cut of a selection, then text', [
            select(2),
            () => b.key('x', ['Control']),
            () => b.type('x'),
        ]);
        await inOrder('words, deleted by word among them', [
            () => b.type('one two'),
            () => b.key('Backspace', ['Control']),
            () => b.type('six '),
            () => b.key('Delete', ['Control']),
            () => b.key('Backspace'),
            () => b.type('x'),
        ]);
        await inOrder('text, Ctrl+A, then text', [
            () => b.type('a'),
            () => b.key('a', ['Control']),
            () => b.type('z'),
        ]);

        // Document Settings takes the caret away, so that Properties shows the document: the page
        // the completion brings does not put it back.
        stage = 'Document Settings while pages complete';
        await b.files(hook('file.open-input'), [file]);
        await b.wait(() => bytes() === source);
        await awaitPublication(b);
        await whole();
        await b.wait(() =>
            b.evaluate(`${preview}.selectionState().nativeSelection?.collapsed===true`),
        );
        await b.evaluate('(window.__held=0,window.__hold=true)');
        for (let i = 0; i < 40; ++i) {
            const was = bytes();
            await b.key('Enter');
            await b.wait(() => bytes() !== was);
            await awaitPublication(b);
            if (await b.evaluate(`${preview}?.pendingNear(${NEAR})`)) break;
        }
        await b.wait(() => b.evaluate('window.__held>0'));
        await b.reveal(hook('file.document-settings'));
        await b.clickElement(hook('file.document-settings'));
        const settings = () =>
            b.evaluate(
                `document.querySelector(${jsHook('identity.author')}).getBoundingClientRect().width>0&&${preview}.selectionState().nativeSelection===null`,
            );
        await b.wait(settings);
        await b.evaluate('window.__hold=false');
        await whole();
        await pause(300);
        assert.ok(await settings(), `${stage}: Properties still shows the document, no caret back`);
        console.log(
            `PASS keys typed while pending pages complete (${browser}): text, Backspace, Enter and text over a selection waited for the page and landed in order, and Strong, Undo, Cut, deletion by word and Ctrl+A took their turn among them, none refused; a view scrolled away meanwhile stayed, and Document Settings kept its panel`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
