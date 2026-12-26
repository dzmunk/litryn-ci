// Balanced columns (`column-balance`, LANGUAGE §5) in the running editor, through visible UI and
// real input only. The Balanced columns example opens from the gallery with the last page of its
// paginate balanced (both columns hold lines, about as many each) and its summary frame's three
// columns in use. A page of the paginate chosen in Pages shows the paginate in Properties: its
// Balance the last page switch, turned off, removes the option from the paginate, one Undo step,
// and the last page fills its first column; turned on again it writes `column-balance:true` back. Selecting the summary frame with the object tool, clearing
// Balance columns and choosing Apply columns removes it from the frame, one Undo step, and the
// frame's text stands in one column. Delete held at the start or the end of the first page's last
// line, sampled every frame, draws the caret only where the page's current publication places it:
// on the first page, or on the page the letter before the caret went to as its paragraph was broken
// anew. With the caret in the text, Justification's Composer Line writes the line composer round
// it, one Undo step. Every step checks the exact
// source bytes; read-only geometry from the installed packet counts each page's lines by column.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    chooseValue,
    clickExample,
    compositionReady,
    found,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import { fieldControl, hook, jsFieldControl, jsHook } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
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
const example = await fs.readFile('examples/column-balance.litryn', 'utf8');
const paginate = '\\paginate(notes, columns: 2, gutter: 6mm, column-balance: true';
const framed = 'gutter: 5mm,\n    column-balance: true, stroke:';
assert(example.includes(paginate) && example.includes(framed));
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        // Current pages for the current revision and a drained queue.
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
                ),
            );
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await source())}`,
                );
            }
            await ready();
            const now = await state();
            assert.equal(now.renderStatus, 0, now.diagnostic);
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // Null until the control is there: a frame's Properties load when one is first selected.
        const checked = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)})?.checked ?? null`);
        // A checkbox clicked until it shows `value`.
        const tick = async (selector, value) => {
            if ((await checked(selector)) !== value) await click(selector);
            await b.wait(async () => (await checked(selector)) === value);
        };
        // Read-only oracle over the installed publication's native packet: each cell's page, line
        // and left edge in page inches. Geometry chooses nothing here; it is only counted.
        const layout = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;c.push({page:n(p+8),line:n(p+16),left:q(p+48)});}return c;})()`,
            );
        // Each page's lines by column: a line's column is where its leftmost cell starts, columns
        // in order from the left (a quarter inch apart at least).
        const columns = async () => {
            const lines = new Map();
            for (const c of await layout()) {
                const key = `${c.page}:${c.line}`;
                const line = lines.get(key);
                if (!line || c.left < line.left) lines.set(key, { page: c.page, left: c.left });
            }
            const pages = [];
            for (const { page, left } of lines.values()) {
                pages[page] ??= new Map();
                const at = Math.round(left * 4);
                pages[page].set(at, (pages[page].get(at) ?? 0) + 1);
            }
            return [...pages].map((p) =>
                [...(p ?? new Map()).entries()].sort(([x], [y]) => x - y).map(([, n]) => n),
            );
        };
        // The notes' last page (the second) and the summary page (the third), by column.
        const shape = async (check) => {
            let shown;
            try {
                await b.wait(async () => {
                    shown = await columns();
                    return shown.length === 3 && check(shown[1], shown[2]);
                });
            } catch (error) {
                throw Error(`${error.message}: columns ${JSON.stringify(shown)}`);
            }
        };
        const even = (page) => page.length === 2 && Math.abs(page[0] - page[1]) <= 3;
        const filling = (page) => page.length === 1 || page[0] - page[1] >= 6;
        const flowEdit = async (after, value) => {
            const step = (await state()).cursor;
            // The switch commits when pressed.
            await tick(hook('paginate.balance'), value);
            await until(after);
            assert.equal((await state()).cursor, step + 1, 'one history step');
        };

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('file.new')})&&!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await b.wait(() =>
            b.evaluate(`!!document.querySelector(${jsHook('problems.diagnostics')})?.textContent`),
        );
        await ready();
        try {
            await journey();
        } catch (error) {
            const shown = await b
                .evaluate(
                    `({action:document.querySelector(${jsHook('properties.action-error')})?.textContent,canvas:document.querySelector(${jsHook('canvas.error')})?.textContent,notice:document.querySelector(${jsHook('status.notice')})?.textContent})`,
                )
                .catch((e) => String(e));
            throw Error(
                `${error.message}; shown ${JSON.stringify(shown)}; page errors ${JSON.stringify(b.errors)}`,
                { cause: error },
            );
        }
        async function journey() {
            stage = 'the Balanced columns example opens balanced';
            await click(hook('menu.file'));
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`),
            );
            await clickExample(b, 'Balanced columns');
            await until(example);
            await shape((last, summary) => even(last) && summary.length === 3);
            console.log(`PASS ${stage}`);

            stage = 'Document Settings changes the default composer in one edit';
            const defaultComposer = fieldControl('typography.composer');
            await compositionReady(b, defaultComposer);
            const beforeComposer = (await state()).cursor;
            await chooseValue(b, defaultComposer, '1');
            await until(example.replace('\\document(', '\\document(composer: line, '));
            assert.equal((await state()).cursor, beforeComposer + 1);
            await click(hook('edit.undo'));
            await until(example);

            stage = 'Properties clears Balance the last page on the paginate';
            const opened = (await state()).cursor;
            const pagesShown = () =>
                b.evaluate(
                    `getComputedStyle(document.querySelector(${jsHook('pages.panel')})).display!=='none'`,
                );
            if (!(await pagesShown())) {
                await click(hook('menu.view'));
                await click(hook('pages.toggle'));
                await b.wait(pagesShown);
            }
            await click(`${hook('pages.list')} button[data-generated=true]`);
            // Properties shows the chosen page's paginate.
            await b.wait(() =>
                b.evaluate(
                    `!document.querySelector(${jsHook('properties.paginate')}).hidden&&document.querySelector(${jsHook('properties.page')}).dataset.owner==='notes'`,
                ),
            );
            const off = example.replace(paginate, paginate.replace(', column-balance: true', ''));
            await flowEdit(off, false);
            await shape((last, summary) => filling(last) && summary.length === 3);
            console.log(`PASS ${stage}`);

            stage = 'Properties turns Balance the last page on again';
            // A new option follows the subject, spaced as the options beside it.
            const on = off.replace(
                '\\paginate(notes, columns',
                '\\paginate(notes, column-balance: true, columns',
            );
            await flowEdit(on, true);
            await shape((last) => even(last));
            await click(hook('edit.undo'));
            await until(off);
            await click(hook('edit.undo'));
            await until(example);
            assert.equal((await state()).cursor, opened);
            console.log(`PASS ${stage}`);

            stage = 'Balance columns, switched off on the summary frame, is one edit';
            await click(hook('tool.select'));
            const at = await found(b, () =>
                b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),g=f.contentDocument.querySelector('[data-publishing-object="brief"] rect');if(!g)return null;g.scrollIntoView({block:'center'});const r=g.getBoundingClientRect(),fr=f.getBoundingClientRect();return{x:fr.x+r.x+r.width/2,y:fr.y+r.y+r.height*0.75};})()`,
                ),
            );
            await b.click(at.x, at.y);
            await b.wait(async () => (await checked(hook('frame.column-balance'))) === true);
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsFieldControl('frame.columns')}).value`,
                ),
                '3',
            );
            const step = (await state()).cursor;
            await tick(hook('frame.column-balance'), false);
            const single = example.replace(framed, 'gutter: 5mm, stroke:');
            await until(single);
            assert.equal((await state()).cursor, step + 1, 'one history step');
            await shape((last, summary) => even(last) && summary.length === 1);
            await click(hook('edit.undo'));
            await until(example);
            await shape((last, summary) => even(last) && summary.length === 3);

            stage = "the summary frame's Column rule writes a colour's name, one Undo step";
            // Its two gutters' dashed rules, then black lines in their place.
            const ruled = (dashed) =>
                b.evaluate(
                    `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('path[data-graphic][stroke="#000000"]')].filter(e=>e.hasAttribute('stroke-dasharray')===${dashed}&&/^M (\\S+) \\S+ L \\1 /.test(e.getAttribute('d'))).length`,
                );
            assert.equal(await ruled(true), 2, "the frame's two dashed rules");
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${jsFieldControl('frame.column-rule')});return !!e&&!e.disabled&&e.choices.some(o=>o.value==='black')})()`,
                ),
            );
            const ruleStep = (await state()).cursor;
            await b.evaluate(
                `(()=>{const e=document.querySelector(${jsFieldControl('frame.column-rule')});e.value='black';e.dispatchEvent(new Event('change',{bubbles:true}))})()`,
            );
            const black = example.replace(
                'column-rule: (width: 0.5pt, dash: [2pt, 2pt])',
                'column-rule: black',
            );
            await until(black);
            assert.equal((await state()).cursor, ruleStep + 1, 'one history step');
            assert.equal((await ruled(false)) >= 2 && (await ruled(true)) === 0, true);
            await click(hook('edit.undo'));
            await until(example);

            stage = "a click in the text and Justification's Composer Line break it line by line";
            const inText = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[0];svg.scrollIntoView({block:'start'});const g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter((g)=>g.page===0&&g.ink)[60],p=new w.DOMPoint(g.ink[0]+(g.ink[2]-g.ink[0])/4,(g.ink[1]+g.ink[3])/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};})()`,
            );
            // The caret's story takes the composer in Properties, under Justification.
            await click(hook('tool.text'));
            await b.click(inText.x, inText.y);
            const field = fieldControl('paragraph.composer');
            await b.reveal(field);
            const composer = () =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${jsFieldControl('paragraph.composer')});return{value:e?.value,disabled:e?.disabled,shown:!!e&&e.getBoundingClientRect().height>0};})()`,
                );
            await b
                .wait(async () => {
                    const now = await composer();
                    return now.shown && !now.disabled && now.value === 'paragraph';
                })
                .catch(async (error) => {
                    throw Error(`${error.message}: ${JSON.stringify(await composer())}`);
                });
            const composerStep = (await state()).cursor;
            await chooseValue(b, field, 'line');
            const opening = 'column-rule: hairline){';
            assert(example.includes(`${opening}\n`));
            await b
                .wait(async () => (await source()).includes(`${opening}\\block(composer: line){\n`))
                .catch(async (error) => {
                    const at = (await source()).indexOf(opening);
                    throw Error(
                        `${error.message}: ${JSON.stringify(await composer())}, have ${JSON.stringify((await source()).slice(at, at + 80))}`,
                    );
                });
            await ready();
            assert.equal((await state()).cursor, composerStep + 1, 'one history step');
            await click(hook('edit.undo'));
            await until(example);
            console.log(`PASS ${stage}`);

            // Delete held on the first page: sampled every frame, the caret is drawn only where
            // the page's current publication places it, and never leaves the first page. From the
            // start of the first page's last line the text Delete takes is always on that page,
            // the next words flowing up into the line. That line's end is after the space hanging
            // there (EDITING "Keyboard navigation"), as Word's is, so from it Delete takes the
            // next page's first letters while the caret stays at the line's end. The paragraph's
            // lines are broken as a whole, so as it shortens its break before the caret may move
            // and the word there go to the next page or come back: the caret goes with that word,
            // and only with it.
            const frame = `document.querySelector(${jsHook('preview.frame')})`;
            // The page the caret is drawn on in the preview's window, null without one.
            const drawnOn = `(x)=>{const e=x.document.querySelector('[data-native-edit=caret-layer]');let drawn=null;if(e&&!e.hidden){const r=e.getBoundingClientRect(),cx=r.x+r.width/2,cy=r.y+r.height/2;x.document.querySelectorAll('svg.page').forEach((g,i)=>{const b=g.getBoundingClientRect();if(cx>=b.left&&cx<=b.right&&cy>=b.top&&cy<=b.bottom)drawn=i;});}return drawn;}`;
            // Each frame from now: the page the caret is drawn on, the page its current publication's
            // selection stands on, the page of the letter before the caret (the last inked glyph of
            // the first page now, found again in each publication by its place among the inked
            // glyphs, the text before it being the same) and the count of inked glyphs, both null
            // while the publication's glyphs cannot be read (it is on its way out). The first entry
            // is what stands now, before a key.
            const sample = () =>
                b.evaluate(
                    `(()=>{const inked=(w)=>w.litrynPreviewInstallation.glyphs(w.litrynPreview?.publication)?.filter((g)=>g.ink)??null,w=${frame}.contentWindow,now=inked(w),letter=now.filter((g)=>g.page===0).length-1,log=[{drawn:null,selected:null,word:0,inked:now.length,publication:w.litrynPreview.publication}];let known=null,word=0,count=now.length;window.__held={log,on:true};const tick=()=>{if(!window.__held.on)return;const x=${frame}.contentWindow,s=x.litrynPreview?.selectionState();const drawn=(${drawnOn})(x);const p=x.litrynPreview;if(p&&p.publication!==known){const g=inked(x);known=g?p.publication:null;word=g?.[letter]?.page??null;count=g?.length??null;}log.push({drawn,selected:s?.nativeSelection?s.focusPage:null,word,inked:count,publication:p?.publication??null});requestAnimationFrame(tick);};requestAnimationFrame(tick);})()`,
                );
            const sampled = () => b.evaluate('(window.__held.on=false,window.__held.log)');
            // The pages the drawn caret moved to, and the first frames that drew it on a page its
            // publication's selection (`of`: or the letter before the caret) is not on (null: none).
            // The caret is placed in the page's own animation frame, which runs after this window's
            // reading, so the frame a publication lands in reads the caret the last one placed: a
            // page differing there is that landing, for each publication, however close they come.
            // A frame with no selection (between a publication's install and its selection) says
            // nothing. Between moves the caret stands, as while an edit lands.
            const moves = (log, of = 'selected') => {
                const pages = [];
                let shown = null,
                    off = 0,
                    publication,
                    landed = false;
                for (const [i, f] of log.entries()) {
                    if (f.drawn !== null && f.drawn !== shown) {
                        if (shown !== null) pages.push(f.drawn);
                        shown = f.drawn;
                    }
                    if (f.publication !== publication) landed = true;
                    publication = f.publication;
                    if (f.drawn === null || f[of] === null) continue;
                    off = f.drawn === f[of] ? 0 : landed ? 1 : off + 1;
                    landed = false;
                    if (off > 1)
                        return {
                            pages,
                            stale: { frame: i, around: log.slice(Math.max(0, i - 4), i + 3) },
                        };
                }
                return { pages, stale: null };
            };
            // `place`: the line's start (Home), its end (End), or a click past its end.
            const holdDelete = async (place, presses) => {
                // The first page's last line by reading order (the rightmost column's lowest line),
                // from the installed packet's cells (inches), in the editor's viewport.
                const point = await b.evaluate(
                    `(async()=>{const f=${frame},w=f.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;const lines=new Map();for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2||n(p+8)!==0)continue;const k=n(p+16),l=lines.get(k)??{left:Infinity,right:-Infinity,top:q(p+56),bottom:q(p+72)};l.left=Math.min(l.left,q(p+48));l.right=Math.max(l.right,q(p+64));lines.set(k,l);}const last=[...lines.values()].sort((a,b)=>Math.round(a.left*4)-Math.round(b.left*4)||a.top-b.top).pop();const svg=w.document.querySelectorAll('svg.page')[0];const at=()=>new w.DOMPoint(${{ start: 'last.left+0.5', end: 'last.right-0.5', past: 'last.right+0.1' }[place]},(last.top+last.bottom)/2).matrixTransform(svg.getScreenCTM());let pt=at();if(pt.y<40||pt.y>w.innerHeight-40){w.scrollBy(0,pt.y-w.innerHeight/2);pt=at();}if(!w.document.elementFromPoint(pt.x,pt.y)?.closest('svg.page'))throw Error('The point is not on the page shown: '+JSON.stringify([pt.x,pt.y,w.innerWidth,w.innerHeight]));const r=f.getBoundingClientRect();return{x:r.x+pt.x,y:r.y+pt.y};})()`,
                );
                await b.click(point.x, point.y);
                if (place !== 'past') await b.key(place === 'end' ? 'End' : 'Home');
                // Drawn there too: the caret follows its selection at the next frame.
                const caret = () =>
                    b.evaluate(
                        `(()=>{const w=${frame}.contentWindow,s=w.litrynPreview?.selectionState();return{collapsed:s?.nativeSelection?.collapsed??null,page:s?.focusPage??null,drawn:(${drawnOn})(w)}})()`,
                    );
                await b
                    .wait(async () => {
                        const at = await caret();
                        return at.collapsed === true && at.page === 0 && at.drawn === 0;
                    })
                    .catch(async (error) => {
                        const hit = await b.evaluate(
                            `(()=>{const f=${frame},r=f.getBoundingClientRect(),e=f.contentDocument.elementFromPoint(${point.x}-r.x,${point.y}-r.y);return{outer:document.elementFromPoint(${point.x},${point.y})?.id,inner:e?.tagName+' '+(e?.id||e?.getAttribute('class')||'')}})()`,
                        );
                        throw Error(
                            `${error.message}: no caret there: ${JSON.stringify({ ...(await caret()), point, hit })}`,
                        );
                    });
                await sample();
                await b.repeat('Delete', presses, 33);
                await ready();
                await b.wait(() => b.evaluate(`!!${frame}.contentWindow.litrynCaret.state()`));
                const log = await sampled();
                assert.ok(log.length > presses, `${log.length} frames sampled`);
                // What Delete took: the example's bytes from the first that differ.
                const left = await source();
                let at = 0;
                while (at < left.length && left[at] === example[at]) ++at;
                const taken = example.slice(at, at + example.length - left.length);
                assert.notEqual(taken, '', 'Delete took text');
                const before = example[at - 1];
                for (let undo = 0; undo < presses && (await source()) !== example; ++undo) {
                    await click(hook('edit.undo'));
                    await ready();
                }
                await until(example);
                const moved = moves(log);
                assert.equal(
                    moved.stale,
                    null,
                    `a caret drawn off its layout: ${JSON.stringify(moved.stale)}`,
                );
                return { log, pages: moved.pages, taken, before };
            };
            for (const [place, presses, where] of [
                ['start', 16, "at the start of the first page's last line"],
                ['end', 12, "at the end of the first page's last line"],
                ['past', 12, "from a click past the end of the first page's last line"],
            ]) {
                stage = `Delete held ${where} keeps the caret beside the letter before it`;
                const { log, pages, taken, before } = await holdDelete(place, presses);
                // The letters taken by each frame, an edit taking several presses when they come
                // faster than edits land; and by them the page of the letter before the caret.
                const letters = (f) => log[0].inked - f.inked;
                const seen = log.filter((f) => f.word !== null && f.inked !== null);
                assert.ok(
                    seen.every((f, i) => !i || letters(f) >= letters(seen[i - 1])),
                    `only Delete changes the letters shown: ${JSON.stringify(seen)}`,
                );
                const shown = new Map(seen.map((f) => [letters(f), f.word + 1]));
                const words = [...shown].map(([taken, page]) => `${taken}:${page}`).join(' ');
                // From the line's start the text taken is the first page's own: the caret stays
                // there. From its end, so it does while the next word goes, which leaves the
                // line's break where it was; then it is where the letter before it is.
                const next = /^\S*/.exec(taken)[0].length;
                const still = place === 'start' ? Infinity : next;
                assert.ok(
                    Math.max(...shown.keys()) > next,
                    `Delete went on past the word ${JSON.stringify(taken)}: ${words}`,
                );
                const left = log.filter(
                    (f) =>
                        f.inked !== null &&
                        letters(f) <= still &&
                        f.drawn !== null &&
                        f.drawn !== 0,
                );
                const around = log.indexOf(left[0]);
                assert.equal(
                    left.length,
                    0,
                    `the caret left the first page (${words}) in ${left.length} frames, from ${around} of ${log.length}: ${JSON.stringify(log.slice(Math.max(0, around - 3), around + 4))}`,
                );
                if (place === 'start') assert.deepEqual(pages, []);
                else
                    assert.equal(
                        moves(log, 'word').stale,
                        null,
                        `the caret is on another page than the letter before it (${words}): ${JSON.stringify(moves(log, 'word').stale)}`,
                    );
                // From the line's end the space hanging there stays: Delete takes what follows it.
                if (place !== 'start')
                    assert.ok(
                        /\s/.test(before) && /^\S/.test(taken),
                        `Delete takes the next line's first letter: ${JSON.stringify({ before, taken })}`,
                    );
                console.log(
                    `PASS ${stage}${place === 'start' ? '' : `; its page by letters taken: ${words}`}`,
                );
            }
            // Negative control: the same reading sees a caret drawn on a page its publication's
            // selection is not on, here the caret's line copied by hand onto the summary page.
            stage = 'the per-frame reading sees a caret drawn off its layout';
            {
                await sample();
                await b.evaluate(
                    `(()=>{const w=${frame}.contentWindow,pages=w.document.querySelectorAll('svg.page'),l=w.document.querySelector('[data-native-edit=caret]').cloneNode();delete l.dataset.nativeEdit;l.dataset.control='';pages[2].append(l);pages[2].scrollIntoView({block:'center'});w.litrynCaret.place(l);})()`,
                );
                await b.wait(() =>
                    b.evaluate(`window.__held.log.filter((f)=>f.drawn===2).length>3`),
                );
                const log = await sampled();
                const moved = moves(log);
                assert.notEqual(moved.stale, null, JSON.stringify(log.slice(-6)));
                assert.notEqual(moves(log, 'word').stale, null, JSON.stringify(log.slice(-6)));
                await b.evaluate(
                    `${frame}.contentDocument.querySelector('line[data-control]')?.remove()`,
                );
                console.log(`PASS ${stage}`);
            }
            assert.deepEqual(b.errors, []);
            console.log(
                "PASS balanced columns: the example opens balanced; Properties' Balance columns " +
                    'clears and sets column-balance, one Undo step each',
            );
        }
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
