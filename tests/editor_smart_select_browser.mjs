// The Text tool reaches objects too (EDITOR_APP "One tool for text and objects"): a click on text
// over a background box places the caret; a box not chosen shows nothing until pointed at, then a
// thin outline and the move cursor; a click on the box outside the text frame chooses the box and
// a press there moves it in the same press, the Text tool kept; Alt with the click chooses the box
// behind the text; Escape in the frame's text chooses the
// frame and Enter goes back into its text; a picture placed over the text is chosen by a click on
// it. Shapes drawn into text (EDITOR_APP "Objects in text") show nothing until pointed at or chosen, a line
// only its two end grips chosen; in Write and with the Text tool in Design a press on one's edge
// chooses it and the same press moves it, its paint following, one Undo step with no blink; once
// chosen its grips size it, the arrows move it, and Escape or a click in text gives the caret back;
// a click on text inside an unfilled shape not chosen places the caret; an object standing in its
// line follows the pointer with the drop caret. argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    queriesQuiet,
    awaitShownPage,
    awaitPublication,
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
const river = path.resolve('examples/resources/river.png');
// Shapes drawn into text: a rectangle, an ellipse and a line standing free below the paragraphs,
// an unfilled frame drawn over the third paragraph's words, and an unfilled rectangle standing in
// its line, the word before it ending against it.
const inText =
    '\\paginate(text){Harbour boats rock against the quay, and gulls wheel over the masts.\n\n' +
    'A second paragraph of the harbour.\n\n' +
    '\\rectangle(anchor: free, x: 72pt, y: 175.5pt, width: 108pt, height: 72pt)' +
    '\\ellipse(anchor: free, x: 252pt, y: 175.5pt, width: 108pt, height: 72pt)' +
    '\\line(anchor: free, x: 72pt, y: 355.5pt, to: (x: 144pt, y: 36pt))' +
    '\\rectangle(anchor: free, x: -4pt, y: -4pt, width: 216pt, height: 40pt)' +
    'A third paragraph, its first words under an unfilled frame drawn over them, ' +
    'and a box\\rectangle(width: 36pt, height: 18pt) standing in its line.}\n';
const [RECT, ELLIPSE, LINE, COVER, INLINE] = [0, 1, 2, 3, 4].map((n) => `text ${n}`);
// A filled box, painted first; a text frame inside it, painted above it.
const page =
    '\n\\page(width: 8.5in, height: 11in){\n' +
    '  \\rectangle(x: 1in, y: 1in, width: 5in, height: 3in, fill: yellow)\n' +
    '  \\frame(x: 1.5in, y: 1.5in, width: 4in, height: 1.5in){Harbour boats rock against the quay.}\n' +
    '}\n';
let stage = 'start';

