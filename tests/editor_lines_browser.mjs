// Text lines as lines in the running editor (LANGUAGE_12 §5), through visible UI and real input
// only. The Lines example opens from the gallery: its caption's dashed strike (the style `cut`) is
// one rust rule per dash, its overline the `hairline` line in ink. Styles → Edit style sets cut's
// Strike to `(paint: ink, width: 0.5pt)`, writing that line in place, one Undo step, and the strike
// is one solid ink rule; a spelling that is no value is refused with Source unchanged. The
// caption's outlined word (the style `outlined`) strokes each glyph in rust, half a point wide on
// the page; Styles sets its Text stroke to `(paint: ink, width: 1pt)`, one Undo step, and a
// Boolean, which a stroke does not take, is refused. On the second page each edge of a rounded box
// runs along its corners' arcs, and the frame inspector adds the note's left edge, its own run
// between two arc middles, one Undo step. Every step checks the exact source bytes.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { clickExample, withEditorBrowser } from './editor_browser_driver.mjs';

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
                  path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
const example = await fs.readFile('examples/lines.litryn', 'utf8');
const cut = '\\style(cut, strike: (paint: rust, width: 0.75pt, dash: [2pt, 1pt]))';
assert(example.includes(cut));
const outlined =
    '\\style(outlined, color: sand, text-stroke: (paint: rust, width: 0.5pt, join: round))';
