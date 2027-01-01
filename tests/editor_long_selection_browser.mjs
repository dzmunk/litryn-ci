// Selecting text and finding it cost what the view shows of them, however long the document is
// (EDITOR_APP "Selection by unit", "Find"). The same prose in 17, 103 and 264 pages is opened in a
// window of one size. In each, Ctrl+A, Shift with an arrow and Shift with a click while the text is
// selected from one end to the other, and a drag over some lines make the same highlight on the
// pages in view, with the same work in the reader, and Ctrl+A shows it as soon in the longest as in
// the shortest. In the longest, a page scrolled to then shows each of its lines selected, a caret
// placed leaves no highlight on any page, and what Find marks comes onto the pages in the same way.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    NEAR,
    awaitEditorLoaded,
    awaitPublication,
    openSourcePane,
    queriesQuiet,
    sourceTextPoint,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { documentSource, paragraph } from './editor_prose_fixtures.mjs';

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
// Paragraphs, and the pages they make.
const LENGTHS = [
    [247, 17],
    [1545, 103],
    [3955, 264],
];
const PRESSES = 5;
const sourceOf = (n) =>
    documentSource(
        Array.from({ length: n }, (_, i) => `Paragraph ${i}. ${paragraph}`).join('\n\n'),
    );
const median = (list) => [...list].sort((a, b) => a - b)[list.length >> 1];
const sum = (list) => list.reduce((a, b) => a + b, 0);
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () => b.evaluate("(async()=> (await fetch('state')).json())()");
        const selection = () =>
            b.evaluate(
                `(()=>{const s=${frame}.contentWindow.litrynPreview.selectionState();return{places:s.places,collapsed:s.nativeSelection?.collapsed??null}})()`,
            );
        // Two of the page's frames: what a scroll or a gesture asks to be drawn is drawn.
        const drawn = () =>
            b.evaluate(
                `new Promise((r)=>{const w=${frame}.contentWindow;w.requestAnimationFrame(()=>w.requestAnimationFrame(()=>r(true)))})`,
            );
        // How many of the selection's (`range`) or of Find's (`found`) shapes each page holds.
        const shapes = (kind) =>
            b.evaluate(
                `[...${frame}.contentDocument.querySelectorAll('svg.page')].map((p)=>p.querySelectorAll('[data-native-edit=${kind}]').length)`,
            );
        const lit = (counts) => counts.flatMap((n, page) => (n ? [page] : []));
        // What the page does between `act`'s first `type` event and the frame that shows the
        // selection it makes, a later one than the next where the press waits its turn: the shapes
        // of `kind` made, the cells, lines and runs the reader visited, and the time.
        const cost = async (type, act, kind = 'range') => {
            await b.evaluate(
                `(()=>{const w=${frame}.contentWindow,visits=()=>w.litrynPreview.observe().native.visits,c=w.litrynCost={made:0,visits:0,ms:null,events:0};
                // Reading the selection visits cells of its own.
                let own=0;const selected=()=>{const was=visits(),{places,nativeSelection}=w.litrynPreview.selectionState();own+=visits()-was;return JSON.stringify([places,nativeSelection?.collapsed]);};
                const watch=new w.MutationObserver((l)=>{for(const {addedNodes} of l)for(const n of addedNodes)if(n.nodeType===1)c.made+=(n.dataset.nativeEdit==='${kind}')+n.querySelectorAll('[data-native-edit=${kind}]').length;});watch.observe(w.document.documentElement,{childList:true,subtree:true});
                const before=selected(),start=visits();own=0;
                const measure=(e)=>{
                    if(++c.events!==1)return;
                    c.trusted=e.isTrusted;
                    const next=()=>w.requestAnimationFrame(()=>{
                        if(selected()===before)return void next();
                        const {port1,port2}=new w.MessageChannel();
                        port1.onmessage=()=>{
                            w.removeEventListener('${type}',measure,true);
                            watch.disconnect();
                            c.visits=visits()-start-own;
                            c.ms=w.performance.now()-e.timeStamp;
                        };
                        port2.postMessage(0);
                    });
                    next();
                };
                w.addEventListener('${type}',measure,true);})()`,
            );
            await act();
            await b
                .wait(() =>
                    b.evaluate(`${frame}.contentWindow.litrynCost.ms!==null`).catch(() => false),
                )
                .catch(async (error) => {
                    const at = `(()=>{const w=${frame}.contentWindow;return JSON.stringify([w.litrynCost??null,w.litrynPreview?.selectionState(),w.litrynPreview?.pendingPages()])})()`;
                    throw Error(`${error.message}: ${await b.evaluate(at)}`);
                });
            const sample = await b.evaluate(`${frame}.contentWindow.litrynCost`);
            assert(sample.trusted, `${stage}: measuring real input`);
            if (type === 'pointermove')
                assert.equal(sample.events, 1, `${stage}: measuring one pointer move`);
            return sample;
        };
        // Where a point of the first page is in the window: `x` and `y` in inches on its paper.
        const onFirstPage = (x, y) =>
            b.evaluate(
                `(()=>{const r=${frame}.getBoundingClientRect(),p=${frame}.contentDocument.querySelector('svg.page').getBoundingClientRect(),inch=p.width/8.5;return{x:r.x+p.x+${x}*inch,y:r.y+p.y+${y}*inch}})()`,
            );
        // A caret placed on the first page, each time on another line: two presses at one place
        // within half a second are a double click.
        let presses = 0;
        const place = async () => {
            const { x, y } = await onFirstPage(3, 2 + (presses++ % 8) / 4);
            await b.click(x, y);
        };
        const scroll = async (page) => {
            await b.evaluate(
                `(()=>{const w=${frame}.contentWindow,p=w.document.querySelectorAll('svg.page')[${page}].getBoundingClientRect();w.scrollBy(0,p.top)})()`,
            );
            await drawn();
        };
        const moved = async (act) => {
            const before = JSON.stringify((await selection()).places);
            await act();
            await b.wait(async () => JSON.stringify((await selection()).places) !== before);
        };

        const measure = async (count, pages) => {
            stage = `open ${pages} pages`;
            const source = sourceOf(count);
            const file = path.join(b.downloadDir, `prose-${pages}.litryn`);
            await fs.writeFile(file, source);
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await state()).projection === source, 4000);
            await awaitPublication(b);
            await queriesQuiet(b, 4000);
            assert.equal((await shapes('range')).length, pages, `${count} paragraphs: the pages`);

            stage = `Ctrl+A in ${pages} pages`;
            // The first waits for the text's last page, left pending far from the view; those
            // measured find it exact.
            await place();
            await b.wait(async () => (await selection()).collapsed === true);
            await b.key('a', ['Control']);
            await b.wait(async () => (await selection()).places?.[1].page === pages - 1);
            const all = [];
            let onPages;
            for (let i = 0; i < PRESSES; ++i) {
                await place();
                await b.wait(async () => (await selection()).collapsed === true);
                await drawn();
                all.push(await cost('keydown', () => b.key('a', ['Control'])));
                const { places, collapsed } = await selection();
                assert(
                    !collapsed && places[0].page === 0 && places[1].page === pages - 1,
                    `${stage}: the whole text is selected: ${JSON.stringify(places)}`,
                );
                onPages = await shapes('range');
            }

            stage = `Shift+ArrowUp with ${pages} pages selected`;
            const arrows = [];
            for (let i = 0; i < PRESSES; ++i)
                await moved(async () => {
                    arrows.push(await cost('keydown', () => b.key('ArrowUp', ['Shift'])));
                });

            stage = `Shift+click with ${pages} pages selected`;
            await scroll(0);
            await place();
            await b.wait(async () => (await selection()).collapsed === true);
            await b.key('End', ['Control']);
            await b.wait(async () => {
                const { places, collapsed } = await selection();
                return collapsed && places[1].page === pages - 1;
            });
            await scroll(0);
            // A publication that lands meanwhile would begin the reader's count anew.
            await b.wait(() =>
                b.evaluate(
                    `!${frame}.contentWindow.litrynPreview.pendingNear(${NEAR})&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'`,
                ),
            );
            const at = await onFirstPage(5, 3); // Beside every place pressed before.
            const click = await cost('pointerdown', () =>
                b.clicks(at.x, at.y, { modifiers: ['Shift'] }),
            );
            const shifted = await selection();
            assert(
                shifted.places[0].page === pages - 1 && shifted.places[1].page === 0,
                `${stage}: from the text's end back to the first page: ${JSON.stringify(shifted.places)}`,
            );

            stage = `a drag in ${pages} pages`;
            const from = await onFirstPage(2, 2),
                drags = [];
            await b.hold(from);
            for (let i = 1; i <= PRESSES; ++i) {
                const to = await onFirstPage(5, 2 + i / 2);
                await moved(async () => {
                    // Measure the work of one move in both browsers. An interpolated path can
                    // deliver several real moves before the frame that shows the first.
                    drags.push(await cost('pointermove', () => b.holdMove(to, 0)));
                });
            }
            await b.release(await onFirstPage(5, 2 + PRESSES / 2));
            return { pages, all, onPages, arrows, click, drags };
        };
        const told = (list) =>
            `${median(list.map((c) => c.ms)).toFixed(1)} ms, ${median(list.map((c) => c.made))} shapes, ${median(list.map((c) => c.visits))} visits`;

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await b.evaluate('window.confirm=()=>true');
        const measured = [];
        for (const [count, pages] of LENGTHS) {
            const m = await measure(count, pages);
            console.log(
                `${pages} pages: Ctrl+A ${told(m.all)}; Shift+arrow ${told(m.arrows)}; Shift+click ${told([m.click])}; a drag's move ${told(m.drags)}; lit pages ${lit(m.onPages)}`,
            );
            measured.push(m);
        }

        const [short] = measured;
        for (const m of measured) {
            stage = `${m.pages} pages against ${short.pages}`;
            // The first pages, and the last, where the selection ends.
            const near = m.onPages.slice(0, -1),
                last = m.onPages.at(-1);
            assert(lit(near).length <= 3, `${stage}: selected pages drawn far from the view`);
            assert.deepEqual(lit(near), lit(short.onPages.slice(0, -1)), `${stage}: pages drawn`);
            assert.equal(sum(near), sum(short.onPages.slice(0, -1)), `${stage}: shapes in view`);
            for (const { made } of m.all)
                assert.equal(made, sum(near) + last, `${stage}: shapes Ctrl+A makes`);
            // A line costs the reader its entry in the line table; a page's fifty and a few more
            // where the text ends are all that may differ.
            for (const name of ['all', 'arrows', 'drags']) {
                const most = Math.max(...m[name].map((c) => c.visits)),
                    least = Math.max(...short[name].map((c) => c.visits));
                assert(most <= least + 200, `${stage}: ${name}: ${most} visits, not ${least}`);
            }
            assert(
                m.click.visits <= short.click.visits + 200,
                `${stage}: Shift+click: ${m.click.visits} visits, not ${short.click.visits}`,
            );
            const ms = median(m.all.map((c) => c.ms)),
                least = median(short.all.map((c) => c.ms));
            assert(ms <= 2 * least + 50, `${stage}: Ctrl+A took ${ms} ms, not ${least}`);
        }
        console.log('PASS selecting costs as much at 264 pages as at 17');

        const [, pages] = LENGTHS.at(-1),
            middle = pages >> 1;
        stage = 'a page scrolled to shows its lines selected';
        await scroll(0);
        await place();
        await b.key('a', ['Control']);
        await b.wait(async () => (await selection()).collapsed === false);
        assert.equal((await shapes('range'))[middle], 0, `${stage}: nothing drawn there before`);
        await scroll(middle);
        await b.wait(async () => (await shapes('range'))[middle] > 0);
        const rows = await b.evaluate(
            `[...${frame}.contentDocument.querySelectorAll('svg.page')[${middle}].querySelectorAll('rect[data-native-edit=range]')].map((r)=>['x','y','width','height'].map((n)=>Number(r.getAttribute(n)))).sort((a,b)=>a[1]-b[1])`,
        );
        const paper = await b.evaluate(
            `(()=>{const v=${frame}.contentDocument.querySelectorAll('svg.page')[${middle}].viewBox.baseVal;return[v.width,v.height]})()`,
        );
        const height = median(rows.map((r) => r[3]));
        for (const [i, row] of rows.entries()) {
            const top = i ? rows[i - 1][1] + rows[i - 1][3] : (0.75 / 11) * paper[1];
            assert(Math.abs(row[1] - top) < height, `${stage}: line ${i} follows the last`);
        }
        const foot = rows.at(-1)[1] + rows.at(-1)[3];
        assert(
            foot > paper[1] * (1 - 0.75 / 11) - 3 * height,
            `${stage}: selected to the page's foot, not to ${foot} of ${paper[1]}`,
        );
        console.log(`PASS ${stage}: ${rows.length} lines on page ${middle + 1}`);

        stage = 'a caret placed leaves no highlight on any page';
        await scroll(0);
        assert.equal((await shapes('range'))[middle], 0, 'distant highlight released after scroll');
        await place();
        await b.wait(async () => (await selection()).collapsed === true);
        await drawn();
        assert.deepEqual(lit(await shapes('range')), [], stage);
        console.log(`PASS ${stage}`);

        stage = 'Find marks the pages near the view, and others as they come into it';
        await b.key('f', ['Control']);
        const bar = `document.querySelector(${jsHook('page-find.panel')})`;
        await b.wait(() =>
            b.evaluate(
                `!!${bar}&&document.activeElement===${bar}.querySelector(${jsHook('search.text')})`,
            ),
        );
        await b.type('glyph');
        await b.wait(
            async () =>
                (await b.evaluate(
                    `${bar}.querySelector(${jsHook('search.count')}).textContent`,
                )) === `${LENGTHS.at(-1)[0]} matches`,
            1200,
        );
        await b.wait(async () => (await shapes('found'))[0] > 0);
        const marked = await shapes('found');
        assert(lit(marked).length <= 3, `${stage}: drawn on pages ${lit(marked)}`);
        await scroll(middle);
        await b.wait(async () => (await shapes('found'))[middle] > 0);
        const afterScroll = await shapes('found');
        assert.equal(afterScroll[0], 0, 'distant matches released after scroll');
        const there = afterScroll[middle];
        assert(Math.abs(there - marked[0]) <= 2, `${stage}: ${there} there, ${marked[0]} first`);
        await b.key('Escape');
        await b.wait(async () => lit(await shapes('found')).length === 0);
        console.log(`PASS ${stage}`);

        stage = 'changing Source wrapping keeps a Ctrl+A selection in either pane';
        const { revision, cursor } = await state();
        await openSourcePane(b);
        const source = `document.querySelector('.cm-content').cmTile.root.view`;
        const wrapped = (on) =>
            b.wait(() =>
                b.evaluate(
                    `(()=>{const v=${source},s=v.scrollDOM;return v.lineWrapping===${on}&&(s.scrollWidth<=s.clientWidth+1)===${on}})()`,
                ),
            );
        const toggle = async (on) => {
            await b.clickElement(hook('menu.view'));
            await b.clickElement(hook('view.wrap-source'));
            await wrapped(on);
        };
        await wrapped(true);
        await scroll(0);
        await place();
        await b.wait(async () => (await selection()).collapsed === true);
        await b.key('a', ['Control']);
        await b.wait(async () => (await selection()).collapsed === false);
        const text = await selection();
        assert.deepEqual(
            text.places.map((p) => p.page),
            [0, pages - 1],
        );
        for (const on of [false, true]) {
            await toggle(on);
            assert.deepEqual(await selection(), text, 'the same story stays selected');
        }
        await b.clickAt(sourceTextPoint('Typography begins', 2));
        await b.key('a', ['Control']);
        const allSource = () =>
            b.evaluate(
                `(()=>{const s=${source}.state,r=s.selection.main;return r.from===0&&r.to===s.doc.length})()`,
            );
        await b.wait(allSource);
        for (const on of [false, true]) {
            await toggle(on);
            assert(await allSource(), 'all source bytes stay selected');
        }
        const after = await state();
        assert.equal(after.revision, revision);
        assert.equal(after.cursor, cursor);
        console.log(`PASS ${stage}`);
        assert.deepEqual(b.errors, []);
    });
} catch (error) {
    console.error(`stage: ${stage}`);
    throw error;
} finally {
    await app.close();
}
