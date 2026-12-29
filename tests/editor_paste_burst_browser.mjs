// An actual Ctrl+V starts the edit. Keep its reply from the editor until the page's continuation
// has taken the rest through the same bridge as the clipboard adapter. Every copy is different,
// each makes a paragraph and each is one Undo step. Editing continues on the last page and on an
// earlier page that still has to be made exact (EDITOR_APP "One keyboard owner").
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { awaitPublication, awaitShownPage, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { storySource } from './story_fixture.mjs';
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
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
              ),
          });
const file = path.join(temporaryDirectory('litryn-paste-burst-'), 'copies.litryn');
const copies = Array.from({ length: 330 }, (_, i) => `A${i}\nB${i}.`);
// The last copy spans several pages. An intervening page first made here cannot
// borrow exact paint from the preceding revision (PUBLISHING "Pending pages").
copies[copies.length - 1] = 'Across.\n'.repeat(240) + 'End.';
// The adapter has converted each line end to a paragraph separator by the time the
// continuation receives it (app/native_input.js, pastedText).
const queued = copies.slice(1).map((text) => text.replaceAll('\n', '\u2029'));
const written = (count, after = '') =>
    storySource('', 'Begin.' + copies.slice(0, count).join('').replaceAll('\n', '\n\n') + after);

// Runs in the editor window. The worker answers normally. Hold only the reply to this one
// command, leaving state reads alone so they can witness the source before the queue drains.
function holdFirst(frame) {
    const sink = frame.contentDocument.activeElement;
    sink.addEventListener(
        'paste',
        (event) => {
            window.firstPaste = {
                trusted: event.isTrusted && sink.id === 'litryn-input',
                text: event.clipboardData?.getData('text/plain'),
            };
        },
        { once: true },
    );
    const send = window.fetch;
    window.fetch = async (...args) => {
        if (String(args[0]) !== 'command' || JSON.parse(args[1].body).kind !== 'visual')
            return send(...args);
        window.fetch = send;
        const response = await send(...args);
        await new Promise((resolve) => (window.releasePaste = resolve));
        return response;
    };
}