// The journey's second document: shapes drawn into text, in Design and in Write.
async function shapesInText(b, { source, ready, toolIs, caret, at }) {
    // Runs `fn` in the window with the page frame and `args`; it stands alone.
    const run = (fn, ...args) =>
        b.evaluate(
            `(${fn})(document.querySelector(${jsHook('preview.frame')}),...${JSON.stringify(args)})`,
        );
    const state = () =>
        b.evaluate(
            `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
        );
    // The window box of object `key`'s own paint, its geometry's (a browser's client box may
    // count the stroke's corners).
    const painted = (key) =>
        run((f, key) => {
            const g = f.contentDocument.querySelector(`svg.page g[data-object="${key}"]`);
            const m = g?.getScreenCTM();
            if (!g || !m) return null;
            const o = f.getBoundingClientRect(),
                b = g.getBBox();
            const at = (x, y) => new DOMPoint(x, y).matrixTransform(m);
            const [p, q] = [at(b.x, b.y), at(b.x + b.width, b.y + b.height)];
            const [x, y] = [Math.min(p.x, q.x), Math.min(p.y, q.y)];
            return {
                x: o.x + x,
                y: o.y + y,
                width: Math.abs(q.x - p.x),
                height: Math.abs(q.y - p.y),
            };
        }, key);
    // What the canvas shows of object `key`: a box seen (its handle's or the chosen outline), the
    // widest such stroke on screen in pixels, a line's own outline seen, and the grips that show.
    const marks = (key) =>
        run((f, key) => {
            const d = f.contentDocument,
                w = f.contentWindow;
            const l = d.querySelector(
                `[data-publishing-free="${key}"],[data-publishing-in-text="${key}"]`,
            );
            const seen = (e) => {
                const s = w.getComputedStyle(e);
                return (
                    s.visibility !== 'hidden' &&
                    s.display !== 'none' &&
                    Number(s.strokeOpacity) > 0 &&
                    s.stroke !== 'none' &&
                    !/transparent|rgba\(.*,\s*0\)/.test(s.stroke)
                );
            };
            const px = (e) => {
                const s = w.getComputedStyle(e),
                    m = e.getScreenCTM();
                const n = parseFloat(s.strokeWidth);
                return s.vectorEffect === 'non-scaling-stroke' ? n : n * Math.hypot(m.a, m.b);
            };
            const boxes = [
                ...(l ? l.querySelectorAll('rect:not([data-grip])') : []),
                ...d.querySelectorAll(`rect[data-chosen-in-text="${key}"]`),
            ].filter(seen);
            const grips = l
                ? [...l.querySelectorAll('[data-grip]')].filter((g) => {
                      const s = w.getComputedStyle(g);
                      return s.visibility !== 'hidden' && s.display !== 'none';
                  })
                : [];
            return {
                handle: !!l,
                box: boxes.length > 0,
                width: Math.max(0, ...boxes.map(px)),
                line: !!l && [...l.querySelectorAll('[data-line-outline]')].some(seen),
                grips: grips.length,
            };
        }, key);
    // The cursor shown at window point `p`, over the page frame.
    const cursorAt = (p) =>
        run((f, p) => {
            const o = f.getBoundingClientRect();
            const e = f.contentDocument.elementFromPoint(p.x - o.x, p.y - o.y);
            return e ? f.contentWindow.getComputedStyle(e).cursor : null;
        }, p);
    const grip = (key, name) =>
        run(
            (f, key, name) => {
                const g = f.contentDocument.querySelector(
                    `[data-publishing-free="${key}"] [data-grip="${name}"]`,
                );
                if (!g) return null;
                const o = f.getBoundingClientRect(),
                    r = g.getBoundingClientRect();
                return { x: o.x + r.x + r.width / 2, y: o.y + r.y + r.height / 2 };
            },
            key,
            name,
        );
    // Each animation frame's left of object `key`'s paint, from now until `stopTrack`.
    const track = (key) =>
        run((f, key) => {
            window.__track = [];
            const step = () => {
                if (!window.__track) return;
                const g = f.contentDocument.querySelector(`svg.page g[data-object="${key}"]`);
                const o = f.getBoundingClientRect();
                window.__track.push(g ? Math.round(o.x + g.getBoundingClientRect().x) : null);
                requestAnimationFrame(step);
            };
            requestAnimationFrame(step);
            return true;
        }, key);
    const stopTrack = () =>
        b.evaluate(`(()=>{const t=window.__track;delete window.__track;return t})()`);
    const handleFocused = () =>
        run((f) => !!f.contentDocument.activeElement?.closest('[data-publishing-free]'));
    // The n-th free object's written place and size.
    const free = async (n) => {
        const calls = [
            ...(await source()).matchAll(
                /\\(?:rectangle|ellipse|line)\(anchor: free, x: ([^,]+), y: ([^,)]+)(?:, width: ([^,]+), height: ([^)]+))?/g,
            ),
        ];
        const [, x, y, width, height] = calls[n] ?? [];
        return { x, y, width, height };
    };
    const leftEdge = (r, outside = 0) => ({ x: r.x - outside, y: r.y + r.height / 2 });
    const by = (p, dx, dy) => ({ x: p.x + dx, y: p.y + dy });
    const steps = async () => (await state()).cursor;
    // A press at `from` held to `to` through the half-way point; the release is the caller's.
    const holdTo = async (from, to) => {
        await b.hold(from);
        await b.holdMove(by(from, (to.x - from.x) / 2, (to.y - from.y) / 2));
        await b.holdMove(to);
    };
    const pause = (ms) => new Promise((r) => setTimeout(r, ms));
    // A wait that failed, with what the canvas showed of object `key` and where the keyboard was.
    const shownFor = (key) => async (error) => {
        const keyboard = await run((f) => ({
            active: f.contentDocument.activeElement?.localName ?? null,
            caret: f.contentWindow.litrynPreview?.selectionState()?.nativeSelection ?? null,
        }));
        throw Error(`${error.message}: ${JSON.stringify({ shown: await marks(key), keyboard })}`);
    };

    const file = path.join(process.env.TMPDIR ?? '/tmp', 'shapes-in-text.litryn');
    await fs.writeFile(file, inText);
    await b.files(hook('file.open-input'), [file]);
    await b.wait(async () => (await source()) === inText);
    await ready();
    await b.wait(async () => !!(await painted(INLINE)));

    stage = 'in Design with Select, objects in text not chosen show no box and no grip';
    await b.clickElement(hook('view.workspace-design'));
    await b.clickElement(hook('tool.select'));
    await toolIs(jsHook('tool.select'));
    await queriesQuiet(b);
    await b.wait(async () => (await marks(INLINE)).handle && (await marks(LINE)).handle);
    for (const key of [RECT, ELLIPSE, LINE, COVER, INLINE]) {
        const shown = await marks(key);
        assert.deepEqual(
            [shown.box, shown.line, shown.grips],
            [false, false, 0],
            `${key} shows nothing: ${JSON.stringify(shown)}`,
        );
    }

    stage = 'a line chosen with Select shows its two end grips, never a box';
    const drawn = await painted(LINE);
    await b.click(drawn.x + drawn.width / 2, drawn.y + drawn.height / 2);
    await b.wait(async () => (await marks(LINE)).grips === 2);
    await pause(300);
    assert.equal((await marks(LINE)).box, false, 'no box round the line');

    stage = 'in Write, a click on text inside an unfilled shape not chosen places the caret';
    await b.clickElement(hook('view.workspace-write'));
    await queriesQuiet(b);
    await ready();
    const cover = await painted(COVER);
    await b.click(cover.x + cover.width * 0.3, cover.y + cover.height * 0.45);
    await b.wait(caret);
    assert.equal((await marks(COVER)).grips, 0, 'the frame over the words is not chosen');
    assert.equal(await source(), inText, 'nothing moved');

    stage = 'in Write, pointed at, a shape in text shows one thin outline and the move cursor';
    let rect = await painted(RECT);
    const edge = leftEdge(rect, -0.5);
    await b.move(rect.x - 40, rect.y - 40);
    await b.move(edge.x, edge.y);
    await b.wait(async () => (await marks(RECT)).box);
    const pointed = await marks(RECT);
    assert.equal(pointed.grips, 0, 'no grips while only pointed at');
    assert(pointed.width <= 1.5, `a thin outline (${pointed.width}px)`);
    assert.equal(await cursorAt(edge), 'move', 'the move cursor');
    assert.equal((await marks(ELLIPSE)).box, false, 'the ellipse shows nothing');

    stage = 'in Write, a press beside a shape’s edge chooses it and the same press moves it';
    const before = await steps();
    const from = leftEdge(rect, 2);
    const to = by(from, 64, 24);
    await holdTo(from, to);
    const mid = await painted(RECT);
    assert(mid.x > rect.x + 40, `its own paint follows the pointer (${rect.x} → ${mid.x})`);
    await track(RECT);
    await b.release(to);
    await b.wait(async () => (await free(0)).x !== '72pt');
    await ready();
    await pause(200);
    const frames = await stopTrack();
    assert(
        frames.every((x) => x !== null && x > rect.x + 40),
        `the paint never goes back or out while the page is drawn anew: ${frames.join(' ')}`,
    );
    assert.equal(await steps(), before + 1, 'one Undo step');
    await b.wait(async () => (await marks(RECT)).grips === 8);
    assert.equal((await marks(RECT)).grips, 8, 'chosen, its grips show');

    stage = 'in Write, an arrow moves the chosen shape, one Undo step';
    const placed = await free(0);
    await b.wait(handleFocused);
    await b.key('ArrowRight');
    await b.wait(async () => (await free(0)).x !== placed.x);
    assert.equal((await free(0)).y, placed.y, 'across only');
    assert.equal(await steps(), before + 2, 'one Undo step');
    await ready();

    stage = 'in Write, a grip sizes the chosen shape';
    await b.wait(async () => !!(await grip(RECT, 'se')));
    const corner = await grip(RECT, 'se');
    await b.drag(corner, by(corner, 30, 20));
    await b.wait(async () => (await free(0)).width !== '108pt');
    await ready();

    stage = 'Escape gives the text its caret back';
    await b.wait(handleFocused).catch(shownFor(RECT));
    await b.key('Escape');
    await b.wait(async () => (await marks(RECT)).grips === 0).catch(shownFor(RECT));
    await b.wait(caret).catch(shownFor(RECT));
    assert.equal(await handleFocused(), false, 'the handle has the keyboard no more');

    stage =
        'once chosen, an unfilled shape is pressed anywhere inside, and a click in text gives the caret back';
    const over = await painted(COVER);
    await b.click(over.x + over.width / 2, over.y + 0.5);
    await b.wait(async () => (await marks(COVER)).grips === 8).catch(shownFor(COVER));
    const inside = { x: over.x + over.width * 0.3, y: over.y + over.height * 0.45 };
    await b.drag(inside, by(inside, 0, 30));
    await b.wait(async () => (await free(3)).y !== '-4pt').catch(shownFor(COVER));
    await ready();
    const words = await at(1.5, 1.1);
    await b.click(words.x, words.y);
    await b.wait(async () => (await marks(COVER)).grips === 0).catch(shownFor(COVER));
    await b.wait(caret).catch(shownFor(COVER));

    stage = 'in Design with the Text tool, a press on an ellipse’s edge moves it';
    await b.clickElement(hook('view.workspace-design'));
    await b.clickElement(hook('tool.text'));
    await toolIs(jsHook('tool.text'));
    await queriesQuiet(b);
    const ellipse = await painted(ELLIPSE);
    const rim = leftEdge(ellipse, -0.5);
    await holdTo(rim, by(rim, 40, 40));
    const moving = await painted(ELLIPSE);
    assert(moving.y > ellipse.y + 20, 'its own paint follows the pointer');
    await b.release(by(rim, 40, 40));
    await b.wait(async () => (await free(1)).x !== '252pt');
    await ready();
    assert.equal(
        await b.evaluate(
            `document.querySelector(${jsHook('tool.text')}).getAttribute('aria-pressed')`,
        ),
        'true',
        'the Text tool stays',
    );

    stage = 'with the Text tool, a line in text is pressed beside its stroke';
    const run2 = await painted(LINE);
    const along = { x: run2.x + run2.width / 2, y: run2.y + run2.height / 2 + 3 };
    await b.drag(along, by(along, 0, 40));
    await b.wait(async () => (await free(2)).y !== '355.5pt');
    await ready();

    stage =
        'with the Text tool, about a hollow box in its line a glyph is the text’s, the rest the box’s';
    // In the four pixels about the unfilled box's stroke: a press on the glyphs of the word ending
    // against its left edge places the caret, one inside the box, where no glyph stands, chooses it.
    const hollow = await painted(INLINE);
    const low = hollow.y + hollow.height - 4;
    const chosenHollow = () =>
        run(
            (f, key) =>
                f.contentDocument.activeElement?.closest('[data-publishing-in-text]')?.dataset
                    .publishingInText === key,
            INLINE,
        );
    await b.move(hollow.x - 2, low);
    await b.wait(async () => (await cursorAt({ x: hollow.x - 2, y: low })) === 'text');
    await b.click(hollow.x - 2, low);
    await b.wait(caret).catch(shownFor(INLINE));
    await pause(300);
    assert.equal(await chosenHollow(), false, 'the box is not chosen by a press on the word');
    await b.click(hollow.x + 2, low);
    await b.wait(chosenHollow).catch(shownFor(INLINE));
    await b.key('Escape');
    await b.wait(caret).catch(shownFor(INLINE));

    stage = 'an object standing in its line follows the pointer with the drop caret';
    const inline = await painted(INLINE);
    const start = leftEdge(inline, -0.5);
    const written = await source();
    // The caret placed in the words after it: the press hides it at once, before the object is
    // read, and the status bar then gives the object's hint.
    await b.click(inline.x + inline.width + 30, inline.y + inline.height / 2);
    await b.wait(() => run((f) => !!f.contentWindow.litrynCaret.state()));
    await b.hold(start);
    const caretShown = await run(
        (f) =>
            new Promise((r) =>
                requestAnimationFrame(() =>
                    requestAnimationFrame(() => r(f.contentWindow.litrynCaret.state())),
                ),
            ),
    );
    assert.equal(caretShown, null, 'the press hides the caret at once');
    await b.wait(() =>
        b.evaluate(
            `document.querySelector(${jsHook('status.hint')}).textContent.includes('another place in the text')`,
        ),
    );
    await b.holdMove(by(start, 20, 0));
    await b.holdMove(by(start, -120, 0));
    const carried = await painted(INLINE);
    assert(carried.x < inline.x - 60, `its own paint follows (${inline.x} → ${carried.x})`);
    await b.wait(() => run((f) => !!f.contentDocument.querySelector('[data-native-edit=drop]')));
    await b.release(by(start, -120, 0));
    await b.wait(async () => (await source()) !== written);
    assert(
        !(await source()).includes('a box\\rectangle(width: 36pt'),
        'its call moved to the drop caret',
    );
}

try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const preview = `${frame}.contentWindow.litrynPreview`;
        const source = async () =>
            Buffer.from(
                (
                    await b.evaluate(
                        `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
                    )
                ).source,
                'base64',
            ).toString();
        const ready = () => awaitPublication(b);
        // Page 1's point (x, y) in inches, on screen.
        const at = (x, y) =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),o=f.getBoundingClientRect(),m=s.getScreenCTM();return{x:o.x+m.a*${x}+m.c*${y}+m.e,y:o.y+m.b*${x}+m.d*${y}+m.f}})()`,
            );
        const textTool = jsHook('tool.text');
        const textToolPressed = () =>
            b.evaluate(`document.querySelector(${textTool}).getAttribute('aria-pressed')`);
        const selectTool = jsHook('tool.select');
        const toolIs = (selector) =>
            b.wait(() =>
                b.evaluate(
                    `document.querySelector(${selector}).getAttribute('aria-pressed')==='true'`,
                ),
            );
        // The kind the Select tool has chosen, by its handle's name ("rectangle", "Image", ...).
        const chosen = () =>
            b.evaluate(
                `${frame}.contentDocument.querySelector('[data-publishing-object][aria-pressed="true"]')?.getAttribute('aria-label').split(/[ .]/)[0]??null`,
            );
        const caret = () =>
            b.evaluate(`${preview}?.selectionState().nativeSelection?.collapsed===true`);
        const clickAt = async (x, y, modifiers = []) => {
            const p = await at(x, y);
            await b.click(p.x, p.y, { modifiers });
        };
        const toText = async () => {
            await b.clickElement(hook('tool.text'));
            await toolIs(textTool);
            await queriesQuiet(b);
        };

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await awaitShownPage(b);
        await ready();
        const file = path.join(process.env.TMPDIR ?? '/tmp', 'smart-select.litryn');
        await fs.writeFile(file, page);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await source()) === page);
        await ready();
        await b.clickElement(hook('view.workspace-design'));
        await toText();

        stage = 'a click on text over the box places the caret';
        await clickAt(1.7, 1.62);
        await b.wait(caret);
        assert.equal(await textToolPressed(), 'true', 'the Text tool stays');

        stage = 'a click between the lines of the frame, over the box, stays the text’s';
        await clickAt(3, 2.6);
        await new Promise((r) => setTimeout(r, 300));
        assert.equal(await textToolPressed(), 'true', 'the Text tool stays');
        assert.equal(await chosen(), null, 'nothing is chosen');

        stage =
            'a box on the page not chosen shows nothing; pointed at, a thin outline and the move cursor';
        const box = `${frame}.contentDocument.querySelector('[data-publishing-object]:not([data-publishing-frame])')`;
        // Whether the box's handle shows its outline, and how many of its grips show.
        const boxShown = () =>
            b.evaluate(
                `(()=>{const l=${box},w=l.ownerDocument.defaultView,r=l.querySelector('[data-outline]');return{outline:Number(w.getComputedStyle(r).strokeOpacity)>0,grips:[...l.querySelectorAll('[data-grip],[data-publishing-resize]')].filter((g)=>w.getComputedStyle(g).visibility!=='hidden').length}})()`,
            );
        await b.wait(() => b.evaluate(`!!${box}`));
        assert.deepEqual(await boxShown(), { outline: false, grips: 0 }, 'nothing drawn');
        const onBox = await at(1.2, 3.6);
        await b.move(onBox.x, onBox.y);
        await b.wait(async () => (await boxShown()).outline);
        assert.equal((await boxShown()).grips, 0, 'no grips while only pointed at');
        assert.equal(
            await b.evaluate(
                `(()=>{const f=${frame},o=f.getBoundingClientRect(),e=f.contentDocument.elementFromPoint(${onBox.x}-o.x,${onBox.y}-o.y);return f.contentWindow.getComputedStyle(e).cursor})()`,
            ),
            'move',
            'the move cursor',
        );

        stage = 'a click on the box outside the frame chooses the box, the Text tool kept';
        await clickAt(1.2, 3.6);
        await b.wait(async () => (await chosen()) === 'rectangle');
        assert.equal(await textToolPressed(), 'true', 'the Text tool stays');
        assert.equal(await caret(), false, 'the caret is gone');
        await b.wait(async () => (await boxShown()).grips > 1);

        stage =
            'with the Text tool, a press on the box moves it in the same press, its paint following';
        const painting = () =>
            b.evaluate(
                `${frame}.contentDocument.querySelector('svg.page path[data-graphic]').getBoundingClientRect().x`,
            );
        await toText();
        const left = await painting();
        const pressAt = await at(1.2, 3.7),
            dropAt = await at(1.45, 3.7);
        await b.hold(pressAt);
        await b.holdMove(await at(1.3, 3.7));
        await b.holdMove(dropAt);
        assert((await painting()) > left + 10, 'its own paint follows the pointer');
        await b.release(dropAt);
        await b.wait(async () => (await source()) !== page);
        assert.doesNotMatch(await source(), /rectangle\(x: 1in, y: 1in/, 'the box moved');
        await ready();
        assert.equal(await textToolPressed(), 'true', 'the Text tool stays');
        await b.reveal(hook('edit.undo'));
        await b.clickElement(hook('edit.undo'));
        await b.wait(async () => (await source()) === page);
        await ready();

        stage = 'Alt with a click in the frame chooses the box behind the text';
        await toText();
        await clickAt(3, 2.6, ['Alt']);
        await b.wait(async () => (await chosen()) === 'rectangle');
        assert.equal(await textToolPressed(), 'true', 'the Text tool stays');

        stage = 'Escape in the frame’s text chooses the frame';
        await toText();
        await clickAt(1.7, 1.62);
        await b.wait(caret);
        await b.key('Escape');
        await toolIs(selectTool);
        await b.wait(async () => (await chosen()) === 'Text');
        await b.wait(() =>
            b.evaluate(
                `${frame}.contentDocument.activeElement?.matches('[data-publishing-frame]')===true`,
            ),
        );

        stage = 'Enter on the chosen frame goes back into its text';
        await b.key('Enter');
        await toolIs(textTool);
        await b.wait(caret);
        assert.equal(await source(), page, 'nothing changed the source');

        stage = 'a picture placed over the text is chosen by a click on it';
        await b.clickElement(hook('tool.select'));
        await b.files(hook('image.place-file'), [river]);
        await toolIs(jsHook('tool.image'));
        await ready();
        await b.drag(await at(3, 1.55), await at(4, 2.2));
        await b.wait(async () => (await source()).includes('\\image('));
        await ready();
        await toText();
        await clickAt(3.5, 1.7);
        await b.wait(async () => (await chosen()) === 'Image');
        assert.equal(await textToolPressed(), 'true', 'the Text tool stays');

        await shapesInText(b, { source, ready, toolIs, caret, at });
    });
    console.log(`PASS the Text tool reaches objects (${route})`);
} catch (error) {
    throw Error(`${stage}: ${error.message}`, { cause: error });
} finally {
    await app.close();
}
