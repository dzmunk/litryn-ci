// Moving objects by the pointer (EDITOR_APP "Objects in text", "Objects stay on their page"),
// through real input only. A rectangle standing free in the paginate's text, dragged at once after
// the page is drawn anew, its objects still being read, moves and is chosen. Dragged to the page's
// foot, its call goes to the start of the last line, after another object's, and the object chosen
// is the one moved, by the place the session says it wrote it. One whose `x` is a shared value,
// which a drag never replaces, is refused and goes back: its paint, its box and its outline stand
// where they stood. A rectangle on a page dragged onto the next page is drawn there in outline
// while the pointer is over it, and the release moves its call into that page's body, where the
// outline stood, still chosen, one Undo step, also where it was held at its own page's foot over
// that page's top, the pointer there; a text frame dragged there stops at its own page's foot and
// the canvas says why. A press on a page drawn anew whose objects are still being read waits for
// them: on a frame it chooses the frame, a drag, released before they are read or after, moves what
// it pressed, and in the text it places the caret, where what is typed at once lands. A press on
// what a group holds chooses the group, though the objects in text are read again while Layers
// loads, and a drag moves it whole; a double click goes inside, also when the handles are drawn
// again between its two presses, where a drag moves what was pressed alone, Escape chooses the
// group again, and a choice outside it comes back out. A right click on what it holds opens the
// group's menu, whose Bring to Front stacks it whole, and Delete removes it whole. A picture placed
// with Image beside the paginate's first line is written free in its text before that line, as a
// shape drawn there is, and chosen. A click on a rectangle or a group with Properties closed opens
// it once the pointer is up, the page still under it until then, and moves nothing. Every step
// checks the exact source bytes; a length a drag moves keeps the unit its call writes it in.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { holdReads, queriesQuiet, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const gradient = path.resolve('examples/resources/gradient.png');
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
const inText = '\\rectangle(anchor: free, x: 1in, y: 0.2in, width: 0.5in, height: 0.5in)';
const inShared = '\\rectangle(anchor: free, x: shift, y: 0.2in, width: 0.25in, height: 0.25in)';
const square = '\\rectangle(x: 1in, y: 1in, width: 1in, height: 1in)';
const note = '\\frame(note, x: 1in, y: 3in, width: 1in, height: 0.5in)';
const dot = '\\ellipse(x: 1in, y: 1in, width: 0.5in, height: 0.5in)';
const block = '\\rectangle(x: 1in, y: 1in, width: 0.5in, height: 0.5in)';
const ring = '\\ellipse(x: 2in, y: 1in, width: 0.5in, height: 0.5in)';
const rule = '\\line(x: 1in, y: 3in, to: (x: 1in, y: 0in))';
const grouped = `\\page(size: a6){\n  \\group{\n    ${block}\n    ${ring}\n  }\n  ${rule}\n}\n`;
// Its frame stands in a turned group: the page's own text has no places before the graph gives it.
const turned =
    '\\page(size: a6){\n  \\group(x: 2in, y: 1in, rotation: 90deg){\n    \\frame(aside, width: 1in, height: 1in)\n  }\n}\n';