let stage = 'Open a single paragraph';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const source = (s) => Buffer.from(s.source, 'base64').toString();
        const notice = () =>
            b.evaluate(`document.querySelector(${jsHook('status.notice')}).textContent`);
        const reads = async (cursor, text) => {
            await b.wait(async () => (await state()).cursor === cursor);
            await awaitPublication(b);
            assert.equal(source(await state()), text, stage);
        };
        // A click in the page, scrolled into view. Its position uses the paper alone, so it
        // works equally on a page that still shows none of its ink.
        const choose = async (page) => {
            const point = await b.evaluate(
                `(()=>{const f=${frame},p=f.contentDocument.querySelectorAll('svg.page')[${page}];p.scrollIntoView({block:'start'});const r=f.getBoundingClientRect(),q=p.getBoundingClientRect();return{x:r.x+q.x+q.width*.24,y:r.y+q.y+q.height*.16}})()`,
            );
            await b.click(point.x, point.y);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const f=${frame},s=f.contentWindow.litrynPreview.selectionState();return s.nativeSelection?.collapsed&&s.focusPage===${page}&&f.contentDocument.hasFocus()})()`,
                ),
            );
            await awaitPublication(b);
        };
        const pages = () =>
            b.evaluate(
                `(()=>{const w=${frame}.contentWindow,s=w.litrynPreview.selectionState(),pages=[...w.document.querySelectorAll('#document > section[data-page]')];return {count:pages.length,focus:s.focusPage,pending:pages.findIndex(p=>p.hasAttribute('data-pending')),ink:!!pages[s.focusPage]?.querySelector('svg.page [data-glyphs]')&&!pages[s.focusPage].hasAttribute('data-pending')}})()`,
            );
        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await awaitShownPage(b);
        await fs.writeFile(file, written(0));
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => source(await state()) === written(0));
        await awaitPublication(b);
        const { cursor: start, revision } = await state();

        stage = 'A trusted paste reaches the editor';
        await b.evaluate(
            `(()=>{const e=document.createElement('button');e.id='paste-seed';e.style='position:fixed;top:0;left:0;z-index:99;width:40px;height:40px';e.onclick=()=>navigator.clipboard.writeText(${JSON.stringify(copies[0])}).then(()=>{window.seeded=true});document.body.append(e)})()`,
        );
        await b.clickElement('#paste-seed');
        await b.wait(() => b.evaluate('window.seeded===true'));
        await b.evaluate(
            `(()=>{document.querySelector('#paste-seed').remove();window.litrynCompletionHeld=true})()`,
        );
        await choose(0);
        await b.key('End', ['Control']);
        await b.evaluate(`(${holdFirst.toString()})(${frame})`);
        await b.key('v', ['Control']);
        await b.wait(() => b.evaluate('!!window.releasePaste'));
        try {
            assert.deepEqual(await b.evaluate('window.firstPaste'), {
                trusted: true,
                text: copies[0],
            });
            stage = 'The continuation takes every distinct paste behind the first';
            const accepted = await b.evaluate(
                `(()=>{const h=window.litrynEditorFrame,w=${frame}.contentWindow;let n=1;for(const text of ${JSON.stringify(queued)}){if(!h.continuing(w))break;h.pending(w,'paste',{text,source:''});if(!h.continuing(w))break;n++}return n})()`,
            );
            assert.equal(accepted, copies.length, await notice());
            const first = await state();
            assert.equal(first.cursor, start + 1);
            assert.equal(source(first), written(1));
        } finally {
            await b.evaluate('window.releasePaste()');
        }

        // Bound each wait by progress. A new publication at the same cursor cannot extend it.
        stage = 'Each paste is a separate step, in order';
        const end = start + copies.length;
        let at = start + 1;
        while (at < end) {
            let next;
            await b
                .wait(async () => (next = await state()).cursor !== at)
                .catch(async () =>
                    assert.fail(`Stopped after ${at - start} copies. ${await notice()}`),
                );
            assert(next.cursor > at && next.cursor <= end);
            at = next.cursor;
            assert.equal(source(next), written(at - start), stage);
        }
        // The entire suffix waited behind the first response. It must not need
        // a separate commit and layout for each input. A press still owns its Undo.
        const commits = BigInt((await state()).revision) - BigInt(revision);
        assert(commits > 1n && commits < 10n, 'committed the queue in ' + commits + ' turns');
        await awaitPublication(b);
        stage = 'The new end of the document takes the next key';
        const last = await pages();
        assert.equal(last.focus, last.count - 1);
        assert(last.ink);
        await b.type('Z');
        await reads(end + 1, written(copies.length, 'Z'));
        await b.key('z', ['Control']);
        await reads(end, written(copies.length));

        stage = 'A press on an earlier pending page reveals its text and places the caret';
        const earlier = await pages();
        const { pending } = earlier;
        assert(
            pending >= 0 && pending < last.focus,
            'an earlier page is still pending ' + JSON.stringify({ last, earlier }),
        );
        await choose(pending);
        assert((await pages()).ink);
        await b.type('Q');
        await b.wait(async () => (await state()).cursor === end + 1);
        await awaitPublication(b);
        const edited = source(await state());
        assert.equal(edited.replace('Q', ''), written(copies.length));
        assert(edited.indexOf('Q') < edited.indexOf('End.'));
        assert.equal((await pages()).focus, pending);
        await b.key('z', ['Control']);
        await reads(end, written(copies.length));

        stage = 'Undo takes back one block at a time';
        for (const n of [1, 2]) {
            await b.key('z', ['Control']);
            await reads(end - n, written(copies.length - n));
        }
        await b.evaluate('delete window.litrynCompletionHeld');
        console.log(
            `PASS ${copies.length} distinct queued pastes, two pages and exact Undo (${route})`,
        );
    });
} catch (error) {
    throw Error(`${stage}: ${error.message}`, { cause: error });
} finally {
    await app.close();
}
