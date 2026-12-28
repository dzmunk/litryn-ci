// Source completion in the real editor, before trust: the document's setup would fail if
// it ever ran, so a working list proves the schema arrived as data. Before trust the page margin
// its Lua computes stands in as an inch with warning 4010 at the call; the bundled example,
// trusted, has the Lua's margin and follows an edit of the call; the Generated report's chart,
// drawn by a command returning a visual, follows its Lua.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    openSourcePane,
    withEditorBrowser,
    closeSourcePane,
    examplesShown,
} from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const scratch = temporaryDirectory('litryn-completion-');
const example = await fs.readFile('examples/declared-commands.litryn', 'utf8');
const file = path.join(scratch, 'Declared.litryn');
const poisoned =
    example.replace('return doc.format(', "error('setup must not run') return doc.format(") +
    "\\lua{error('setup must not run')}\n";
await fs.writeFile(file, poisoned);
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const click = async (selector, inset) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector, inset);
        };
        const listed = () =>
            b.evaluate(
                `Array.from(document.querySelectorAll(${jsHook('completion.list', ' li b')})).map((e)=>e.textContent)`,
            );
        const showing = (labels) =>
            b.wait(async () => JSON.stringify(await listed()) === JSON.stringify(labels));
        const selected = () =>
            b.evaluate(
                `document.querySelector(${jsHook('completion.list', ' [aria-selected=true] b')})?.textContent`,
            );
        const settle = () => new Promise((resolve) => setTimeout(resolve, 500));
        // Every page exact: what a test reads of the pages or the facts is of the whole document.
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&!p.pendingPages()&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                ),
            );
        // Read-only oracle over the installed publication's native packet: the left edge of the
        // first page's leftmost text cell, its margin, in page inches to a hundredth.
        const margin = async () =>
            Math.round(
                (await b.evaluate(
                    `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;let left=Infinity;for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2||n(p+8)!==0)continue;left=Math.min(left,q(p+48));}return left;})()`,
                )) * 100,
            ) / 100;
        const text = async () => Buffer.from((await state()).source, 'base64').toString();
        const ending = (tail) => b.wait(async () => (await text()).endsWith(tail));

        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate('!!document.querySelector(".cm-content")');
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await text()).includes('setup must not run'));
        assert.equal((await state()).trusted, false);

        // Before trust the margin Lua computes is a stand-in of its kind, an inch, with warning
        // 4010 at the call (LANGUAGE §9), as are the two swatches' fills and the last paragraph's
        // space; nothing ran and Export waits for trust.
        await ready();
        const site = Buffer.byteLength(poisoned.slice(0, poisoned.indexOf('\\inset(2)')));
        let shown;
        try {
            await b.wait(async () => {
                shown = (await state()).problems;
                return (
                    shown.length === 4 &&
                    shown.every((p) => p.code === 4010) &&
                    shown[0].from === site
                );
            });
        } catch (error) {
            throw Error(`${error.message}: problems ${JSON.stringify(shown)}`);
        }
        await b.wait(() =>
            b.evaluate(
                `/^4 warnings$/.test(document.querySelector(${jsHook('problems.toggle')}).textContent)`,
            ),
        );
        const warned = await b.evaluate(
            `[...document.querySelectorAll(${jsHook('problems.list', ` ${hook('problem.item')}[data-severity="warning"]`)})].map((e)=>e.textContent)`,
        );
        assert(
            warned.length === 4 &&
                warned.every((w) => /^Warning .*Needs trust: this value comes from Lua/.test(w)),
            JSON.stringify(warned),
        );
        assert.equal(await margin(), 1, 'the stand-in margin is an inch');
        assert(
            await b.evaluate(`document.querySelector(${jsHook('export.controls')}).disabled`),
            'export waits for trust',
        );
        await openSourcePane(b);
        // The first line is wider than the window: click its visible part, past the gutter
        // that stands over its start.
        await click('.cm-line', { x: 120 });
        await b.key('End', ['Control']);

        // Typing a command opener offers the declared commands.
        await b.type('\n\\');
        await showing(['note', 'marked', 'inset', 'swatch']);
        await b.type('no');
        await showing(['note']);
        await b.key('Enter');
        await ending('\\note');
        await b.wait(async () => (await listed()).length === 0);

        // Option names, then enum values, with the native list's own order.
        await b.type('(');
        await showing(['kind', 'size']);
        await b.type('ki');
        await showing(['kind']);
        await b.key('Tab');
        await ending('\\note(kind: ');
        await b.key(' ', ['Control']);
        await showing(['info', 'warn']);
        assert.equal(await selected(), 'info');
        await b.key('ArrowDown');
        await b.wait(async () => (await selected()) === 'warn');
        // Ctrl-Space asked for a fresh schema; its late reply must not undo the user's choice.
        await settle();
        assert.equal(await selected(), 'warn');
        await b.key('Enter');
        await ending('\\note(kind: warn');

        // Escape dismisses, and an Enter with no list is an ordinary newline.
        await b.type(', ');
        await showing(['size']);
        await b.key('Escape');
        await b.wait(async () => (await listed()).length === 0);
        // Nor may a late reply reopen a dismissed list, which would take this Enter.
        await settle();
        assert.deepEqual(await listed(), []);
        await b.key('Enter');
        await ending('\\note(kind: warn, \n');

        // Nothing ran: the document is still untrusted and its failing setup never fired.
        const final = await state();
        assert.equal(final.trusted, false);
        assert.doesNotMatch(final.diagnostic || '', /must not run/);

        // A command returning a length stands in an option (LANGUAGE §9): the bundled
        // example opens trusted, its page margin is \inset(2), and a changed call recomposes the
        // page from what its Lua now returns.
        // The pages as painted, without the caret and what the canvas draws over them.
        const paint = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('section[data-page]')].map((e)=>{const c=e.cloneNode(true);c.querySelectorAll('[data-native-edit],[data-canvas]').forEach((n)=>n.remove());return e.dataset.page+':'+c.innerHTML}).join('|')`,
            );
        await b.evaluate(`document.querySelector(${jsHook('file.examples')}).click()`);
        await examplesShown(b);
        await b.evaluate(
            `[...document.querySelectorAll(${jsHook('examples.list', ' button')})].find(e=>e.textContent==='Declared commands').click()`,
        );
        await b.wait(async () => (await state()).name === 'Declared commands.litryn');
        await ready();
        assert.equal((await state()).authorized, true, 'the bundled example opens trusted');
        // Trusted, the Lua's 12mm + 2 × 3mm is the margin, and no stand-in is warned.
        assert.equal(await margin(), Math.round((18 / 25.4) * 100) / 100);
        assert.deepEqual((await state()).problems, []);
        const before = await paint();
        const call = (await text()).indexOf('\\inset(2)');
        assert(call > 0);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${call + 7},to:${call + 8},insert:'4'},userEvent:'input.type'})})()`,
        );
        await b.wait(async () => (await text()).includes('margin: \\inset(4)'));
        await ready();
        assert.notEqual(await paint(), before, 'the margin Lua computes recomposed the page');
        assert.equal((await state()).diagnostic || '', '');
        // A command returning a colour stands in a fill (LANGUAGE §9 "Results"): swatch's Lua
        // gives the document's rust for \swatch(true) and an RGB table otherwise, and a changed
        // call repaints its swatch.
        const swatches = async () => {
            const fills = await b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path[data-graphic]')].map(e=>e.getAttribute('fill'))`,
            );
            return [
                fills.filter((f) => f === '#cc471f').length,
                fills.filter((f) => f === '#1e5a8c').length,
            ];
        };
        assert.deepEqual(await swatches(), [1, 1], 'one rust swatch and one blue');
        const warm = (await text()).indexOf('\\swatch(true)');
        assert(warm > 0);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${warm + 8},to:${warm + 12},insert:'false'},userEvent:'input.type'})})()`,
        );
        await b.wait(async () => (await text()).includes('\\swatch(false)'));
        await ready();
        await b.wait(async () => JSON.stringify(await swatches()) === '[0,2]');
        assert.deepEqual((await state()).problems, []);
        // A call in text runs with the graph's: the last paragraph's space before is
        // \inset(0), 12mm, and \inset(2) moves the paragraph 6mm down.
        const lowest = async () =>
            b.evaluate(
                `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;let top=-Infinity;for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2)continue;top=Math.max(top,q(p+56));}return top;})()`,
            );
        const spaced = (await text()).indexOf('\\inset(0)');
        assert(spaced > 0);
        const unspaced = await lowest();
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${spaced + 7},to:${spaced + 8},insert:'2'},userEvent:'input.type'})})()`,
        );
        await b.wait(async () => (await text()).includes('space-before: \\inset(2)'));
        await ready();
        await b.wait(
            async () =>
                Math.round(((await lowest()) - unspaced) * 100) === Math.round((6 / 25.4) * 100),
        );
        assert.deepEqual((await state()).problems, []);

        // A command returning a visual draws (LANGUAGE §9): the Generated report's chart holds
        // \bars, three rectangles its Lua builds, in each of the three figures and, called as its
        // picture, in the overview figure written in the text; an edit of its Lua redraws them
        // all, a result that is no visual is problem 3270 at the call, and Undo draws them again
        // exactly.
        await b.evaluate(`document.querySelector(${jsHook('file.examples')}).click()`);
        await examplesShown(b);
        await b.evaluate(
            `[...document.querySelectorAll(${jsHook('examples.list', ' button')})].find(e=>e.textContent==='Generated report').click()`,
        );
        await b.wait(async () => (await state()).name === 'Generated report.litryn');
        await ready();
        assert.equal((await state()).authorized, true);
        // The SVG paths are in inches, the chart bars, gauges and footer swatches in
        // points. Identify each by its own size, keeping the exact path and fill for Undo.
        const drawings = async () => {
            const paths = await b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')].flatMap((svg,page)=>
                    [...svg.querySelectorAll('path[data-graphic]')].filter(e=>e.getAttribute('fill')&&e.getAttribute('fill')!=='none').map(e=>({page,fill:e.getAttribute('fill'),path:e.getAttribute('d')})))`,
            );
            // Read the rectangle itself. In a narrow window Source can hide the paper.
            return paths.map(({ page, fill, path }) => {
                const [first, , opposite] = path.split(' L ');
                const [, x, y] = first.split(' ');
                const [right, bottom] = opposite.split(' ');
                return {
                    page,
                    fill,
                    path,
                    width: Math.round((right - x) * 72),
                    height: Math.round((bottom - y) * 72),
                };
            });
        };
        const swatch = (d) => d.width === 9 && d.height === 5;
        const gauge = (d) => d.height === 7;
        const bar = (d) => d.width === 43;
        const drawn = await drawings();
        const footers = drawn.filter(swatch);
        const gauges = drawn.filter(gauge);
        const bars = drawn.filter(bar);
        assert.deepEqual(
            footers.map((d) => d.page),
            [0, 1],
            'one footer swatch on each page',
        );
        assert.equal(gauges.length, 3);
        assert.equal(bars.length, 12);
        assert.equal(drawn.length, footers.length + gauges.length + bars.length);
        assert.equal(new Set(drawn.map((d) => d.fill)).size, 1, 'all in river');
        const restored = () =>
            b.wait(async () => JSON.stringify(await drawings()) === JSON.stringify(drawn));
        assert.deepEqual((await state()).problems, []);
        // An edit of the Lua lapses trust until it is granted again (LANGUAGE §9 "Trust").
        const trust = async () => {
            await b.wait(async () => !(await state()).authorized);
            // Trust stands over the pages: a narrow window showing Source alone shows them first.
            const shown = await b.evaluate(
                `document.querySelector(${jsHook('preview.pane')}).getBoundingClientRect().width>0`,
            );
            if (!shown) await closeSourcePane(b);
            await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            if (!shown) await openSourcePane(b);
        };
        // Each edit replaces its text at once, as a paste does: one Undo step (typed, it would be
        // a step a word, EDITOR_APP "Typing and Undo").
        const edit = async (from, to) => {
            assert((await text()).includes(from), from);
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();const at=v.state.doc.toString().indexOf(${JSON.stringify(from)});v.dispatch({changes:{from:at,to:at+${from.length},insert:${JSON.stringify(to)}},userEvent:'input.paste'})})()`,
            );
            await b.wait(async () => (await text()).includes(to));
            await trust();
        };
        await edit('width = 43 * pt', 'width = 20 * pt');
        await ready();
        await b.wait(async () => {
            const now = await drawings();
            return (
                now.length === drawn.length &&
                now.filter((d) => d.width === 20).length === bars.length
            );
        });
        const narrowed = await drawings();
        assert.deepEqual(narrowed.filter(swatch), footers);
        assert.deepEqual(narrowed.filter(gauge), gauges);
        await edit('return doc.group{body = drawn}', 'return 5');
        const report = await text();
        const callAt = Buffer.byteLength(report.slice(0, report.indexOf('{\n  \\bars ') + 4));
        let refused;
        try {
            await b.wait(async () => {
                refused = (await state()).problems;
                return refused.some((p) => p.code === 3270 && p.from === callAt);
            });
        } catch (error) {
            throw Error(`${error.message}: problems ${JSON.stringify(refused)}`);
        }
        // Undo back to the bundled bytes: the bars are drawn exactly as before.
        await click(hook('edit.undo'));
        try {
            await b.wait(async () => (await text()).includes('return doc.group{body = drawn}'));
        } catch (error) {
            const st = await state();
            throw Error(
                `${error.message}: steps ${st.steps} cursor ${st.cursor} text ${JSON.stringify((await text()).slice(callAt - 400, callAt + 200))}`,
            );
        }
        await click(hook('edit.undo'));
        await b.wait(async () => (await text()).includes('width = 43 * pt'));
        assert.equal(
            await text(),
            report
                .replace('return 5', 'return doc.group{body = drawn}')
                .replace('width = 20 * pt', 'width = 43 * pt'),
        );
        // The grant now covers `return 5`, so the bundled bytes are granted once more.
        await trust();
        await ready();
        await restored();
        assert.deepEqual((await state()).problems, []);
        // Each figure's chart shows its finding's count in a frame, `doc.text(count)` given to its
        // string input: Export's preflight reads the graph that composed those pictures, so it
        // reports the document's stories, none blocked.
        await click(hook('export.open'));
        await click(hook('export.preflight'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('export.result')}).textContent.includes("All text is placed")`,
            ),
        );
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('export.error')}).textContent`),
            '',
        );
        await click(hook('export.close'));
        // The call typed in a line of text stands there at its bars' size, one more chart;
        // Undo removes it.
        {
            const from = 'written by hand.';
            assert((await text()).includes(from), from);
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();const at=v.state.doc.toString().indexOf(${JSON.stringify(from)})+${from.length - 1};v.dispatch({changes:{from:at,insert:' \\\\bars'},userEvent:'input.type'})})()`,
            );
            await b.wait(async () => (await text()).includes('written by hand \\bars.'));
            await ready();
            await b.wait(async () => (await drawings()).length === drawn.length + 3);
            const added = await drawings();
            assert.equal(added.filter(bar).length, bars.length + 3);
            assert.deepEqual(added.filter(swatch), footers);
            assert.deepEqual((await state()).problems, []);
            await click(hook('edit.undo'));
            await b.wait(async () => (await text()).includes(from));
            await ready();
            await restored();
        }
        // A shape Lua sets in text stands there as one written there (LANGUAGE §5, §9): each
        // source line's gauge is \section's doc.rectangle, drawn once its Lua has run; taller
        // gauges redraw those three alone, and Undo draws them as before.
        await edit('height = 7 * pt', 'height = 14 * pt');
        await ready();
        await b.wait(async () => {
            const now = await drawings();
            return (
                now.length === drawn.length &&
                now.filter((d) => d.height === 14).length === gauges.length
            );
        });
        const taller = await drawings();
        assert.deepEqual(taller.filter(swatch), footers);
        assert.deepEqual(taller.filter(bar), bars);
        assert.deepEqual((await state()).problems, []);
        await click(hook('edit.undo'));
        await b.wait(async () => (await text()).includes('height = 7 * pt'));
        await trust();
        await ready();
        await restored();
        // A generated figure is \figure (LANGUAGE §9): doc.figure takes its options, so a
        // `kind` counts apart and the Outline lists each figure as a plate; Undo lists figures.
        // Figures is a closed group under the headings: opened, it lists each figure. The left
        // panel is a drawer in this window: Window › Outline shows it on its Outline tab.
        await click(hook('outline.toggle'));
        await click(`${hook('outline.entry')}[data-test-key="figures"] .kit-tree__disclosure`);
        const outlined = () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('outline.entry')})].map((e)=>e.textContent.replace(/\\s+/g,' ').trim())`,
            );
        try {
            await b.wait(async () => (await outlined()).some((e) => e.includes('Figure 3')));
        } catch (error) {
            throw Error(`${error.message}: outlined ${JSON.stringify(await outlined())}`);
        }
        await edit(
            "doc.figure({id = 'fig-' .. key,",
            "doc.figure({id = 'fig-' .. key, kind = 'plate',",
        );
        await ready();
        await b.wait(async () => {
            const now = await outlined();
            // The overview, a figure written in the text, now counts alone: Figure 1 (the group's
            // own row, Figures, is not one).
            const figures = now.filter((e) => /^Figure \d/.test(e));
            return (
                now.some((e) => e.includes('Plate 3')) &&
                figures.length === 1 &&
                figures[0].includes('Figure 1')
            );
        });
        await click(hook('edit.undo'));
        await b.wait(
            async () =>
                (await text()) ===
                report
                    .replace('return 5', 'return doc.group{body = drawn}')
                    .replace('width = 20 * pt', 'width = 43 * pt'),
        );
        await trust();
        await ready();
        await b.wait(async () => (await outlined()).some((e) => e.includes('Figure 4')));
        assert.deepEqual((await state()).problems, []);
    });
    console.log(
        "PASS source completion offers declared commands, inputs and choices before trust; a Lua-valued margin stands in as an inch with warning 4010 before trust and follows its call once trusted, as a Lua-valued fill and a paragraph's space do; a Lua-drawn chart follows its Lua, refuses a result that is no visual at the call, and returns exactly on Undo; its call stands as a figure picture and in a line of text; its footer swatches stay unchanged and a shape its Lua sets in text redraws alone; a generated figure counts by its kind",
    );
} finally {
    await app.close();
    await fs.rm(scratch, { recursive: true, force: true });
}
