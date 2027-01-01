// The drawing tools on the documents a person starts from. On the Blank starter's paginate, whose
// page its text lays out, a drag with Rectangle, Ellipse or Line writes the shape into that text,
// free (`anchor: free`), one Undo step each; Select moves one by its x and y, another step, and
// resizes each by its bottom right grip (a rectangle and an ellipse have eight, a line its two
// ends), one step, its paint its own throughout (its stroke as wide while it is dragged, no focus
// ring drawn in the page's inches); dragged
// past the opposite side a box turns over, a reversed line refuses. On both routes. Layers lists each,
// named; chosen there, Properties shows its options and Width writes its one, a step; Anchor: Above
// converts it, its x and y gone, one step Undo takes back; its row's Show in Source selects its
// whole command. A Frame there says why it draws nothing, naming Page › Add Page. On a designed
// page, the one Add Page writes and the Fixed page starter's, each tool draws its shape, one Undo
// step each. A size or place written with Enter in the action bar, of a shape in text or on a
// page, keeps the keyboard while its object is read anew: Tab goes on to the next field, and what
// is typed there stays, its caret too, through the reading.
//
//   node tests/editor_draw_browser.mjs <worker> <browser> [native|wasm]
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    chooseValue,
    holdReads,
    queriesQuiet,
    withEditorBrowser,
    awaitPublication,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, hookKey, jsHook, jsRefusal } from './editor_hooks.mjs';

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
                  path.resolve('dependencies/fonts/tinos/Tinos-' + f + '.ttf'),
              ),
          });
