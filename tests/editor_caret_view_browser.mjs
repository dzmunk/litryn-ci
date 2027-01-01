// The view follows the caret the person moves, as Word's does (EDITOR_APP "The caret"): arrows
// past the bottom and the top of the view, Ctrl+End and Ctrl+Home, PageDown and PageUp, and
// typing and Enter at the view's bottom edge, with caret keys pressed while those edits land, each
// leave the caret inside the view, across pages; a wheel scroll and no key leaves the view where
// the wheel put it, and the next caret key brings the caret back into view. Undo and Redo of an
// edit pages away from the view put the caret where the change was and bring it into view. On the
// story's last line PageDown goes to its end and on its first PageUp to its start, Shift extending.
// A caret key's view comes also when the pages left pending are completed before the page draws.
// Inside the view is clear of the rulers over its edges, at 25% too, where two lines are not as deep.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    NEAR,
    chooseValue,
    pause,
    stillScroll,
    withEditorBrowser,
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
// Ninety one-line paragraphs over several pages.
const paragraphs = Array.from({ length: 90 }, (_, i) => `Paragraph ${i + 1} holds a line.`);
const source = String.raw`\document(width: 6in, height: 4in, margin: 0.5in, font-size: 14pt, hyphenate: false)
\paginate(story){${paragraphs.join('\n\n')}}
`;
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
        // The page window's scroll and height, how deep the rulers cover its top (`clear`), the
        // caret's stop, its place in the text (`at`, and `place` with its page and side: the same in
        // any publication of it, where a stop's number is not), and the caret line's top and bottom
        // in the window.
        const view = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,s=w.litrynPreview.selectionState().nativeSelection,c=f.contentDocument.querySelector('[data-native-edit=caret]')?.getBoundingClientRect();return{scroll:w.scrollY,clear:parseFloat(w.document.documentElement.style.scrollPaddingTop)||0,height:w.document.documentElement.clientHeight,end:w.document.documentElement.scrollHeight-w.document.documentElement.clientHeight,focus:s?.focus??null,at:(([,f]=[])=>f?f.target+':'+f.logical:null)(w.litrynPreview.selectionState().places??[]),place:(([,f]=[])=>f?[f.target,f.page,f.logical,f.after].join(':'):null)(w.litrynPreview.selectionState().places??[]),collapsed:s?.collapsed??null,top:c?c.top:null,bottom:c?c.bottom:null}})()`,
            );
        const inside = (v) =>
            v.top !== null && v.top >= v.clear - 0.5 && v.bottom <= v.height + 0.5;
        // After a key: the caret stands at another place in the text than `before`, inside the view.
        // Its stop's number alone is no move: pages made exact since number the stops apart.
        const followed = async (before, what) => {
            let v = null;
            try {
                await b.wait(async () => {
                    v = await view();
                    return v.place !== null && v.place !== before.place && inside(v);
                });
            } catch {
                assert.fail(
                    `${stage}: ${what}: the caret moved inside the view: ${JSON.stringify(v)}`,
                );
            }
            return v;
        };
        const key = async (name, modifiers = [], what = name) => {
            const before = await view();
            await b.key(name, modifiers);
            return followed(before, what);
        };
        // The page's inked glyphs inside the view, top to bottom, at their screen points.
        const visible = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,r=f.getBoundingClientRect(),h=w.document.documentElement.clientHeight,svgs=w.document.querySelectorAll('svg.page');return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.ink).map(g=>{const q=new w.DOMPoint((g.ink[0]+g.ink[2])/2,(g.ink[1]+g.ink[3])/2).matrixTransform(svgs[g.page].getScreenCTM());return{x:r.x+q.x,y:r.y+q.y,inner:q.y}}).filter(p=>p.inner>20&&p.inner<h-20).sort((a,b)=>a.inner-b.inner||a.x-b.x)})()`,
            );

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(`!!${frame}?.contentWindow?.litrynPreview`);
            } catch {
                return false;
            }
        });
        await ready();
        const file = path.join(b.downloadDir, 'caret-view.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await bytes()) === source);
        await ready();
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';
        const top = (await view()).height;
        assert((await view()).end > 2 * top, 'the pages are taller than two views');

        stage = 'a click at the first line';
        const [first] = await visible();
        await b.click(first.x, first.y);
        await b.wait(async () => (await view()).collapsed === true);
        const start = await view();

        stage = 'ArrowDown past the bottom of the view';
        let v = start;
        for (let i = 0; i < 45; ++i) v = await key('ArrowDown', [], `ArrowDown ${i + 1}`);
        assert(v.scroll > start.scroll + v.height / 2, `${stage}: the view scrolled down`);

        stage = 'ArrowUp past the top of the view';
        const low = v;
        for (let i = 0; i < 30; ++i) v = await key('ArrowUp', [], `ArrowUp ${i + 1}`);
        assert(v.scroll < low.scroll, `${stage}: the view scrolled up`);

        stage = 'Ctrl+End then Ctrl+Home';
        v = await key('End', [ctrl], 'Ctrl+End');
        assert(
            v.scroll >= v.end - v.height,
            `${stage}: Ctrl+End shows the story's end: ${JSON.stringify(v)}`,
        );
        v = await key('Home', [ctrl], 'Ctrl+Home');
        assert(
            Math.abs(v.top + v.scroll - start.top - start.scroll) < 1,
            `${stage}: Ctrl+Home goes to the story's first line`,
        );
        // The least scroll that shows the first line with its margin: within a view of the start.
        assert(v.scroll < start.scroll + v.height / 2, `${stage}: the view is back at the start`);

        stage = 'PageDown and PageUp';
        const before = await view();
        v = await key('PageDown', [], 'PageDown');
        const moved = v.top + v.scroll - (before.top + before.scroll);
        assert(
            moved > before.height / 2 && moved <= before.height + 1,
            `${stage}: PageDown moves the caret about a view: ${moved} of ${before.height}`,
        );
        assert(v.scroll > before.scroll + before.height / 2, `${stage}: the view goes with it`);
        v = await key('PageDown', ['Shift'], 'Shift+PageDown');
        assert.equal(v.collapsed, false, `${stage}: Shift+PageDown extends the selection`);
        v = await key('PageUp', [], 'PageUp');
        assert.equal(v.collapsed, true);

        stage = 'PageDown on the last line and PageUp on the first';
        // On the story's last line PageDown goes to its end, on its first line PageUp to its
        // start, Shift extending the selection there.
        const storyEnd = await key('End', [ctrl], 'Ctrl+End');
        await key('Home', [], 'Home on the last line');
        v = await key('PageDown', [], 'PageDown on the last line');
        assert.equal(v.at, storyEnd.at, `${stage}: PageDown goes to the story's end`);
        await key('Home', [], 'Home on the last line');
        v = await key('PageDown', ['Shift'], 'Shift+PageDown on the last line');
        assert(
            v.collapsed === false && v.at === storyEnd.at,
            `${stage}: Shift+PageDown selects to the story's end`,
        );
        const storyStart = await key('Home', [ctrl], 'Ctrl+Home');
        await key('End', [], 'End on the first line');
        v = await key('PageUp', [], 'PageUp on the first line');
        assert.equal(v.at, storyStart.at, `${stage}: PageUp goes to the story's start`);
        await key('End', [], 'End on the first line');
        v = await key('PageUp', ['Shift'], 'Shift+PageUp on the first line');
        assert(
            v.collapsed === false && v.at === storyStart.at,
            `${stage}: Shift+PageUp selects to the story's start`,
        );

        stage = 'a wheel scroll and no key';
        const wheelAt = await b.evaluate(
            `(()=>{const r=${frame}.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2}})()`,
        );
        const scrollAway = async (delta = 1500) => {
            const from = (await view()).scroll;
            await b.wheel(wheelAt.x, wheelAt.y, delta);
            return stillScroll(
                async () => (await view()).scroll,
                (now) => (now - from) * Math.sign(delta) > 500,
            );
        };
        const settled = await scrollAway();
        await pause(1500);
        v = await view();
        assert.equal(v.scroll, settled, `${stage}: the view stays where the wheel put it`);
        assert(!inside(v), `${stage}: the caret is out of the view`);
        v = await key('ArrowRight', [], 'ArrowRight after the wheel');

        stage = 'typing and Enter at the bottom of the view';
        const lines = await visible();
        const bottom = lines.at(-1);
        await b.click(bottom.x, bottom.y);
        await b.wait(async () => (await view()).collapsed === true);
        await b.key('End');
        for (let i = 0; i < 4; ++i) {
            const typed = await bytes();
            await b.key('Enter');
            await b.type('New');
            // Caret keys pressed while the edit lands are carried, and the view follows them.
            await b.key('ArrowDown');
            await b.key('ArrowUp');
            await b.wait(async () => (await bytes()) !== typed);
            await ready();
            try {
                await b.wait(async () => inside((v = await view())));
            } catch {
                assert.fail(
                    `${stage}: Enter ${i + 1}: the caret is inside the view: ${JSON.stringify(v)}`,
                );
            }
        }
        assert((await bytes()).includes('New'), `${stage}: the typing landed`);

        // Undo and Redo pages away from the view: the selection or caret stands where it was before
        // or after the change (EDITING "Undo and Redo") and the view goes there.
        stage = 'Undo and Redo of an edit pages away';
        const origin = await key('Home', [ctrl], 'Ctrl+Home');
        const word = await key('ArrowRight', [ctrl, 'Shift'], 'Ctrl+Shift+Right');
        assert.equal(word.collapsed, false, `${stage}: a word is selected`);
        const unchanged = await bytes();
        await b.type('Z');
        await b.wait(async () => (await bytes()) !== unchanged);
        await ready();
        const changed = await bytes();
        const awayFrom = async () => {
            for (let i = 0; i < 40; ++i) {
                const now = await view();
                if (now.scroll >= now.end - 1) return now;
                await b.wheel(wheelAt.x, wheelAt.y, 2000);
                await b.wait(async () => (await view()).scroll > now.scroll).catch(() => {});
            }
            return view();
        };
        // Where the change was, inside the view.
        const there = async (what, collapsed) => {
            let at = null;
            try {
                await b.wait(async () => {
                    at = await view();
                    return (
                        at.collapsed === collapsed &&
                        inside(at) &&
                        Math.abs(at.top + at.scroll - (origin.top + origin.scroll)) < 1
                    );
                });
            } catch {
                assert.fail(`${stage}: ${what}: ${JSON.stringify({ origin, at })}`);
            }
        };
        let far = await awayFrom();
        assert(!inside(far), `${stage}: the change is out of the view`);
        await b.key('z', [ctrl]);
        await b.wait(async () => (await bytes()) === unchanged);
        await ready();
        await there('Undo selects the word the typing replaced again, in view', false);
        far = await awayFrom();
        assert(!inside(far), `${stage}: the change is out of the view again`);
        await b.key('y', [ctrl]);
        await b.wait(async () => (await bytes()) === changed);
        await ready();
        await there('Redo puts the caret after the typing, in view', true);
        console.log(`PASS ${stage}`);

        // An edit's reply held past what the person does next: the caret's page lands late.
        await b.evaluate(
            `(()=>{window.__late=0;window.__latch=false;const original=window.fetch.bind(window);window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='command')while(window.__latch){window.__late++;await new Promise(r=>setTimeout(r,20));}return response;};})()`,
        );
        const late = async (act, meanwhile) => {
            const was = await bytes();
            await b.evaluate('(window.__late=0,window.__latch=true)');
            await act();
            await b.wait(() => b.evaluate('window.__late>0'));
            const kept = await meanwhile?.();
            await b.evaluate('window.__latch=false');
            await b.wait(async () => (await bytes()) !== was);
            await ready();
            return kept;
        };
        stage = 'typed, then scrolled away, before the page with the caret lands';
        await key('Home', [ctrl], 'Ctrl+Home');
        let put = await late(() => b.type('Y'), scrollAway);
        await pause(500);
        assert.equal((await view()).scroll, put, `${stage}: the view stays where it was put`);
        stage = 'typed again: the view comes back to the caret once its page lands';
        await late(() => b.type('X'));
        await b.wait(async () => inside(await view()));
        stage = 'Undo with the change out of view, its page late and nothing scrolled';
        await scrollAway();
        assert(!inside(await view()), `${stage}: the change is out of the view`);
        await late(() => b.key('z', [ctrl]));
        await b.wait(async () => inside(await view()));
        stage = 'Undo, then scrolled away, before its page lands';
        put = await late(() => b.key('z', [ctrl]), scrollAway);
        await pause(500);
        assert.equal((await view()).scroll, put, `${stage}: the view stays where it was put`);
        stage = 'a paste, its page late and nothing scrolled';
        await key('ArrowRight', [ctrl, 'Shift'], 'Ctrl+Shift+Right');
        await b.key('c', [ctrl]);
        await pause(500);
        await key('End', [ctrl], 'Ctrl+End');
        await scrollAway(-1500);
        assert(!inside(await view()), `${stage}: the caret is out of the view`);
        const unpasted = (await bytes()).length;
        await late(() => b.key('v', [ctrl]));
        assert((await bytes()).length > unpasted + 1, `${stage}: the word landed`);
        await b.wait(async () => inside(await view()));
        stage = 'typed, a caret key carried past the view, its page late and nothing scrolled';
        await key('Home', [ctrl], 'Ctrl+Home');
        await late(async () => {
            await b.type('W');
            await b.key('End', [ctrl]);
        });
        await b.wait(async () => {
            const now = await view();
            return inside(now) && now.scroll >= now.end - now.height;
        });
        stage = 'typed, scrolled away, then a press in the shell, before its page lands';
        await key('Home', [ctrl], 'Ctrl+Home');
        put = await late(
            () => b.type('V'),
            async () => {
                const kept = await scrollAway();
                const [x, y] = await b.evaluate(
                    `(()=>{const r=document.querySelector(${jsHook('properties.title')}).getBoundingClientRect();return[r.x+r.width/2,r.y+r.height/2]})()`,
                );
                await b.click(x, y);
                return kept;
            },
        );
        await pause(500);
        assert.equal((await view()).scroll, put, `${stage}: the view stays where it was put`);
        // The keyboard on the page with its caret at a line in view, wherever the stage before left
        // them: a press in the shell may have taken the keyboard, an edit the view.
        // Every page the view holds is exact: a press on one still pending waits for it.
        const viewExact = () =>
            b.wait(() =>
                b.evaluate(
                    `(()=>{const w=${frame}.contentWindow;return !w.litrynPreview.pendingAmong(...w.litrynViewport())})()`,
                ),
            );
        const toPage = async () => {
            await b.evaluate(`${frame}.contentWindow.scrollTo(0,0)`);
            await stillScroll(async () => (await view()).scroll);
            await viewExact();
            const { x, y } = (await visible()).at(-1);
            await b.click(x, y);
            await b.wait(async () => {
                const now = await view();
                return now.collapsed === true && inside(now);
            });
        };
        // Each of these stands alone, its caret at the text's start: one that fails is told with
        // the others at the end.
        const failed = [];
        const check = async (name, run) => {
            stage = name;
            try {
                await toPage();
                await key('Home', [ctrl], 'Ctrl+Home');
                await run();
                console.log(`PASS ${name}`);
            } catch (error) {
                console.error(`FAIL ${name}: ${error.message}`);
                failed.push(name);
                await b.evaluate('window.__latch=false');
                await ready();
            }
        };
        const press = async (control) => {
            const was = await bytes();
            await b.reveal(control);
            await b.clickElement(control);
            await b.wait(async () => (await bytes()) !== was);
            await ready();
        };
        const stays = async (at) => {
            await pause(500);
            assert.equal((await view()).scroll, at, 'the view stays where it was put');
        };
        const follows = async () => {
            try {
                await b.wait(async () => inside(await view()));
            } catch {
                assert.fail(`the view comes to the caret: ${JSON.stringify(await view())}`);
            }
        };
        const selectWord = () => key('ArrowRight', [ctrl, 'Shift'], 'Ctrl+Shift+Right');
        // A look changed two ways: a key on the page asks for the caret, a toolbar or menu does not.
        await check('Strong from the toolbar over a selection scrolled out of view', async () => {
            await selectWord();
            const at = await scrollAway();
            await press(hook('format.strong'));
            await stays(at);
        });
        await check('Heading 1 from the menu on a paragraph scrolled out of view', async () => {
            await key('ArrowRight');
            const at = await scrollAway();
            await press(hook('insert.heading-1'));
            await stays(at);
        });
        await check('Emphasis by its key over a selection scrolled out of view', async () => {
            await selectWord();
            await scrollAway();
            await late(() => b.key('i', [ctrl]));
            await follows();
        });
        // What changes content at the caret asks from anywhere.
        await check('Undo from its button with the change out of view', async () => {
            await late(() => b.type('U'));
            await scrollAway();
            await press(hook('edit.undo'));
            await follows();
        });
        await check('an insert from the menu with the caret out of view', async () => {
            await key('ArrowRight');
            await scrollAway();
            await press(hook('menu.tab'));
            await follows();
        });
        await check(
            'an insert from the menu, then scrolled away, before its page lands',
            async () => {
                await key('ArrowRight');
                const at = await late(async () => {
                    await b.reveal(hook('menu.tab'));
                    await b.clickElement(hook('menu.tab'));
                }, scrollAway);
                await stays(at);
            },
        );
        await check(
            'typed with the caret out of view, then a zoom, before its page lands',
            async () => {
                const width = () =>
                    b.evaluate(
                        `${frame}.contentDocument.querySelector('svg.page').getBoundingClientRect().width`,
                    );
                await scrollAway();
                await late(
                    () => b.type('U'),
                    async () => {
                        const was = await width();
                        await b.reveal(hook('menu.zoom-in'));
                        await b.clickElement(hook('menu.zoom-in'));
                        await b.wait(async () => (await width()) !== was);
                    },
                );
                await pause(500);
                assert(!inside(await view()), 'the caret stays out of the view');
            },
        );
        await check('Add Page shows the new page', async () => {
            await press(hook('page-menu.add'));
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const w=${frame}.contentWindow,r=[...w.document.querySelectorAll('svg.page')].at(-1).getBoundingClientRect();return r.top<w.innerHeight&&r.bottom>0})()`,
                ),
            );
        });
        await check('ArrowUp past the top of the view at 25%, clear of the ruler', async () => {
            await chooseValue(b, hook('view.zoom'), '0.25');
            await b.evaluate(`${frame}.contentWindow.scrollTo(0,1e6)`);
            await stillScroll(async () => (await view()).scroll);
            await viewExact();
            const [{ x, y }] = await visible();
            await b.click(x, y);
            await b.wait(async () => inside(await view()));
            const from = await view();
            assert(from.clear > 0, 'a ruler lies over the top of the view');
            let now = from;
            for (let i = 0; i < 8; ++i) now = await key('ArrowUp', [], `ArrowUp ${i + 1}`);
            assert(now.scroll < from.scroll, 'the view scrolled up');
        });
        assert.deepEqual(failed, [], 'every way of asking for the caret does as it should');
        console.log(
            'PASS a late page brings the view to the caret once for what was done, unless the person scrolled since',
        );

        // Where a group turns a frame, the caret is drawn once the frames' positions are read, a
        // moment after the page Undo brought: their answer is held while the person scrolls on.
        stage = 'the view scrolled away before the caret is drawn stays where it was put';
        const turned = `${source}\\story(aside, through: [note]){Turned words.}
\\page(last){\\group(x: 1in, y: 1in, rotation: -12deg){\\frame(note, x: 0in, y: 0in, width: 3in, height: 1in)}}
`;
        await fs.writeFile(file, turned);
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await bytes()) === turned);
        await ready();
        await b.wait(async () => (await view()).top !== null);
        await toPage();
        await b.type('Z');
        await b.wait(async () => (await bytes()) !== turned);
        await ready();
        await b.wait(async () => (await view()).top !== null);
        // The turned frame's page shown, as Undo's publication keeps it: with it still pending
        // (PUBLISHING "Pending pages") nothing on the page waits for the frames' positions.
        await b.wait(() =>
            b.evaluate(`!${frame}.contentWindow.litrynPreview.pendingNear(${NEAR})`),
        );
        await b.evaluate(
            `(()=>{window.__held=0;window.__hold=true;const original=window.fetch.bind(window);window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='publishing-state')while(window.__hold){window.__held++;await new Promise(r=>setTimeout(r,20));}return response;};})()`,
        );
        await b.key('z', [ctrl]);
        await b.wait(async () => (await bytes()) === turned);
        await b.wait(() => b.evaluate('window.__held>0'));
        await ready();
        assert.equal((await view()).top, null, `${stage}: the caret is not drawn yet`);
        put = await scrollAway();
        await b.evaluate('window.__hold=false');
        await b.wait(async () => (await view()).top !== null);
        await pause(500);
        assert.equal((await view()).scroll, put, `${stage}: drawing the caret moves nothing`);
        console.log(`PASS ${stage}`);

        // A scroll is heard at the next frame; one made since the person last acted has left the
        // caret already, so a caret drawn in the same frame does not bring the view back.
        stage = 'a scroll leaves the caret from when it moves the view';
        await b.evaluate(`${frame}.contentWindow.litrynView.act()`);
        await pause(200);
        assert.deepEqual(
            await b.evaluate(
                `(()=>{const w=${frame}.contentWindow,before=w.litrynView.left();w.scrollBy(0,w.scrollY>40?-40:40);return [before,w.litrynView.left()]})()`,
            ),
            [false, true],
            stage,
        );
        console.log(`PASS ${stage}`);

        // The publication that takes the page's place before the page's next frame brings the view
        // to the caret the key moved.
        stage = 'a caret key, the pending pages completed before the page draws';
        const shown = () =>
            b.evaluate(
                `(()=>{const p=${frame}.contentWindow.litrynPreview;return{publication:p.identity.publication,pending:!!p.pendingPages()}})()`,
            );
        await b.evaluate('window.litrynCompletionHeld=true');
        try {
            await fs.writeFile(file, source);
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await bytes()) === source);
            await ready();
            await b.wait(async () => (await view()).place !== null);
            const end = await key('End', [ctrl], 'Ctrl+End');
            const held = await shown();
            assert(held.pending, `${stage}: pages are left pending`);
            // The page's callbacks wait for `__draw`.
            await b.evaluate(
                `(()=>{const w=${frame}.contentWindow,next=w.requestAnimationFrame.bind(w),waiting=[];w.requestAnimationFrame=(f)=>-waiting.push(f);w.__draw=()=>{w.requestAnimationFrame=next;waiting.forEach((f)=>next(f));};})()`,
            );
            await b.key('Home', [ctrl]);
            await b.wait(async () => (await view()).place !== end.place);
            await b.evaluate('delete window.litrynCompletionHeld');
            await b.wait(async () => (await shown()).publication !== held.publication);
            assert(!inside(await view()), `${stage}: nothing has moved the view yet`);
            await b.evaluate(`${frame}.contentWindow.__draw()`);
            await followed(end, 'Ctrl+Home');
        } finally {
            await b.evaluate('delete window.litrynCompletionHeld');
        }
        console.log(`PASS ${stage}`);
        console.log(
            `PASS the view follows the caret moved by arrows, Ctrl+End and Ctrl+Home, PageDown and PageUp, typing and Enter, Undo and Redo, and stays after a wheel scroll (${route}, ${browser})`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