const opened =
    `\\let(shift: 1in)\n\n\\paginate(text, size: a6, margin: 12mm){Line 1\n\nLine 2 ${inText} two\n\nLine 3 ${inShared} three\n\nLine 4}\n\n` +
    `\\page(size: a6){\n  ${square}\n  ${note}\n}\n\\page(size: a6){\n  ${dot}\n}\n${grouped}${turned}` +
    `\\story(notes, through: note){A note}\n\n\\story(asides, through: aside){An aside}\n`;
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
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&!e.closest('[hidden]')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const title = () =>
            b.evaluate(
                `document.querySelector(${jsHook('properties.title')})?.textContent.trim() ?? ''`,
            );
        const said = () =>
            b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent`);
        // A point of page `n` (from 1), in inches from its corner, on screen once the page stands
        // still over two frames; the page scrolled to the middle first when `centre`.
        const point = async (x, y, n, centre = false) => {
            let at = null;
            await b.wait(async () => {
                at = await b.evaluate(
                    `new Promise((done)=>{const s=${frame}.contentDocument.querySelectorAll('svg.page')[${n - 1}];if(${centre})s.scrollIntoView({block:'center',inline:'center'});const m=()=>{const p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=${frame}.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y}};const frame=(next)=>{let ran=false;const go=()=>{if(!ran){ran=true;next()}};requestAnimationFrame(go);setTimeout(go,100)};const a=m();frame(()=>frame(()=>{const c=m();done(a.x===c.x&&a.y===c.y?c:null)}))})`,
                );
                return at !== null;
            });
            return at;
        };
        // The screen box of what `selector` names in the page frame, or null.
        const boxOf = (selector) =>
            b.evaluate(
                `(()=>{const f=${frame},e=f.contentDocument.querySelector(${JSON.stringify(selector)});if(!e)return null;const r=e.getBoundingClientRect(),o=f.getBoundingClientRect();return{x:o.x+r.x,y:o.y+r.y,width:r.width,height:r.height}})()`,
            );
        const middle = (box) => ({ x: box.x + box.width / 2, y: box.y + box.height / 2 });
        // Once the source is `expected`, the page shows it and nothing was refused.
        const landed = async (expected, refusal = '') => {
            await b
                .wait(async () => (await bytes()) === expected)
                .catch(async (error) => {
                    console.error(JSON.stringify({ source: await bytes(), said: await said() }));
                    throw error;
                });
            await ready();
            await queriesQuiet(b);
            assert.equal(await bytes(), expected, stage);
            assert.equal(
                await said(),
                refusal,
                `${stage}: ${refusal ? 'said why' : 'nothing refused'}`,
            );
        };
        // A length a drag moved, as it is written: every call here writes inches, so in inches, to
        // the nearest hundredth.
        const inches = (n) => `${+n.toFixed(2)}in`;
        // One Undo takes back the change alone: the source is `before`.
        const undoOnce = async (before) => {
            const at = (await state()).cursor;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).cursor === at - 1);
            await ready();
            assert.equal(await bytes(), before, `${stage}: one Undo takes back the change alone`);
        };
        // The page frame's edge, a few pixels in: `right` across or `bottom` down, on screen.
        const edge = (side) => b.evaluate(`${frame}.getBoundingClientRect().${side} - 4`);

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate('window.confirm=()=>true');
        await click(hook('view.workspace-design'));
        const file = path.join(b.downloadDir, 'object-moves.litryn');
        await fs.writeFile(file, opened);
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await bytes()) === opened);
        await ready();
        await queriesQuiet(b);
        await click(hook('tool.select'));
        await ready();

        stage = 'a free rectangle in text dragged at once after the page is drawn anew';
        // At 50%, chosen in the status bar's zoom, the page frame reaches well past the pages. The
        // page drawn at that size shows at once, its objects in text still being read.
        await b.evaluate(`document.querySelector(${jsHook('view.zoom')}).focus()`);
        await b.key('Home');
        for (let i = 0; i < 3; i++) await b.key('ArrowDown');
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('view.zoom')}).value==="0.5"`),
        );
        await ready();
        const free = '[data-publishing-free="text 0"] rect';
        let first = null;
        await b.wait(async () => (first = await boxOf(free)) !== null && first.width > 0);
        const start = middle(first);
        // Flicked past the page's right edge: along its own line it keeps its anchor, a quarter
        // inch of it on the page.
        await b.drag(start, { x: await edge('right'), y: start.y });
        await landed(opened.replace(inText, inText.replace('x: 1in', 'x: 3.41in')));
        assert.equal(await title(), 'Rectangle', `${stage}: it is chosen`);
        // The object chosen in text, as its outline names it, once that is the only one.
        const chosen = (key) =>
            b
                .wait(() =>
                    b.evaluate(
                        `(()=>{const o=[...${frame}.contentDocument.querySelectorAll('[data-chosen-in-text]')];return o.length===1&&o[0].dataset.chosenInText===${JSON.stringify(key)}})()`,
                    ),
                )
                .catch(async (error) => {
                    const all = await b.evaluate(
                        `[...${frame}.contentDocument.querySelectorAll('[data-chosen-in-text]')].map((o)=>o.dataset.chosenInText)`,
                    );
                    console.error(JSON.stringify({ chosen: all, wanted: key }));
                    throw error;
                });
        await chosen('text 0');
        await undoOnce(opened);

        stage = 'a free rectangle dragged to the foot of its page, past another object in text';
        await b.wait(async () => (first = await boxOf(free)) !== null && first.width > 0);
        const top = middle(first);
        // Let go between its page and the next, straight down: a quarter inch of it stays on its
        // page, the last line, which holds no object, the nearest. Its call goes on a line of its
        // own before that line, after the other rectangle's, so it is the story's second figure
        // there, its x and y from that line.
        const gap = await b.evaluate(
            `(()=>{const f=${frame},s=f.contentDocument.querySelectorAll('svg.page'),o=f.getBoundingClientRect();return o.y+(s[0].getBoundingClientRect().bottom+s[1].getBoundingClientRect().top)/2})()`,
        );
        await b.drag(top, { x: top.x, y: gap });
        await landed(
            opened
                .replace(` ${inText} two`, ' two')
                .replace('Line 4}', `${inText.replace('y: 0.2in', 'y: 4.25in')}\nLine 4}`),
        );
        assert.equal(await title(), 'Rectangle', `${stage}: it is chosen`);
        await chosen('text 1');
        await undoOnce(opened);

        stage = 'a move the session refuses goes back';
        const shared = '[data-publishing-free="text 1"] rect';
        const paint = 'svg.page g[data-object="text 1"]';
        await b.evaluate(
            `${frame}.contentDocument.querySelector(${JSON.stringify(shared)}).scrollIntoView({block:'center',inline:'center'})`,
        );
        await point(0, 0, 1);
        const handle = await boxOf(shared),
            painted = await boxOf(paint);
        const from = middle(handle);
        await b.drag(from, { x: from.x + 40, y: from.y + 30 });
        await b.wait(async () => (await said()) !== '');
        await ready();
        await queriesQuiet(b);
        assert.equal(await bytes(), opened, `${stage}: nothing written`);
        const near = (a, c, what) =>
            assert(
                a && Math.abs(a.x - c.x) < 0.5 && Math.abs(a.y - c.y) < 0.5,
                `${stage}: ${what} stands where it stood (${JSON.stringify([a, c])})`,
            );
        near(await boxOf(shared), handle, 'its box');
        near(await boxOf(paint), painted, 'its paint');
        near(await boxOf('[data-chosen-in-text="text 1"]'), handle, 'its outline');

        stage = 'a rectangle dragged onto the next page';
        const pressed = await point(1.5, 1.5, 2, true);
        await b.hold(pressed);
        const over = await point(1.5, 2.5, 3);
        await b.holdMove({ x: pressed.x, y: (pressed.y + over.y) / 2 });
        await b.holdMove(over);
        // Its outline drawn on that page, where the release puts it; its own taken away.
        const ghost = () =>
            b.evaluate(
                `(()=>{const s=${frame}.contentDocument.querySelectorAll('svg.page')[2],r=s.querySelector('[data-publishing-carried] rect');return r?{x:+r.getAttribute('x'),y:+r.getAttribute('y')}:null})()`,
            );
        let shown = null;
        await b.wait(async () => (shown = await ghost()) !== null);
        assert(
            Math.abs(shown.x - 1) < 0.05 && Math.abs(shown.y - 2) < 0.05,
            `${stage}: its outline stands where the pointer took it (${JSON.stringify(shown)})`,
        );
        await b.release(over);
        // Its call goes to the end of that page's body, at the place its outline showed.
        await landed(
            opened
                .replace(`  ${square}\n`, '')
                .replace(
                    `  ${dot}\n`,
                    `  ${dot}\n  \\rectangle(x: ${inches(shown.x)}, y: ${inches(shown.y)}, width: 1in, height: 1in)\n`,
                ),
        );
        assert.equal(await title(), 'Rectangle', `${stage}: it stays chosen`);
        assert.equal(await ghost(), null, `${stage}: the outline drawn there is gone`);
        await undoOnce(opened);

        stage = "a rectangle held at its page's foot goes onto the next page the pointer is over";
        // Taken past its page's foot into the gap, it is held there a quarter inch on its page and
        // stands over the next page's top, where the pointer goes on: that page is under the
        // pointer, as its box says, though the rectangle is drawn over it there.
        const lifted = await point(1.5, 1.5, 2, true);
        await b.hold(lifted);
        await b.holdMove(await point(1.5, 6.1, 2));
        const inside = await point(1.5, 0.1, 3);
        await b.holdMove(inside);
        await b.wait(async () => (shown = await ghost()) !== null);
        assert(
            Math.abs(shown.x - 1) < 0.05 && Math.abs(shown.y + 0.4) < 0.05,
            `${stage}: its outline stands on that page where the pointer took it (${JSON.stringify(shown)})`,
        );
        await b.release(inside);
        await landed(
            opened
                .replace(`  ${square}\n`, '')
                .replace(
                    `  ${dot}\n`,
                    `  ${dot}\n  \\rectangle(x: ${inches(shown.x)}, y: ${inches(shown.y)}, width: 1in, height: 1in)\n`,
                ),
        );
        assert.equal(await title(), 'Rectangle', `${stage}: it stays chosen`);
        await undoOnce(opened);

        stage = 'a text frame dragged onto the next page stays on its own';
        const framed = await point(1.5, 3.25, 2, true);
        await b.drag(framed, { x: framed.x, y: (await point(1.5, 1, 3)).y });
        // A6 is 148mm high: a quarter inch of it stays.
        await landed(
            opened.replace(note, note.replace('y: 3in', 'y: 5.58in')),
            'A text frame moves within its own page: it stays there.',
        );
        await undoOnce(opened);

        // The chosen handle on the page, by its key, and whether it is a group's.
        const handleChosen = () =>
            b.evaluate(
                `(()=>{const h=[...${frame}.contentDocument.querySelectorAll('[data-publishing-object][aria-pressed="true"]')];return h.length===1?{key:h[0].dataset.publishingObject,group:h[0].dataset.publishingGroup!==undefined}:null})()`,
            );
        // A move of the pointer by a whole number of pixels, and `inch` moved that far on the
        // pages, which stand at one scale.
        const scale = await b.evaluate(
            `${frame}.contentDocument.querySelector('svg.page').getScreenCTM().a`,
        );
        const plus = (inch, pixels) => inches(inch + pixels / scale);
        const whole = (at) => ({ x: Math.round(at.x), y: Math.round(at.y) });

        // The group's handle is drawn on its page.
        const fourth = `${frame}.contentDocument.querySelectorAll('svg.page')[3]`;
        const groupDrawn = () =>
            b.wait(() =>
                b.evaluate(
                    `[...${fourth}.querySelectorAll('[data-publishing-group]')].some((h)=>h.style.display!=='none')`,
                ),
            );

        stage = 'a group pressed as the objects in text are read again is the one chosen';
        // One of them is chosen, and the answer listing those of the page an arrow drew anew comes
        // at the press, while Layers, which chooses a group by its row, is still loading.
        await point(1, 0.5, 1, true);
        await b.wait(async () => (first = await boxOf(free)) !== null && first.width > 0);
        const freeAt = middle(first);
        await b.click(freeAt.x, freeAt.y);
        await chosen('text 0');
        await queriesQuiet(b);
        await b.evaluate(
            `(()=>{const send=window.fetch;let go;const pressed=new Promise((r)=>(go=r));window.litrynAnswers=0;window.litrynPressed=()=>{window.fetch=send;go()};window.fetch=async(...args)=>{const answer=await send(...args);if(String(args[0])==='text-objects'){window.litrynAnswers++;await pressed;}return answer;};})()`,
        );
        await b.key('ArrowRight');
        await b.wait(async () => (await bytes()) !== opened);
        await ready();
        await b.wait(() => b.evaluate('window.litrynAnswers>0'));
        const onGroup = whole(await point(1.25, 1.25, 4, true));
        await groupDrawn();
        await b.evaluate(
            `${frame}.contentWindow.addEventListener('pointerdown',window.litrynPressed,{capture:true,once:true})`,
        );
        await b.click(onGroup.x, onGroup.y);
        await b.wait(async () => (await title()) === 'Group');
        await queriesQuiet(b);
        assert.deepEqual([await title(), (await handleChosen())?.group], ['Group', true], stage);
        await undoOnce(opened);

        // A press on a page drawn anew while its objects are still read: whose it is, the handles
        // drawn after the reading say. `edit` changes the document with the reading held; then
        // `press` is made, told the source now and what lets the reading go, which it does at the
        // latest after the press.
        const unread = async (edit, press) => {
            await queriesQuiet(b);
            const before = await bytes(),
                reads = await holdReads(b, 'publishing-state');
            await edit();
            await b.wait(async () => (await bytes()) !== before);
            await ready();
            await b.wait(async () => (await reads.held()) > 0);
            const edited = await bytes();
            const go = async () => {
                await reads.release();
                await queriesQuiet(b);
            };
            await press(edited, go);
            await go();
            return edited;
        };
        const nudge = () => b.key('ArrowRight');
        const squareAt = async () => whole(await point(1.5, 1.5, 2, true));
        const chooseSquare = async () => {
            const at = await squareAt();
            await b.click(at.x, at.y);
            await b.wait(async () => (await title()) === 'Rectangle');
        };
        const notice = () =>
            b.evaluate(`document.querySelector(${jsHook('status.notice')}).textContent`);
        // The square dragged by 48 pixels each way, as the source then says.
        const dragged = (nudged) =>
            nudged.replace(/x: ([\d.]+)in, y: 1in, width: 1in, height: 1in/, (_, x) =>
                _.replace(`x: ${x}in, y: 1in`, `x: ${plus(+x, 48)}, y: ${plus(1, 48)}`),
            );

        stage = 'a press on a frame whose page is drawn anew, its objects still read, chooses it';
        await chooseSquare();
        let edited = await unread(nudge, async () => {
            const at = await point(1.2, 3.25, 2);
            await b.click(at.x, at.y);
        });
        await b.wait(async () => (await title()) === 'Text frame');
        assert.deepEqual([await bytes(), await said(), await notice()], [edited, '', ''], stage);
        await undoOnce(opened);

        stage = 'a drag made and released before its page’s objects are read moves what it pressed';
        await chooseSquare();
        edited = await unread(nudge, async () => {
            const at = await squareAt();
            await b.drag(at, { x: at.x + 48, y: at.y + 48 });
        });
        await landed(dragged(edited));
        assert.equal(await title(), 'Rectangle', `${stage}: it stays chosen`);
        await undoOnce(edited);
        await undoOnce(opened);

        stage = 'a drag begun before its page’s objects are read goes on after';
        await chooseSquare();
        edited = await unread(nudge, async (_, go) => {
            const at = await squareAt();
            await b.hold(at);
            await b.holdMove({ x: at.x + 10, y: at.y + 10 });
            await go();
            const to = { x: at.x + 48, y: at.y + 48 };
            await b.holdMove(to);
            await b.release(to);
        });
        await landed(dragged(edited));
        await undoOnce(edited);
        await undoOnce(opened);

        // In the text of the first line, after its third letter, and a letter typed at once.
        const pressText = async () => {
            const at = await point(0.7, 0.58, 1);
            await b.click(at.x, at.y);
            await b.type('Q');
        };
        const typed = async () => {
            await landed(edited.replace('{Line 1', '{LinQe 1'));
            assert.deepEqual([await title(), await notice()], ['Text', ''], stage);
            await undoOnce(edited);
            await undoOnce(opened);
        };

        stage =
            'a press in the text of such a page with Select places the caret, typing goes there';
        await point(1, 0.5, 1, true);
        await b.wait(async () => (first = await boxOf(free)) !== null && first.width > 0);
        const inLine = middle(first);
        await b.click(inLine.x, inLine.y);
        await chosen('text 0');
        edited = await unread(nudge, pressText);
        await typed();

        stage = 'a press in the text of such a page with the Text tool places the caret there too';
        await click(hook('tool.text'));
        await ready();
        await queriesQuiet(b);
        const lineEnd = await point(2, 0.58, 1);
        await b.click(lineEnd.x, lineEnd.y);
        await b.wait(async () => (await title()) === 'Text');
        edited = await unread(() => b.type('x'), pressText);
        await typed();
        await click(hook('tool.select'));
        await ready();

        stage = 'a press on what a group holds chooses the group, and a drag moves it whole';
        const held = whole(await point(1.25, 1.25, 4, true));
        // Once the page's handles are drawn again, the group's among them.
        await groupDrawn();
        // What takes the group's press lies over all it holds, and paints nothing there.
        assert.deepEqual(
            await b.evaluate(
                `[...${fourth}.querySelectorAll('[data-publishing-group] [data-member]')].map((hit)=>{const {fill,stroke}=getComputedStyle(hit);return [fill,stroke].filter((paint)=>!['none','transparent','rgba(0, 0, 0, 0)'].includes(paint))})`,
            ),
            [[], []],
            `${stage}: a press area shows`,
        );
        // Every part of every handle says its own fill and stroke: one it took from what it stands
        // in would be drawn at a width in the page's inches.
        assert.deepEqual(
            await b.evaluate(
                `[...${frame}.contentDocument.querySelectorAll(':is([data-publishing-object],[data-publishing-free],[data-publishing-in-text]) :not(g)')].filter((part)=>!part.hasAttribute('fill')||!part.hasAttribute('stroke')).map((part)=>part.outerHTML)`,
            ),
            [],
            `${stage}: a part's paint is its own`,
        );
        await b.drag(held, { x: held.x + 24, y: held.y + 12 });
        const across = (call, x) =>
            call.replace(`x: ${x}in, y: 1in`, `x: ${plus(x, 24)}, y: ${plus(1, 12)}`);
        await landed(
            opened.replace(`${block}\n    ${ring}`, `${across(block, 1)}\n    ${across(ring, 2)}`),
        );
        assert.equal(await title(), 'Group', `${stage}: the group is chosen`);
        assert.equal((await handleChosen())?.group, true, `${stage}: its handle is chosen`);
        // The page the Undo draws has its objects in text read again: held until a double click
        // is half made.
        const reads = await holdReads(b, 'text-objects');
        await undoOnce(opened);

        stage = 'a double click goes inside the group though the handles are drawn again meanwhile';
        // The reading lands while the second press is down and draws the handles again: the one
        // pressed stands, so the browser's own double click reaches it.
        const ringAt = whole(await point(2.25, 1.25, 4, true));
        await b.wait(async () => (await reads.held()) > 0);
        await b.wait(async () => (await handleChosen())?.group === true);
        const handleAt = `(()=>{const f=${frame},r=f.getBoundingClientRect();return f.contentDocument.elementFromPoint(${ringAt.x}-r.x,${ringAt.y}-r.y)?.closest('[data-publishing-object]')})()`;
        await b.evaluate(`window.litrynPressedHandle=${handleAt}`);
        await b.click(ringAt.x, ringAt.y);
        await b.hold(ringAt, 2);
        await reads.release();
        await queriesQuiet(b);
        const stood = await b.evaluate('!!window.litrynPressedHandle?.isConnected');
        await b.release(ringAt, false, 2);
        await b.wait(async () => (await title()) === 'Ellipse');
        assert(stood, `${stage}: the handle pressed stands through the drawing`);
        assert.equal((await handleChosen())?.group, false, `${stage}: the ellipse's handle`);
        await b.key('Escape');
        await b.wait(async () => (await title()) === 'Group');

        stage = 'a double click goes inside the group, where a drag moves what it presses alone';
        await b.wait(async () => (await handleChosen())?.group === true);
        await b.clicks(ringAt.x, ringAt.y, { count: 2 });
        await b.wait(async () => (await title()) === 'Ellipse');
        assert.equal((await handleChosen())?.group, false, `${stage}: the ellipse's handle`);
        await b.drag(ringAt, { x: ringAt.x + 24, y: ringAt.y });
        await landed(opened.replace(ring, ring.replace('x: 2in', `x: ${plus(2, 24)}`)));
        assert.equal(await title(), 'Ellipse', `${stage}: it stays chosen`);
        await undoOnce(opened);

        stage = 'Escape inside a group chooses it, and a choice outside it comes back out';
        // Once the page's handles are drawn again, the ellipse still chosen inside the group.
        await b.wait(async () => (await handleChosen())?.group === false);
        await b.clicks(ringAt.x, ringAt.y, { count: 2 });
        await b.wait(async () => (await title()) === 'Ellipse');
        await b.key('Escape');
        await b.wait(async () => (await title()) === 'Group');
        await b.clicks(ringAt.x, ringAt.y, { count: 2 });
        await b.wait(async () => (await title()) === 'Ellipse');
        // Inside it, its rectangle is pressed as it is; the line outside it, then the rectangle
        // again, chooses the group whole.
        const blockAt = whole(await point(1.25, 1.25, 4));
        await b.click(blockAt.x, blockAt.y);
        await b.wait(async () => (await title()) === 'Rectangle');
        const ruleAt = whole(await point(1.5, 3, 4));
        await b.click(ruleAt.x, ruleAt.y);
        await b.wait(async () => (await title()) === 'Line');
        await b.click(blockAt.x, blockAt.y);
        await b.wait(async () => (await title()) === 'Group');
        assert.equal(await bytes(), opened, `${stage}: nothing written`);

        stage = "a right click on what a group holds opens the group's menu, which stacks it whole";
        // From the line chosen, in front of the group: the menu's Bring to Front acts on the group,
        // then the selection, and writes it after the line.
        const menu = hook('canvas.object-menu');
        const offered = () =>
            b.evaluate(
                `(()=>{const m=document.querySelector(${JSON.stringify(menu)});return m?[...m.querySelectorAll('button')].filter((e)=>!e.hidden).map((e)=>e.querySelector('.kit-menu__label').textContent):null})()`,
            );
        await b.click(ruleAt.x, ruleAt.y);
        await b.wait(async () => (await title()) === 'Line');
        await b.rightClick(blockAt.x, blockAt.y);
        await b.wait(async () => !!(await offered())?.includes('Ungroup'));
        assert.equal(await title(), 'Group', `${stage}: the group is chosen`);
        await b.clickElement(`${menu} ${hook('object-menu.front')}`);
        await b.wait(async () => (await bytes()) !== opened);
        await ready();
        assert.equal(
            await bytes(),
            opened.replace(
                grouped,
                `\\page(size: a6){\n  ${rule}\n  \\group{\n    ${block}\n    ${ring}\n  }\n}\n`,
            ),
            `${stage}: what it holds goes with it`,
        );
        await undoOnce(opened);
        // Undo chooses again the group it stacked back.
        await b.wait(async () => (await handleChosen())?.group === true);

        stage = 'Delete on a chosen group removes it whole, one Undo step';
        // Where the line and the group stand now that Undo has shown what it took back.
        const ruleNow = whole(await point(1.5, 3, 4));
        const blockNow = whole(await point(1.25, 1.25, 4));
        await b.click(ruleNow.x, ruleNow.y);
        await b.wait(async () => (await title()) === 'Line');
        await b.click(blockNow.x, blockNow.y);
        await b.wait(async () => (await title()) === 'Group');
        await b.key('Delete');
        await b.wait(async () => (await bytes()) !== opened);
        await ready();
        assert.equal(
            await bytes(),
            opened.replace(grouped, `\\page(size: a6){\n  ${rule}\n}\n`),
            `${stage}: what it held goes with it`,
        );
        await undoOnce(opened);

        stage = "a picture placed beside the paginate's first line is written free there, chosen";
        // A click with Image places it at its natural size, its call on a line of its own before
        // the line, its x from the column's edge and its y from the line's top in whole points
        // (EDITOR_APP "Drawing on a paginate's page"); the session names it, so it is chosen.
        await b.files(hook('image.place-file'), [gradient]);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('tool.image')}).getAttribute('aria-pressed')==='true'`,
            ),
        );
        await queriesQuiet(b);
        const beside = await point(1.5, 0.55, 1, true);
        await b.click(beside.x, beside.y);
        const sha = createHash('sha256')
            .update(await fs.readFile(gradient))
            .digest('hex');
        const head = '\\paginate(text, size: a6, margin: 12mm){';
        let now = '';
        await b
            .wait(async () => (now = await bytes()).includes(`${head}\n\\image(`))
            .catch((error) => {
                console.error(JSON.stringify({ source: now }));
                throw error;
            });
        const call = new RegExp(
            `^\\\\image\\("images/${sha}\\.png", anchor: free, x: -?[0-9]+pt, y: -?[0-9]+pt\\)`,
        ).exec(now.slice(now.indexOf(head) + head.length + 1))?.[0];
        assert(call, `${stage}: ${JSON.stringify(now)}`);
        await landed(opened.replace(head, `${head}\n${call}\n`));
        assert.equal(await title(), 'Image', `${stage}: it is chosen`);
        await chosen('text 0');
        await undoOnce(opened);

        // Beside Source, Properties opening narrows the page frame and moves its left edge, and the
        // pages with it: only once the pointer is up.
        const visible = (selector) =>
            b.evaluate(
                `!!document.querySelector(${JSON.stringify(selector)})?.getClientRects().length`,
            );
        const properties = () => visible(hook('properties.panel'));
        if (!(await visible(hook('source.editor')))) await click(hook('view.source-pane'));
        await b.wait(() => visible(hook('source.editor')));
        await click(hook('tool.select'));
        for (const [name, x, y, page] of [
            ['Rectangle', 1.5, 1.5, 2],
            ['Group', 1.25, 1.25, 4],
        ]) {
            stage = `a click on a ${name} with Properties closed opens it and moves nothing`;
            if (await properties()) await click(hook('properties.toggle'));
            await b.wait(async () => !(await properties()));
            const pressed = await point(x, y, page, true);
            if (name === 'Group') await groupDrawn();
            const left = await b.evaluate(`${frame}.getBoundingClientRect().left`);
            const at = (await state()).cursor;
            await b.hold(pressed);
            const still = await point(x, y, page);
            assert.deepEqual(still, pressed, `${stage}: the page stands still under the pointer`);
            assert.equal(await properties(), false, `${stage}: Properties waits`);
            await b.release(pressed);
            await b.wait(properties);
            await landed(opened);
            assert.equal(await title(), name, `${stage}: it is chosen`);
            assert.equal((await state()).cursor, at, `${stage}: nothing for Undo to take back`);
            assert(
                (await b.evaluate(`${frame}.getBoundingClientRect().left`)) < left,
                `${stage}: the pages gave Properties its room`,
            );
        }
    });
    console.log(
        `PASS objects move by the pointer (${browser}): one in text dragged at once after the page was drawn anew moved and was chosen, one carried past another object was chosen as the figure it then is, a refused one went back, a rectangle went onto the next page where its outline stood, still chosen, also from where it was held at its own page's foot over that page, a text frame stayed on its own page, on a page drawn anew before its objects were read a frame pressed was chosen, a drag moved what it pressed and a press in the text took what was typed, a group pressed was chosen and dragged whole, a double click went into it also with its handles drawn again between the presses, gone into it moved what was pressed alone, Escape and a choice outside it came back out, its menu brought it to the front whole and Delete removed it whole, a picture placed on the paginate's page was written free in its text and chosen, one Undo each, every moved length in its call's unit`,
    );
} catch (error) {
    console.error(`stage: ${stage}`);
    throw error;
} finally {
    await app.close();
}