const blank = await fs.readFile('examples/starters/blank.litryn', 'utf8');
const fixed = await fs.readFile('examples/starters/fixed-page.litryn', 'utf8');
const SHAPES = [
    ['rectangle', hook('tool.rectangle'), /\\rectangle\(/g],
    ['ellipse', hook('tool.ellipse'), /\\ellipse\(/g],
    ['line', hook('tool.line'), /\\line\(/g],
];
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        const state = () => b.evaluate("(async()=> (await fetch('state')).json())()");
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () => awaitPublication(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const frame = `document.querySelector(${jsHook('preview.frame')}).contentDocument`;
        const point = (page, x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[${page}],p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y};})()`,
            );
        // Scrolls the canvas so the page's point (x, y), in inches, stands mid-window: a mark the
        // journey draws itself, scrolled into view and taken away.
        const centre = (page, x, y) =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')[${page}],m=document.createElementNS('http://www.w3.org/2000/svg','rect');m.setAttribute('x',${x});m.setAttribute('y',${y});m.setAttribute('width','.01');m.setAttribute('height','.01');s.append(m);m.scrollIntoView({block:'center',inline:'center'});m.remove();})()`,
            );
        const drag = async (page, x, y) => {
            await centre(page, x + 0.5, y + 0.5);
            const from = await point(page, x, y);
            await queriesQuiet(b);
            await b.drag(from, await point(page, x + 1, y + 1));
        };
        const choose = async (tool) => {
            await click(tool);
            await b.wait(() => b.evaluate(`!!${frame}.querySelector('[data-publishing-draw]')`));
        };
        const count = (text, pattern) => (text.match(pattern) ?? []).length;
        const shownKind = () =>
            b.evaluate(
                `document.querySelector(${jsHook('properties.title')})?.textContent.trim().toLowerCase()`,
            );
        const openStarter = async (id, expected) => {
            const before = (await state()).document;
            await click(hook('menu.file'));
            await click(hook('file.new'));
            await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
            // Create Document is the Blank starter; the list holds the others.
            await click(id === 'blank' ? hook('new.create') : hookKey('new.starter', id));
            await b.wait(async () => (await state()).document !== before);
            await ready();
            assert.equal(await source(), expected, `${id} copies its starter`);
        };
        // Draws each shape on `page`, one Undo step each, then undoes them all.
        const drawEach = async (page, y) => {
            const start = await source();
            for (const [k, [name, tool, pattern]] of SHAPES.entries()) {
                stage = `${name} on page ${page + 1}`;
                const before = await source();
                await choose(tool);
                await drag(page, 1 + 2 * k, y);
                await b.wait(async () => count(await source(), pattern) > count(before, pattern));
                await ready();
                assert.equal((await state()).cursor, (await state()).steps, 'one step each');
                // What was just drawn is selected, as InDesign selects it: Properties shows its
                // kind, and only a rectangle offers Corners and edges.
                await b.wait(async () => (await shownKind()) === name);
                assert.equal(
                    await b.evaluate(
                        `!!document.querySelector(${jsHook('properties.graphic-box')})?.closest('[hidden]')`,
                    ),
                    name !== 'rectangle',
                    `${name}: Corners and edges only for a rectangle`,
                );
            }
            // A Layers row chosen is chosen on the page too: its handle is the one drawn chosen.
            await click(hook('left.layers'));
            const first = await b.evaluate(
                `[...document.querySelectorAll(${jsHook('layers.row')})].at(-1).dataset.layer`,
            );
            await click(`${hook('layers.row')}[data-layer="${first}"] ${hook('layers.select')}`);
            await b.wait(() =>
                b.evaluate(
                    `[...${frame}.querySelectorAll('[data-publishing-object][aria-pressed="true"]')].map(g=>g.dataset.publishingObject).join()===${JSON.stringify(first)}`,
                ),
            );
            await click(hook('left.pages'));
            for (let k = 0; k < SHAPES.length; k++) await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === start);
            await ready();
        };

        stage = 'blank';
        await b.evaluate('window.confirm=()=>true');
        await openStarter('blank', blank);
        // A new document carries no trust state: nothing to run, nothing waiting for trust.
        const fresh = await state();
        assert.equal(fresh.problems.length, 0, 'the Blank starter opens clean');
        assert(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.stale')}).hidden&&document.querySelector(${jsHook('dependencies.trust')}).hidden`,
            ),
            'no trust notice shows for a new document',
        );
        await click(hook('view.workspace-design'));
        stage = 'typing and Undo with only a free ellipse';
        await choose(hook('tool.ellipse'));
        await drag(0, 3, 3);
        await b.wait(async () => (await source()).includes('\\ellipse('));
        await ready();
        const alone = await source();
        await click(hook('tool.text'));
        await queriesQuiet(b);
        const here = await point(0, 1.3, 1.1);
        await b.click(here.x, here.y);
        const caret = () => b.evaluate(`!!${frame}.querySelector('[data-native-edit=caret]')`);
        await b.wait(caret);
        await b.type('Q');
        // Its first text stands on the line after the ellipse.
        const typed = alone.replace(/\)\n*\}/, ')\nQ\n}');
        await b.wait(async () => (await source()) === typed);
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === alone);
        await ready();
        await b.wait(caret);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === blank);
        await ready();
        // On the paginate's page each shape goes into its text, free, one step each.
        for (const [k, [name, tool, pattern]] of SHAPES.entries()) {
            stage = `${name} on the paginate's page`;
            await choose(tool);
            const before = await source();
            await drag(0, 1 + 2 * k, 1);
            await b.wait(async () => count(await source(), pattern) > count(before, pattern));
            await ready();
            // On a line of its own, below those drawn before it.
            const lines = (await source()).match(/^\\[a-z]+\(anchor: free, .*\)$/gm) ?? [];
            assert.equal(lines.length, k + 1);
            assert.equal(await source(), blank.replace(/\n\n\}/, `\n${lines.join('\n')}\n}`));
            assert.equal((await state()).steps, k + 1, 'one Undo step each');
        }
        const drawn = await source();
        // At 100%, where a quarter inch is whole pixels: the window opens at Fit Page, where a
        // browser's rounded pointer may stop a point short.
        await chooseValue(b, hook('view.zoom'), '1');
        await ready();
        await centre(0, 3.5, 1.5);
        // Select moves the rectangle by its x and y alone, one more step.
        stage = 'move a free shape';
        await click(hook('tool.select'));
        await b.wait(() => b.evaluate(`!!${frame}.querySelector('[data-publishing-free]')`));
        const rectangle =
            /\\rectangle\(anchor: free, x: ([^,]+), y: ([^,]+), (width: [^)]+\))/.exec(drawn);
        assert(rectangle, 'the rectangle is written free');
        const handles = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),r=f.getBoundingClientRect();return [...f.contentDocument.querySelectorAll('[data-publishing-free] rect:first-child')].map((e)=>{const b=e.getBoundingClientRect();return {x:r.x+b.x+b.width/2,y:r.y+b.y+b.height/2,w:b.width};});})()`,
        );
        assert.equal(handles.length, 3, 'each free shape takes a handle');
        // The rectangle, drawn first, stands at the left; the ellipse and line to its right.
        const left = handles.reduce((a, h) => (h.x < a.x ? h : a));
        await queriesQuiet(b);
        const inch = (await point(0, 1, 0)).x - (await point(0, 0, 0)).x;
        const moveTo = { x: left.x + inch / 2, y: left.y };
        const selection = () =>
            b.evaluate(
                `(()=>{const ink=[...${frame}.querySelectorAll('g[data-free]')].map(e=>e.getBoundingClientRect().x);return {x:Math.min(...ink),field:document.querySelector(${JSON.stringify(fieldControl('in-text.x'))})?.value,top:document.querySelector(${JSON.stringify(fieldControl('selection.x'))})?.value,toolbar:document.querySelector(${jsHook('object.float')})?.getBoundingClientRect().width>0}})()`,
            );
        const initialX = (await selection()).x;
        await b.hold({ x: left.x, y: left.y });
        await b.holdMove(moveTo);
        await b.wait(async () => {
            const v = await selection();
            return v.toolbar && v.field && v.field !== rectangle[1] && v.field === v.top;
        });
        const heldMove = await selection();
        assert(
            Math.abs(heldMove.x - initialX - inch / 2) < inch / 64,
            'the ink moves with the pointer',
        );
        assert.equal(await source(), drawn, 'only the preview has moved');
        await b.key('Escape');
        await b.release(moveTo);
        await b.wait(async () => Math.abs((await selection()).x - initialX) < 0.1);
        assert.equal((await selection()).field, rectangle[1], 'cancel restores the field');
        assert.equal((await selection()).top, rectangle[1], 'cancel restores the toolbar');
        assert.equal(await source(), drawn, 'cancel does not commit');
        await b.hold({ x: left.x, y: left.y });
        await b.holdMove(moveTo);
        await b.release(moveTo);
        await b.wait(async () => (await source()) !== drawn);
        await ready();
        const moved = /\\rectangle\(anchor: free, x: ([^,]+), y: ([^,]+), (width: [^)]+\))/.exec(
            await source(),
        );
        assert(moved && moved[1] !== rectangle[1], 'x moves');
        assert.equal(heldMove.field, moved[1], 'the position shown during the drag');
        await b.wait(async () => (await selection()).field === moved[1]);
        assert((await selection()).toolbar, 'the action bar stays on the shape');
        assert.equal(moved[2], rectangle[2], 'y stays');
        assert.equal(moved[3], rectangle[3], 'size stays');
        assert.equal((await state()).steps, SHAPES.length + 1, 'the move is one step');
        // Each shape's bottom right grip resizes it, its box and paint following the grip exactly;
        // dragged past the opposite side, the box is drawn turned over, a positive size on the
        // other side. A line must still run down and right. Throughout, the page shows the shape
        // in its own paint within its box: no focus ring drawn in the page's inches, nothing black.
        const freeHandles = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),r=f.getBoundingClientRect();return [...f.contentDocument.querySelectorAll('[data-publishing-free]')].map((h)=>{const e=h.querySelector('[data-publishing-resize]'),c=e.getBoundingClientRect(),q=h.querySelector('rect'),o=q.getBoundingClientRect();return {key:h.dataset.publishingFree,mode:h.dataset.freeMode,chosen:getComputedStyle(e).visibility!=='hidden',centre:{x:r.x+o.x+o.width/2,y:r.y+o.y+o.height/2},grips:[...h.querySelectorAll('[data-grip]')].map((g)=>g.dataset.grip).join(' '),corner:{x:r.x+c.x+c.width/2,y:r.y+c.y+c.height/2},box:['x','y','width','height'].map((a)=>Number(q.getAttribute(a)))};}).sort((a,c)=>a.box[0]-c.box[0])})()`,
            );
        // Once the objects in text are read, a rectangle and an ellipse take eight grips, a line
        // its two ends.
        stage = 'the grips of each free shape';
        await b.wait(
            async () => (await freeHandles()).map((h) => h.mode).join() === 'size,size,run',
        );
        assert.deepEqual(
            (await freeHandles()).map((h) => h.grips),
            ['nw n ne e se s sw w', 'nw n ne e se s sw w', 'nw se'],
            'eight grips on a box, two on a line',
        );
        // The object's paint on the first page: its box in the page's inches, its paint, its
        // stroke's width as drawn across and down, and the focused element's outline.
        const paintOf = (key) =>
            b.evaluate(
                `(()=>{const d=${frame},s=d.querySelectorAll('svg.page')[0],g=s.querySelector('g[data-object="${key}"]'),l=g.getBBox(),m=s.getScreenCTM().inverse().multiply(g.getScreenCTM()),c=[[l.x,l.y],[l.x+l.width,l.y+l.height]].map(([x,y])=>{const p=s.createSVGPoint();p.x=x;p.y=y;return p.matrixTransform(m)}),e=g.querySelector('path'),a=d.activeElement;return {box:[c[0].x,c[0].y,c[1].x-c[0].x,c[1].y-c[0].y],fill:e.getAttribute('fill'),stroke:e.getAttribute('stroke'),outline:a&&a!==d.body?getComputedStyle(a).outlineStyle:'none',widths:(t=>[[t.a,t.b],[t.c,t.d]].map(v=>Math.hypot(...v)*Number(e.getAttribute('stroke-width'))))(s.getScreenCTM().inverse().multiply(e.getScreenCTM()))}})()`,
            );
        const near = (actual, expected, what) =>
            assert(
                actual.every((v, i) => Math.abs(v - expected[i]) < 1 / 128),
                `${what}: ${JSON.stringify(actual)}, not ${JSON.stringify(expected)}`,
            );
        const ruler = (inches) => `${Math.round(inches * 25.4 * 2) / 2}mm`;
        const resizedSteps = (await state()).steps;
        for (const [k, name] of ['rectangle', 'ellipse', 'line'].entries()) {
            for (const [dx, dy] of [
                [0.5, 0.25],
                [-1.75, -1.75],
            ]) {
                stage = `the ${name}'s corner dragged by (${dx}in, ${dy}in)`;
                const before = await source();
                await queriesQuiet(b);
                const handle = (await freeHandles())[k];
                const painted = await paintOf(handle.key);
                const [x, y, w, h] = painted.box;
                // Each side turned over past the opposite one stands on its other side.
                const [left, width] = w + dx < 0 ? [x + w + dx, -(w + dx)] : [x, w + dx];
                const [top, height] = h + dy < 0 ? [y + h + dy, -(h + dy)] : [y, h + dy];
                const size = [width, height];
                const turned = w + dx < 0 || h + dy < 0;
                const to = { x: handle.corner.x + dx * inch, y: handle.corner.y + dy * inch };
                // Grips show on the chosen object alone: a click on it chooses it first.
                if (!handle.chosen) {
                    await b.click(handle.centre.x, handle.centre.y);
                    await b.wait(async () => (await freeHandles())[k].chosen);
                }
                await b.hold(handle.corner);
                await b.holdMove({
                    x: (handle.corner.x + to.x) / 2,
                    y: (handle.corner.y + to.y) / 2,
                });
                await b.holdMove(to);
                // The rectangle and ellipse follow their boxes. A line previews its run.
                const held = (await freeHandles()).find((v) => v.key === handle.key);
                near(held.box, [left, top, ...size], 'the dragged box');
                const during = await paintOf(handle.key);
                near(
                    during.box,
                    name === 'line' ? painted.box : held.box,
                    'the paint while the corner is dragged',
                );
                assert(painted.widths[0] > 0, 'a stroked shape');
                assert(
                    during.widths.every((v, i) => Math.abs(v - painted.widths[i]) < 1e-4),
                    `the stroke's width while the corner is dragged: ${JSON.stringify(during.widths)}, not ${JSON.stringify(painted.widths)}`,
                );
                assert.equal(during.outline, 'none', 'the focused handle draws no outline');
                await b.release(to);
                if (turned && name === 'line') {
                    // A line running back past its start has no size of its own in text: it is
                    // written held in a group sized to it, its run turned back, one step.
                    await b.wait(async () => (await source()) !== before);
                    await ready();
                    assert.match(
                        await source(),
                        /\\group\(anchor: free, x: [^,]+, y: [^,]+, width: [^,]+, height: [^,]+\)\{\\line\(x: [^,]+, y: [^,]+, to: \(x: -[^,]+, y: -[^)]+\)\)\}/,
                        'a line turned back is held in a group',
                    );
                    assert.equal((await state()).steps, resizedSteps + 1, 'one Undo step');
                    await click(hook('edit.undo'));
                    await b.wait(async () => (await source()) === before);
                    await ready();
                    continue;
                }
                await b.wait(async () => (await source()) !== before);
                await ready();
                const written =
                    name === 'line'
                        ? `to: (x: ${ruler(size[0])}, y: ${ruler(size[1])})`
                        : `width: ${ruler(size[0])}, height: ${ruler(size[1])}`;
                assert((await source()).includes(written), `writes ${written}`);
                const after = await paintOf(handle.key);
                // The preview follows the pointer. On release the opposite corner stays put,
                // and the new edges settle on the half-millimetre ruler.
                const [across, down] = size.map((inches) => Math.round(inches * 50.8) / 50.8);
                near(
                    after.box,
                    [
                        left + (turned ? width - across : 0),
                        top + (turned ? height - down : 0),
                        across,
                        down,
                    ],
                    'the paint after the resize',
                );
                assert.deepEqual(
                    [after.fill, after.stroke, after.outline],
                    [painted.fill, painted.stroke, 'none'],
                    'in its own paint',
                );
                assert.equal((await state()).steps, resizedSteps + 1, 'one Undo step');
                await click(hook('edit.undo'));
                await b.wait(async () => (await source()) === before);
                await ready();
            }
        }
        await chooseValue(b, hook('view.zoom'), 'width');
        // Layers lists each shape written in the text; choosing one shows its options in
        // Properties, and a field writes its one option, one step.
        stage = 'objects in text in Layers and Properties';
        const placed = await source();
        await click(hook('left.layers'));
        const listed = jsHook('layers.in-text-select');
        await b.wait(
            async () =>
                (await b.evaluate(`document.querySelectorAll(${listed}).length`)) === SHAPES.length,
        );
        const rowKey = await b.evaluate(
            `[...document.querySelectorAll(${listed})].find((e)=>e.textContent.startsWith('Rectangle · free'))?.dataset.object??''`,
        );
        assert(rowKey, 'the rectangle is listed, named and free');
        const row = `${hook('layers.in-text-select')}[data-object=${JSON.stringify(rowKey)}]`;
        await click(row);
        const value = (control) =>
            b.evaluate(`document.querySelector(${JSON.stringify(control)})?.value`);
        await b
            .wait(async () => (await value(fieldControl('in-text.x'))) === moved[1])
            .catch(async (error) => {
                // What Properties and the row show when it is not the rectangle's X.
                const shown = await b.evaluate(
                    `(()=>{const t=(h)=>document.querySelector('[data-test="'+h+'"]');return{x:t('in-text.x')?.outerHTML.slice(0,200)??null,title:t('properties.title')?.textContent??null,row:document.querySelector(${JSON.stringify(row)})?.getAttribute('aria-pressed')??null,notice:t('status.notice')?.textContent??null}})()`,
                );
                throw Error(`${error.message}: ${JSON.stringify({ want: moved[1], shown })}`);
            });
        assert.equal(
            await value(fieldControl('in-text.anchor')),
            'free',
            'Properties shows its anchor',
        );
        // Drawn with neither a fill nor a stroke, it shows no fill and its default black outline
        // as the paint in force (LANGUAGE §5).
        stage = 'the paints of a shape as drawn';
        const well = (test) =>
            b.evaluate(
                `(()=>{const field=document.querySelector(${test});return {says:field.querySelector('[aria-haspopup=dialog]').getAttribute('aria-label'),muted:!!field.querySelector('[data-in-force]')}})()`,
            );
        assert.deepEqual(await well(jsHook('in-text.fill')), { says: 'Fill: None', muted: false });
        assert.deepEqual(await well(jsHook('in-text.stroke')), {
            says: 'Stroke: black',
            muted: true,
        });
        stage = 'objects in text in Layers and Properties';
        // Typed and committed with Enter, as a person does (enterField opens Composition).
        const width = JSON.stringify(fieldControl('in-text.width'));
        await b.reveal(fieldControl('in-text.width'));
        await b.evaluate(
            `(()=>{const e=document.querySelector(${width});e.focus();e.value='90pt'})()`,
        );
        await b.key('Enter');
        await b.wait(async () =>
            /\\rectangle\(anchor: free, [^)]*width: 90pt/.test(await source()),
        );
        await ready();
        await b.wait(async () => (await value(fieldControl('selection.width'))) === '90pt');
        const widened = await source();
        assert.equal((await state()).steps, SHAPES.length + 2, 'a field is one step');
        // Undo and Redo of that field choose the rectangle again, the ellipse chosen meanwhile.
        let ellipseRow = '';
        await b.wait(
            async () =>
                !!(ellipseRow = await b.evaluate(
                    `[...document.querySelectorAll(${listed})].find((e)=>e.textContent.startsWith('Ellipse'))?.dataset.object??''`,
                )),
        );
        const pressed = (key) =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(`${hook('layers.in-text-select')}[data-object=${JSON.stringify(key)}]`)})?.getAttribute('aria-pressed')==='true'`,
            );
        for (const [keyName, expected] of [
            ['z', placed],
            ['y', widened],
        ]) {
            await click(
                `${hook('layers.in-text-select')}[data-object=${JSON.stringify(ellipseRow)}]`,
            ).catch(async (error) => {
                // What Layers lists when the ellipse's row cannot be chosen.
                const rows = await b.evaluate(
                    `[...document.querySelectorAll(${listed})].map((e)=>({text:e.textContent,key:e.dataset.object,disabled:e.matches(':disabled'),height:e.getBoundingClientRect().height,pressed:e.getAttribute('aria-pressed')}))`,
                );
                throw Error(
                    `${error.message} (${keyName}): ${JSON.stringify({ ellipseRow, rows })}`,
                );
            });
            await b.wait(() => pressed(ellipseRow));
            await b.key(keyName, ['Control']);
            await b.wait(async () => (await source()) === expected);
            await ready();
            await b.wait(() => pressed(rowKey));
        }
        await click(row);
        // A field written with Enter keeps the keyboard while its object is read anew: Tab goes on
        // to the next field, and what is typed there stays, its caret too, when the reading the
        // edit asked for comes (held here until then, the reads of `route` waiting), which the
        // field `read` shows by the value given (`read[1]`); Escape there gives it up, writing
        // nothing. Fields are given by their controls (`fieldControl`).
        const keyboardKept = async ({ route, field, next, read, typed, written }) => {
            const control = (selector) => `document.querySelector(${JSON.stringify(selector)})`;
            const focus = () =>
                b.evaluate(
                    `(()=>{const e=${control(next)};return e===document.activeElement?[e.value,e.selectionStart,e.selectionEnd]:null})()`,
                );
            await b.reveal(field);
            await b.evaluate(
                `(()=>{const e=${control(field)};e.focus();e.value=${JSON.stringify(typed)}})()`,
            );
            const reads = await holdReads(b, route);
            await b.key('Enter');
            await b
                .wait(async () => (await source()) === written)
                .catch(async (error) => {
                    throw Error(
                        `${error.message}: ${JSON.stringify({ written, now: await source() })}`,
                    );
                });
            await b.wait(async () => (await reads.held()) > 0);
            await b.key('Tab');
            const entered = await focus();
            if (!entered)
                assert.fail(
                    `Tab after Enter goes on to ${next} while its object is read anew, not to ${await b.evaluate(
                        `(()=>{const a=document.activeElement;return a?.closest('[data-test]')?.dataset.test??a?.tagName??null})()`,
                    )}`,
                );
            await b.type('5');
            assert.deepEqual(await focus(), ['5', 1, 1], `${next} takes what is typed`);
            await reads.release();
            await ready();
            await b
                .wait(async () => (await value(read[0])) === read[1])
                .catch(async (error) => {
                    const now = await value(read[0]);
                    throw Error(`${error.message}: ${read[0]} shows ${JSON.stringify(now)}`);
                });
            assert.deepEqual(
                await focus(),
                ['5', 1, 1],
                `${next} keeps what is typed in it, its caret and the keyboard through the reading`,
            );
            await b.key('Escape');
            assert.equal((await focus())?.[0], entered[0], 'Escape gives what was typed up');
            assert.equal(await source(), written, 'and writes nothing');
        };
        stage = 'resize from the selection toolbar';
        await b.wait(async () => (await value(fieldControl('selection.width'))) === '90pt');
        await keyboardKept({
            route: 'text-objects',
            field: fieldControl('selection.width'),
            next: fieldControl('selection.height'),
            read: [fieldControl('in-text.width'), '97.5pt'],
            typed: '97.5pt',
            written: widened.replace('width: 90pt', 'width: 97.5pt'),
        });
        assert.equal((await state()).steps, SHAPES.length + 3, 'one toolbar edit');
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === widened);
        await ready();
        await b.wait(async () => (await value(fieldControl('selection.width'))) === '90pt');
        // Anchor: Above takes it out of the free place: its x and y go, one step, and Undo
        // brings them back. Properties first shows the widened object, read again.
        const anchorField = JSON.stringify(fieldControl('in-text.anchor'));
        await b.wait(
            async () =>
                (await value(fieldControl('in-text.width'))) === '90pt' &&
                (await b.evaluate(
                    `(()=>{const e=document.querySelector(${anchorField});return !!e&&!e.disabled&&e.getBoundingClientRect().height>0})()`,
                )),
        );
        await chooseValue(b, fieldControl('in-text.anchor'), 'above');
        await b.wait(async () => /\\rectangle\(anchor: above, width: 90pt/.test(await source()));
        await ready();
        assert.equal((await state()).steps, SHAPES.length + 3, 'the conversion is one step');
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === widened);
        await ready();
        // Float, pressed on the action bar for the free rectangle, puts it back in its line:
        // its anchor, x and y go, one step Undo takes back.
        const floating = `document.querySelector(${jsHook('object.float')})`;
        await b.wait(() =>
            b.evaluate(`!${floating}.hidden&&${floating}.getAttribute('aria-pressed')==='true'`),
        );
        await click(hook('object.float'));
        await b.wait(async () => /\\rectangle\(width: 90pt, /.test(await source()));
        await ready();
        assert.equal((await state()).steps, SHAPES.length + 3, 'Float is one step');
        // Float again frees it where it is painted in its line: its call at that line's start,
        // `x` and `y` written to keep it there, one step more; the box does not move.
        const boxOf = (selector) =>
            b.evaluate(
                `(()=>{const r=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector(${JSON.stringify(selector)});return r?['x','y','width','height'].map((a)=>Number(r.getAttribute(a))):null})()`,
            );
        let inLine = null;
        await b.wait(
            async () =>
                !!(inLine = await boxOf(
                    `[data-publishing-in-text=${JSON.stringify(rowKey)}] rect`,
                )),
        );
        await b.wait(() =>
            b.evaluate(`!${floating}.hidden&&${floating}.getAttribute('aria-pressed')==='false'`),
        );
        await click(hook('object.float'));
        await b
            .wait(async () =>
                /\\rectangle\(width: 90pt, .*, anchor: free, x: [^,]+, y: [^,)]+\)/.test(
                    await source(),
                ),
            )
            .catch(async (error) => {
                const said = await b.evaluate(
                    `document.querySelector(${jsHook('status.notice')})?.textContent??''`,
                );
                throw Error(
                    `${error.message}: ${JSON.stringify({ said, source: await source() })}`,
                );
            });
        await ready();
        assert.equal((await state()).steps, SHAPES.length + 4, 'Float in place is one step');
        const stays = (a, c) => a.every((v, i) => Math.abs(v - c[i]) <= 1 / 32);
        await b.wait(async () => (await freeHandles()).some((h) => stays(h.box, inLine)));
        await click(hook('edit.undo'));
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === widened);
        await ready();
        stage = 'the action bar deletes the selected object in text in one step';
        await click(row);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(row)}).getAttribute('aria-pressed')==='true'`,
            ),
        );
        const cursor = (await state()).cursor;
        await click(hook('object.delete'));
        await b.wait(async () => !(await source()).includes('\\rectangle('));
        await ready();
        assert.equal((await state()).cursor, cursor + 1);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === widened);
        await ready();
        // Show in Source, from its row's menu (Shift+F10), selects its whole command.
        await b.wait(() => b.evaluate(`!!document.querySelector(${JSON.stringify(row)})`));
        await b.reveal(row);
        await b.evaluate(`document.querySelector(${JSON.stringify(row)}).focus()`);
        await b.key('F10', ['Shift']);
        await click(hook('layers.in-text-reveal'));
        const selected = () =>
            b.evaluate(
                `document.querySelector('.cm-content')?.ownerDocument.getSelection()?.toString()??''`,
            );
        await b
            .wait(async () => {
                const text = await selected();
                return (
                    text.startsWith('\\rectangle(anchor: free, ') &&
                    text.includes('width: 90pt') &&
                    text.endsWith(')')
                );
            })
            .catch(async (error) => {
                throw Error(`${error.message}: selected ${JSON.stringify(await selected())}`);
            });
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === placed);
        await ready();
        // A frame takes a page of its own: the paginate's page says so.
        stage = "a frame on the paginate's page";
        await choose(hook('tool.frame'));
        assert(
            await b.evaluate(`!!${frame}.querySelector('[data-publishing-draw-refused]')`),
            'the generated page takes the frame tool, to say why it draws nothing',
        );
        await drag(0, 1, 5);
        await b.wait(() => b.evaluate(`${jsRefusal}.startsWith("Page 1 belongs to a text flow")`));
        // Undo takes each step back: the move, then each shape.
        stage = 'undo on the paginate';
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === drawn);
        assert.equal(await b.evaluate(jsRefusal), '', 'Undo dismisses the refusal');
        for (let k = 0; k < SHAPES.length; k++) await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === blank);
        await ready();

        stage = 'add page';
        await click(hook('pages.add'));
        await b.wait(async () => /\n\\page(?=\n|$)/.test(await source()));
        await ready();
        await drawEach(1, 1);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === blank);

        stage = 'fixed page';
        await openStarter('fixed-page', fixed);
        await click(hook('view.workspace-design'));
        await drawEach(0, 9);
        stage = "a page object's field keeps the keyboard while the page is read anew";
        const rectangles = (text) => text.match(/\\rectangle\([^)]*\)/g) ?? [];
        await choose(hook('tool.rectangle'));
        await drag(0, 1, 9);
        await b.wait(async () => rectangles(await source()).length > rectangles(fixed).length);
        await ready();
        await b.wait(async () => (await shownKind()) === 'rectangle');
        const square = await source();
        const drawnCall = rectangles(square).find((call) => !rectangles(fixed).includes(call));
        await keyboardKept({
            route: 'publishing-state',
            field: fieldControl('placement.x'),
            next: fieldControl('placement.y'),
            // Written and read exactly in the source unit.
            read: [fieldControl('placement.x'), '38.1mm'],
            typed: '108pt',
            written: square.replace(drawnCall, drawnCall.replace(/x: [^,]+/, 'x: 38.1mm')),
        });
        for (const before of [square, fixed]) {
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) === before);
            await ready();
        }
        console.log(
            "PASS shapes drawn on a paginate's page stand free in its text, move with Select, " +
                'list in Layers and take their options and anchor from Properties; ' +
                'a frame there refuses with its reason; shapes draw on pages; ' +
                'a field written with Enter keeps the keyboard while its object is read anew',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