assert(example.includes(outlined));
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector('#diagnostics').textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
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
        // A select changed with the keyboard, as a person does.
        const choose = async (selector, value) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&[...e.options].some(o=>o.value===${JSON.stringify(value)})})()`,
                ),
            );
            const index = await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.focus();return [...e.options].findIndex(o=>o.value===${JSON.stringify(value)})})()`,
            );
            await b.key('Home');
            for (let i = 0; i < index; i++) await b.key('ArrowDown');
            await b.key('Tab');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
                ),
            );
        };
        const fill = async (selector, value) => {
            await click(selector);
            await b.key('a', ['Control']);
            await b.type(value);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
                ),
            );
        };
        const said = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)})?.textContent??''`);
        // The page's text rules in a paint: their [left, right] in page units.
        const rules = (fill) =>
            b.evaluate(
                `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('path[data-rule]')].filter(e=>e.getAttribute('fill')===${JSON.stringify(fill)}).map(e=>e.getAttribute('data-rule').split(' ').map(Number)).map(v=>[v[3],v[5]])`,
            );
        // The canvas paint's text-strokes: each stroked glyph's that has ink (a space has none).
        const strokes = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector('#native-frame').contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.stroke&&g.ink).map(g=>g.stroke)})()`,
            );
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector('[data-command=new]')&&!!document.querySelector('#native-frame')?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await b.wait(() => b.evaluate(`!!document.querySelector('#diagnostics')?.textContent`));
        await ready();

        stage = "the Lines example's dashed strike is one rust rule per dash";
        await click('details.app-menu:first-of-type summary');
        await click('[data-command=examples]');
        await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
        await clickExample(b, 'Lines');
        await until(example);
        // Rust: the underline drawn as a line, then the strike's dashes, 2pt on and 1pt off.
        const rust = await rules('#b45028');
        assert(rust.length > 4, `the underline and the dashes: ${JSON.stringify(rust)}`);
        const pt = 2 ** 32 / 72;
        const dashes = rust.slice(1);
        for (let i = 1; i < dashes.length; i++)
            assert(
                Math.abs(dashes[i][0] - dashes[i - 1][1] - pt) < 4,
                `a 1pt gap before dash ${i}`,
            );
        assert(
            dashes.slice(0, -1).every(([l, r]) => Math.abs(r - l - 2 * pt) < 4),
            'each dash 2pt long but the last',
        );
        const ink = (await rules('#202834')).length;
        assert.equal(ink, 2, 'the hairline overline, broken over two lines');

        stage = "Styles sets cut's strike to a solid ink line, one Undo step";
        await click('#styles-open');
        await choose('#publishing-declaration', 'cut');
        await choose('#publishing-declaration-field', 'strike');
        await fill('#publishing-declaration-text', '(paint: ink, width: 0.5pt)');
        const solid = example.replace(cut, '\\style(cut, strike: (paint: ink, width: 0.5pt))');
        const step = (await state()).cursor;
        await click('#publishing-declaration-apply');
        await until(solid);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        assert.equal((await rules('#b45028')).length, 1, 'only the underline is rust');
        assert.equal((await rules('#202834')).length, 3, 'the overline and one solid strike');

        stage = 'a spelling that is no value is refused and changes nothing';
        await fill('#publishing-declaration-text', '(paint: ink; width: 1pt)');
        await click('#publishing-declaration-apply');
        await b.wait(async () => (await said('#publishing-action-error')).length > 0);
        assert.equal(await source(), solid);
        assert.equal((await state()).cursor, step + 1);
        await click('#styles-close');
        await click('[data-command=undo]');
        await until(example);
        assert.equal((await state()).cursor, step);
        assert.deepEqual(await rules('#b45028'), rust, 'the dashes again, exactly');

        stage = "the outlined word strokes each glyph in rust; Styles sets outlined's text-stroke";
        // "an outlined word": fourteen glyphs, each pen half a point on the page.
        const before = await strokes();
        assert.equal(before.length, 14, JSON.stringify(before));
        assert(
            before.every(
                (s) =>
                    s.color === '#b45028' &&
                    s.join === 'round' &&
                    Math.abs(s.width - 0.5 / 72) < 1e-9,
            ),
            JSON.stringify(before[0]),
        );
        await click('#styles-open');
        await choose('#publishing-declaration', 'outlined');
        await choose('#publishing-declaration-field', 'text-stroke');
        await fill('#publishing-declaration-text', '(paint: ink, width: 1pt)');
        const inked = example.replace(
            outlined,
            '\\style(outlined, color: sand, text-stroke: (paint: ink, width: 1pt))',
        );
        await click('#publishing-declaration-apply');
        await until(inked);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        const after = await strokes();
        assert.equal(after.length, before.length);
        assert(
            after.every(
                (s) =>
                    s.color === '#202834' &&
                    s.join === 'miter' &&
                    Math.abs(s.width - 1 / 72) < 1e-9,
            ),
            JSON.stringify(after[0]),
        );
        await fill('#publishing-declaration-text', 'true');
        await click('#publishing-declaration-apply');
        await b.wait(async () => (await said('#publishing-action-error')).length > 0);
        assert.equal(await source(), inked);
        await click('#styles-close');
        await click('[data-command=undo]');
        await until(example);
        assert.deepEqual(await strokes(), before, 'the rust strokes again, exactly');

        stage = "a rounded panel's edges run along its arcs; the frame inspector adds an edge";
        // The second page's open edge runs (LANGUAGE_12 §12): each curve is an arc, whole where a
        // run turns a rounded corner and half where it stops at the arc's middle. The first page
        // strokes nothing open with curves.
        const runs = (stroke) =>
            b.evaluate(
                `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('svg.page path[data-graphic]')].filter(e=>e.getAttribute('fill')==='none'&&e.getAttribute('stroke')===${JSON.stringify(stroke)}&&/ C /.test(e.getAttribute('d'))&&!/Z/.test(e.getAttribute('d'))).map(e=>e.getAttribute('d'))`,
            );
        const curves = (d) => d.split(' C ').length - 1;
        // The aside's paragraph box adds a rust top and an ink bottom, each with one half arc: its
        // other corners are square.
        const whole = async (stroke) => (await runs(stroke)).filter((d) => curves(d) === 2);
        const panel = await whole('#b45028');
        assert.equal(panel.length, 1, JSON.stringify(panel));
        assert.equal((await runs('#b45028')).length, 2);
        // The panel's 3pt rust top, centred: from the middle of its 6mm top-left arc, 20mm less
        // 6mm over the square root of two from the page's corner on each axis, to the top-right's.
        const middle = (20 - 6 / Math.SQRT2) / 25.4;
        const [x0, y0] = panel[0].slice(2).split(' ').map(Number);
        assert(
            Math.abs(x0 - middle) < 1e-8 && Math.abs(y0 - middle) < 1e-8,
            `the top starts at its arc's middle: ${panel[0]}`,
        );
        assert.equal(curves(panel[0]), 2, 'two half arcs');
        // Ink: the panel's hairline bottom, the note's top and bottom, the bracket's three edges;
        // the aside's bottom, from its one rounded corner's middle.
        const inkRuns = await runs('#202834');
        assert.equal(inkRuns.length, 5, JSON.stringify(inkRuns));
        assert.equal(inkRuns.filter((d) => curves(d) === 2).length, 4, JSON.stringify(inkRuns));
        const note = '    stroke: (top: hairline, bottom: hairline)){The sand panel';
        assert(example.includes(note));
        if (!(await b.evaluate('document.querySelector("#publishing-panel").hidden')))
            await click('#publishing-toggle');
        await click('#publishing-toggle');
        if (!(await b.evaluate('document.querySelector("#publication-advanced").open')))
            await click('#publication-advanced>summary');
        // The note's frame holds its own text, the story `@note`, whose frames the choice lists.
        await choose('#publishing-story', '@note');
        await choose('#publishing-frame', 'note');
        await choose('#publishing-frame-edge', 'left');
        // A paint choice writes on each change, so it is set once, as a click in its list does
        // (arrowing through it would write every paint on the way).
        const paintChoice = '#publishing-frame-edge-paint';
        await b.wait(() =>
            b.evaluate(
                `(()=>{const e=document.querySelector('${paintChoice}');return !!e&&!e.disabled&&[...e.options].some(o=>o.value==='rust')})()`,
            ),
        );
        await b.evaluate(
            `(()=>{const e=document.querySelector('${paintChoice}');e.value='rust';e.dispatchEvent(new Event('change',{bubbles:true}));})()`,
        );
        const left = example.replace(
            note,
            '    stroke: (top: hairline, bottom: hairline, left: rust)){The sand panel',
        );
        await until(left);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        const ruled = await whole('#b45028');
        assert.equal(ruled.length, 2, JSON.stringify(ruled));
        assert(ruled.includes(panel[0]), 'the panel unchanged; the left edge from arc to arc');
        await click('[data-command=undo]');
        await until(example);
        assert.deepEqual(await whole('#b45028'), panel, 'the panel alone again');
        assert.deepEqual(b.errors, []);

        stage = "a named corner record changed for every reader rounds the aside's box";
        // The aside's paragraph box reads its corner, edges and inset as records named with \let
        // (LANGUAGE_12 §3); the shared values panel changes `soft` where the \let writes it.
        const soft = 'soft: (top-left: 3mm, bottom-right: 3mm)';
        assert(example.includes(soft));
        const row = '#shared-values [data-shared-value="soft"]';
        await b.wait(async () =>
            (
                await b.evaluate(`document.querySelector(${JSON.stringify(row)})?.textContent??''`)
            ).includes('soft = (top-left: 3mm, bottom-right: 3mm)'),
        );
        await click(`${row} input`);
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(row + ' input')});e.value='(top-left: 3mm, top-right: 3mm, bottom-right: 3mm)';})()`,
        );
        await click(`${row} button`);
        const rounder = example.replace(
            soft,
            'soft: (top-left: 3mm, top-right: 3mm, bottom-right: 3mm)',
        );
        await until(rounder);
        // Its rust top now runs from one arc's middle to the other's: two half arcs.
        await b.wait(async () => (await whole('#b45028')).length === 2);
        assert.deepEqual((await whole('#b45028'))[0], panel[0], 'the panel unchanged');
        await click('[data-command=undo]');
        await until(example);
        assert.deepEqual(await whole('#b45028'), panel, 'the aside square at its top-right again');
        assert.deepEqual(b.errors, []);
        console.log(
            "PASS text lines: the Lines example's dashed strike is one rule per dash; Styles " +
                "sets cut's strike to a solid ink line, one Undo step; a spelling that is no " +
                "value is refused; the outlined word's text-stroke is set the same way; edges " +
                "run along rounded corners' arcs, and the frame inspector adds one; a named corner " +
                'record changed for every reader rounds a paragraph box',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
