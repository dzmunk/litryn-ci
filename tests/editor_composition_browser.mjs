// Visual composition in the running editor: the Crop tool and Fit on an image's group, Fit once,
// drag in Layers, a handle under a transform, shared and local editing, and View -> Output. Every
// gesture writes ordinary source through a checked planner, with exact Undo, and the SDK makes the
// same bytes from the same intentions. argv: worker, browser, route (native or wasm), litryn CLI
// (optional).
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { createNativePublishing, nextCommand } from '../apps/publishing/native.mjs';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    NEAR,
    awaitShownPage,
    chooseValue,
    holdReads,
    openComposition,
    openLayers,
    queriesQuiet,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import {
    fieldControl,
    hook,
    jsFieldControl,
    jsHook,
    jsHookKey,
    jsRefusal,
} from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
import { pdfText } from './pdf_streams.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const fontFiles = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: fontFiles,
          });
const river = path.resolve('examples/resources/river.png');
const riverBytes = await fs.readFile(river);
const riverHash = createHash('sha256').update(riverBytes).digest('hex');
const harbourBytes = await fs.readFile(path.resolve('examples/resources/harbour.jpg'));
const harbourHash = createHash('sha256').update(harbourBytes).digest('hex');
const leafletBytes = await fs.readFile(path.resolve('examples/resources/leaflet.pdf'));
const leafletHash = createHash('sha256').update(leafletBytes).digest('hex');
// The same JPEG with an embedded colour profile (APP2 ICC_PROFILE after SOI): refused.
const profiled = Buffer.concat([
    harbourBytes.subarray(0, 2),
    Buffer.from([0xff, 0xe2, 0, 16, ...Buffer.from('ICC_PROFILE\0'), 1, 1]),
    harbourBytes.subarray(2),
]);
const document_ = [
    '-- the head comment stays',
    '\\style(faint,opacity:60%)',
    '\\let(lens:\\ellipse(width:1in,height:1in))',
    '\\let(ring:\\subtract{\\rectangle(width:2in,height:2in) \\rectangle(x:0.5in,y:0.5in,width:1in,height:1in)})',
    '\\artwork(fade){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:0,b:0))}',
    '\\story(s,through:[t]){Words on the page.}',
    '\\story(turned,through:[turned-note]){Turned words.}',
    '\\page(p,width:6in,height:9in){',
    '  \\frame(t,x:3.5in,y:7in,width:2in,height:1in)',
    '  \\rectangle(x:0.5in,y:7.5in,width:0.5in,height:0.5in,fill:(r:200,g:40,b:40))',
    '  \\group(x:5.5in,y:0.5in,rotation:-90deg){',
    '    \\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:20,g:40,b:60))',
    '  }',
    '  \\group(x:5.5in,y:3in,rotation:-90deg){',
    '    \\frame(turned-note,x:0in,y:0in,width:2in,height:1in)',
    '  }',
    '  \\group{',
    '    \\rectangle(x:1in,y:4in,width:1in,height:1in,fill:(r:10,g:0,b:0))',
    '  }',
    '  \\rectangle(x:2in,y:4in,width:1in,height:1in,fill:(r:20,g:0,b:0))',
    '}',
    '\\artwork(wash){\\rectangle(x:0in,y:0in,width:6in,height:1in,fill:(r:1,g:2,b:3))}',
    '\\paginate(notes,decorations:[wash]){More words.}',
    '',
].join('\n');
const directory = temporaryDirectory('litryn-composition-');
// Each gesture's exact bytes, for the SDK to reproduce from the same intention.
const witness = {};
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
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&!p.pendingNear(${NEAR})&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                ),
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&!e.closest('[hidden]')})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const groupReady = () =>
            b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('properties.title')}).textContent==='Group' && document.querySelector(${jsHook('group.opacity')})?.closest(${jsHook('properties.body')})!=null && !document.querySelector(${jsHook('group.opacity')}).closest('[hidden]')`,
                ),
            );
        const fill = async (selector, value) => {
            await click(selector);
            await b.key('a', ['Control']);
            if (value) await b.type(value);
            else await b.key('Delete');
            await b.key('Tab');
        };
        const choose = (selector, value) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.value=${JSON.stringify(value)};e.dispatchEvent(new Event('change',{bubbles:true}))})()`,
            );
        // A point of an element in the page frame, in the top document's coordinates.
        const inFrame = (selector) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),e=f.contentDocument.querySelector(${JSON.stringify(selector)});if(!e)return null;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
            );
        // One inch of page, in screen pixels, along each axis.
        // A page can be taller than the pane, so the point itself is brought into view.
        const pagePoint = (page, x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[${page}],w=f.contentWindow,o=f.getBoundingClientRect(),at=()=>{const m=s.getScreenCTM();return{x:m.a*${x}+m.c*${y}+m.e,y:m.b*${x}+m.d*${y}+m.f}},seen=Math.min(w.innerHeight,innerHeight-o.y);let p=at();if(p.y<24||p.y>seen-24){w.scrollBy(0,p.y-seen/2);p=at()}return{x:o.x+p.x,y:o.y+p.y}})()`,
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
        };
        const includes = async (...pieces) => {
            try {
                await b.wait(async () => {
                    const now = await source();
                    return pieces.every((piece) => now.includes(piece));
                });
            } catch (error) {
                const said = await b.evaluate(
                    `[${jsRefusal},document.querySelector(${jsHook('layers.status')}).textContent]`,
                );
                throw Error(
                    `${error.message}: wanted ${JSON.stringify(pieces)} in ${JSON.stringify(await source())}; said ${JSON.stringify(said)}`,
                );
            }
            await ready();
            return source();
        };
        const undo = async (expected) => {
            const before = (await state()).cursor;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).cursor !== before);
            await until(expected);
        };
        const message = (selector, expected) =>
            b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).textContent.includes(${JSON.stringify(expected)})`,
                ),
            );
        const open = async (bytes) => {
            const at = path.join(directory, 'composition.litryn');
            await fs.writeFile(at, bytes);
            await b.files(hook('file.open-input'), [at]);
            await b.wait(async () => (await source()) === bytes);
            await ready();
            // At 100%, where a drag's pixels are whole fractions of a point (a document opens at
            // Fit Page, where a browser's rounded pointer may land a grid step on).
            await chooseValue(b, hook('view.zoom'), '1');
            await ready();
        };
        const row = (key) => `${hook('layers.list')} [data-layer=${JSON.stringify(key)}]`;
        const pick = (key) => click(`${row(key)} ${hook('layers.select')}`);
        // A drawn shape has no id: it is `#N`, which a change renumbers. Here each of page p's
        // rectangles is told by where its handle stands, x and y in inches, as the object tool
        // draws them; `key(name)` reads its `#N` now.
        const shapes = { a: [1, 4], b: [2, 4], mark: [0.5, 7.5], plate: [0, 0] };
        const keysOf = `(()=>{const t=${JSON.stringify(shapes)},m={};for(const g of document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-publishing-object][aria-label^="rectangle"]')){const r=g.querySelector('rect');if(!r)continue;const x=Number(r.getAttribute('x')),y=Number(r.getAttribute('y'));for(const [n,[px,py]] of Object.entries(t))if(Math.abs(x-px)<0.01&&Math.abs(y-py)<0.01)m[g.dataset.publishingObject]=n}return m})()`;
        // Only handles of that kind: a frame in a turned group may stand at the same local x, y.
        const keyAt = (x, y, kind = 'rectangle') =>
            b.evaluate(
                `(()=>{for(const g of document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-publishing-object][aria-label^=${JSON.stringify(kind)}]')){const r=g.querySelector('rect');if(r&&Math.abs(Number(r.getAttribute('x'))-${x})<0.01&&Math.abs(Number(r.getAttribute('y'))-${y})<0.01)return g.dataset.publishingObject}return null})()`,
            );
        const key = async (name) => {
            await b.wait(async () => !!(await keyAt(...shapes[name])));
            return keyAt(...shapes[name]);
        };
        // A group has no id: its row reads `group`, and its children follow it, front first. A
        // rectangle's row reads its name above.
        const rows = () =>
            b.evaluate(
                `(()=>{const k=${keysOf};return [...document.querySelectorAll(${jsHook('layers.list', ' li')})].map(e=>e.dataset.kind==='group'?'group':k[e.dataset.layer]??e.dataset.layer)})()`,
            );
        // The row key of the group holding `child`: the nearest row above it indented less. A
        // group is `#N` of this revision, so it is read again after any change.
        const holder = (child) =>
            b.evaluate(
                `(()=>{const r=[...document.querySelectorAll(${jsHook('layers.list', ' li')})],i=r.findIndex(e=>e.dataset.layer===${JSON.stringify(child)}),d=e=>parseFloat(e.style.paddingInlineStart)||0;for(let k=i-1;k>=0;--k)if(d(r[k])<d(r[i]))return r[k].dataset.layer;throw Error('no group holds '+${JSON.stringify(child)})})()`,
            );
        const hasRows = (...expected) =>
            b.wait(async () => JSON.stringify(await rows()) === JSON.stringify(expected));
        const select = async (id) => {
            await click(hook('tool.select'));
            const object = `[data-publishing-object=${JSON.stringify(id)}] rect`;
            await b.wait(async () => !!(await inFrame(object)));
            await ready();
            const p = await inFrame(object);
            await b.click(p.x, p.y);
            // A press while a publication is on its way waits for it: the object is selected
            // once the new one takes the press, and a tool chosen before then ends the press.
            const pressed = `[data-publishing-object=${JSON.stringify(id)}][aria-pressed=true]`;
            await b.wait(async () => !!(await inFrame(pressed)));
        };
        // An object a group holds, chosen as a person does: a press where it paints (page `page`,
        // x and y in inches) chooses the group, and a double click goes inside to it.
        const selectInside = async (id, page, x, y) => {
            await click(hook('tool.select'));
            await ready();
            const at = await pagePoint(page, x, y);
            await b.clicks(at.x, at.y, { count: 2 });
            const pressed = `[data-publishing-object=${JSON.stringify(id)}][aria-pressed=true]`;
            await b.wait(async () => !!(await inFrame(pressed)));
        };
        const inch = async () => {
            const a = await pagePoint(0, 0, 0),
                c = await pagePoint(0, 1, 0);
            return c.x - a.x;
        };
        // Reads the indicator while the pointer is down: what a drop would mean, before it does.
        const during = async (from, to, read) => {
            await b.hold(from);
            await b.holdMove({ x: from.x + 6, y: from.y + 6 });
            // Reached only once pressed: scrolling to the row leaves the captured gesture alone.
            await b.holdMove(await to());
            await b.wait(async () => !!(await said()).text);
            return read();
        };
        const said = () =>
            b.evaluate(
                `(()=>{const l=document.querySelector(${jsHook('layers.drop-label')}),d=document.querySelector(${jsHook('layers.drop')});return{text:l.textContent,kind:d.hidden?'none':d.dataset.drop,shown:!d.hidden}})()`,
            );
        // Row points: its top third, middle and bottom third.
        const rowPoint = (key, where) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(row(key))});e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height*${where}}})()`,
            );
        // A drag starts in Layers: its tab opens first if another shows. The rows follow the graph,
        // which is read after a change has landed: a grip measured before then may have another row
        // under it by the press.
        const gripPoint = async (key) => {
            await b.reveal(row(key));
            await queriesQuiet(b);
            return b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(row(key) + ` ${hook('layers.grip')}`)});e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2}})()`,
            );
        };
        const chipPoint = async (id) => {
            await b.reveal(hook('layers.sources'));
            await queriesQuiet(b);
            return b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(`${hook('layers.source')}[data-source=${id}] ${hook('layers.source-grip')}`)});e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2}})()`,
            );
        };

        // The row is reached once pressed: scrolling to it would leave a grip point computed earlier
        // stale on a shorter viewport.
        const dropRow = async (from, to, where) => {
            const grip = await gripPoint(from);
            await b.hold(grip);
            await b.holdMove({ x: grip.x + 6, y: grip.y + 6 });
            const at = await rowPoint(to, where);
            await b.holdMove(at);
            await b.release(at);
        };
        await b.viewport(1500, 1100);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('file.new')})`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await awaitShownPage(b);
        await open(document_);
        await b.evaluate(`document.querySelector(${jsHook('pages.panel')}).hidden=false`);
        await openLayers(b);
        await click(`${hook('pages.list')} button`);

        stage = 'place an image';
        await click(hook('tool.select'));
        await b.files(hook('image.place-file'), [river]);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('tool.image')}).getAttribute('aria-pressed')==='true'`,
            ),
        );
        await ready();
        // The ruler steps put the two edges 51mm apart. The height of the 640 by 400
        // picture follows, exactly 31.875mm.
        const from = await pagePoint(0, 12.5 / 25.4, 12.5 / 25.4),
            to = await pagePoint(0, 63.5 / 25.4, 1.75);
        await b.drag(from, to);
        const placed = await includes(`images/${riverHash}.png`, 'width: 51mm');
        await click(hook('tool.select'));
        // The new image has no id: it is `#N`, its node in this revision, as the canvas names it.
        const call = placed.slice(placed.indexOf('\\image(')).split(')')[0];
        assert(!call.includes('id:') && !call.includes('height:') && !call.includes('fit:'), call);
        assert(call.includes('x: 12.5mm') && call.includes('y: 12.5mm'), call);
        // It stands at 12.5mm, 12.5mm, as no rectangle does.
        await b.wait(async () => !!(await keyAt(12.5 / 25.4, 12.5 / 25.4, 'Image')));
        const image1 = await keyAt(12.5 / 25.4, 12.5 / 25.4, 'Image');
        // A crop or fit that wraps it puts a new group just before it: `#N+1` then.
        const wrapped = `#${Number(image1.slice(1)) + 1}`;
        witness.placed = placed;
        witness.image = image1;
        witness.wrapped = wrapped;

        stage = 'the inspector shows one size, and the crop tool opens on the image';
        await select(image1);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('properties.title')}).textContent==='Image'`,
            ),
        );
        // Its fields come with Properties' picture sections, which load when first shown.
        const sizes = `[${jsFieldControl('image.width')},${jsFieldControl('image.height')},${jsFieldControl('image.fit')}].map((s)=>document.querySelector(s))`;
        await b.wait(() => b.evaluate(`${sizes}.every(Boolean)`));
        assert.deepEqual(await b.evaluate(`${sizes}.map((e)=>e.value)`), ['51mm', '', 'none']);
        await ready();
        const resolution = async (value, quality) => {
            const readings = `[${jsHook('selection.resolution')},${jsHook('image.resolution')}].map(s=>document.querySelector(s))`;
            await b.wait(() =>
                b.evaluate(`${readings}.every(e=>e?.getClientRects().length && e.textContent)`),
            );
            assert.deepEqual(
                await b.evaluate(`${readings}.map(e=>[e.textContent,e.dataset.quality])`),
                [
                    [value, quality],
                    ['Effective resolution ' + value, quality],
                ],
            );
        };
        await resolution('318 ppi', 'good');
        const plain = placed;
        witness.plain = plain;
        stage = 'describe a placement';
        await fill(fieldControl('image.alt'), 'A river');
        const described = await includes('alt: "A river"');
        stage = 'Duplicate copies the picture declaration including alternative text';
        await select(image1);
        await click(hook('object.duplicate'));
        const copied = await includes('x: 19mm', 'y: 19mm');
        const pictures = copied.match(/\\image\([^)]*\)/g);
        assert.equal(pictures.length, 2);
        assert.equal(
            pictures[1],
            pictures[0].replace('x: 12.5mm', 'x: 19mm').replace('y: 12.5mm', 'y: 19mm'),
        );
        assert(pictures[1].includes('alt: "A river"'));
        await undo(described);
        await select(image1);
        await ready();
        stage = 'mark a picture decorative and undo both changes';
        await click(hook('image.decorative'));
        await includes('alt: ""');
        await undo(described);
        await undo(plain);
        await select(image1);
        await ready();

        stage = 'crop window: an edge wraps the image in a group whose box is the window';
        const unit = await inch();
        // Native paint states the image in its own coordinates, whole; its group's fit and clip
        // are the group's. On screen, the browser's rectangle of that paint shows where it lands.
        const paintSvg = () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg[data-image]').getAttribute('data-image').split(' ').slice(3).join(' ')`,
            );
        const imageRect = () =>
            b.evaluate(
                `(()=>{const r=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg[data-image] > :is(image,use)').getBoundingClientRect();return[r.x,r.y,r.width,r.height]})()`,
            );
        // Chrome reports an image's box to the pixel. Firefox snaps an image's nested viewport to
        // device pixels in its own scaled coordinates, so under a group's scale its box moves by
        // a few pixels; the geometry itself is checked exactly in the native tests.
        const slack = browser === 'firefox' ? 4 : 1;
        const near = (got, want, label) =>
            got.forEach((v, i) =>
                assert(Math.abs(v - want[i]) <= slack, `${label}: ${got} against ${want}`),
            );
        const unwrapped = await imageRect();
        await click(hook('tool.crop'));
        await b.wait(async () => !!(await inFrame('[data-publishing-crop-handle=right]')));
        const right = await inFrame('[data-publishing-crop-handle=right]');
        await b.dragBy(right, -unit / 2, 0);
        const windowed = await includes(
            '\\group(x: 12.5mm, y: 12.5mm, width: 38.5mm, height: 31.875mm, clip: bounds){',
            'x: 0mm, y: 0mm, width: 51mm',
        );
        witness.windowed = windowed;
        const whole = (await paintSvg()).split(' ');
        assert.deepEqual(whole.slice(4, 8), whole.slice(8, 12), 'the image paints whole');
        near(await imageRect(), unwrapped, 'a crop moves nothing');

        stage = 'crop: dragging inside moves the image behind the window';
        // The crop keeps the image, now `#N+1`, and edits its group in place.
        await b.wait(async () => !!(await inFrame('[data-publishing-crop-window]')));
        const inside = await inFrame('[data-publishing-crop-window]');
        await b.dragBy(inside, unit / 4, unit / 4);
        const behind = await includes('x: 6.5mm, y: 6.5mm, width: 51mm');
        near(
            await imageRect(),
            [
                unwrapped[0] + unit * (6.5 / 25.4),
                unwrapped[1] + unit * (6.5 / 25.4),
                unwrapped[2],
                unwrapped[3],
            ],
            'the image moved by 6.5mm',
        );
        assert(
            behind.includes(
                '\\group(x: 12.5mm, y: 12.5mm, width: 38.5mm, height: 31.875mm, clip: bounds)',
            ),
            behind,
        );
        witness.behind = behind;

        stage = 'crop: a corner scales the complete composition';
        await b.wait(async () => !!(await inFrame('[data-publishing-crop-handle=se]')));
        const corner = await inFrame('[data-publishing-crop-handle=se]');
        await b.dragBy(corner, (unit * 3) / 4, (unit * 3) / 4);
        const scaled = await includes(
            '\\group(x: 12.5mm, y: 12.5mm, width: 57.5mm, height: 47.5mm, clip: bounds)',
            'x: 9.5mm, y: 9.5mm, width: 76mm',
        );
        witness.scaled = scaled;
        near(
            await imageRect(),
            [
                unwrapped[0] + unit * (9.5 / 25.4),
                unwrapped[1] + unit * (9.5 / 25.4),
                unwrapped[2] * (76 / 51),
                unwrapped[3] * (76 / 51),
            ],
            'the picture scaled with its window about the corner',
        );
        stage = 'crop: exact Undo restores bytes, step by step';
        await undo(behind);
        await undo(windowed);
        await undo(plain);
        // The image is `#N` again: choose it again.
        await click(hook('tool.select'));
        await select(image1);
        await click(hook('tool.crop'));
        await b.wait(async () => !!(await inFrame('[data-publishing-crop-handle=right]')));

        stage = 'a gesture across a changed publication is cancelled, not applied';
        {
            const edge = await inFrame('[data-publishing-crop-handle=right]');
            await b.hold(edge);
            await b.holdMove({ x: edge.x - unit / 2, y: edge.y });
            await b.evaluate(`document.querySelector(${jsHook('edit.undo')}).click()`);
            await b.wait(async () => (await source()) !== plain);
            await b.release({ x: edge.x - unit / 2, y: edge.y });
            await ready();
            assert.equal(await source(), document_, 'only the Undo happened');
            await click(hook('edit.redo'));
            await until(plain);
        }

        stage = 'fit once versus continuing to fit';
        await click(hook('tool.select'));
        await select(image1);
        await click(hook('tool.crop'));
        await b.wait(async () => !!(await inFrame('[data-publishing-crop-handle=bottom]')));
        {
            // A window taller than the image. Its bottom edge lands on a 51mm square.
            const bottom = await inFrame('[data-publishing-crop-handle=bottom]');
            await b.dragBy(bottom, 0, (unit * 3) / 4);
        }
        const boxed = await includes(
            '\\group(x: 12.5mm, y: 12.5mm, width: 51mm, height: 51mm, clip: bounds){',
        );
        witness.boxed = boxed;
        const uncovered = await imageRect();
        await click(hook('tool.select'));
        await select(wrapped);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHookKey('properties.image', wrapped, ':not([hidden])')})`,
            ),
        );
        // Cropping changes the window without resampling the image.
        await resolution('318 ppi', 'good');
        await choose(fieldControl('image.fit'), 'cover');
        const continuing = await includes('fit: cover');
        witness.continuing = continuing;
        // Cover scales the image by 8/5 into its square, centred at 81.6mm wide, 15.3mm
        // to the left. The rule keeps working with no other source change.
        const cover = await imageRect();
        near(
            cover,
            [
                uncovered[0] - unit * (15.3 / 25.4),
                uncovered[1],
                uncovered[2] * 1.6,
                uncovered[3] * 1.6,
            ],
            'cover places the image',
        );
        await select(wrapped);
        // Round down at the painted size, just below the warning boundary, as in print preflight.
        await resolution('199 ppi · Check size', 'check');
        stage = 'reflect a fitted picture about the crop center and undo it';
        await click(hook('object.flip-x'));
        const mirrored = await includes(
            'scale: (x: -100%, y: 100%)',
            'origin: (x: 25.5mm, y: 25.5mm)',
            'fit: cover',
        );
        assert.equal(mirrored.split('\\group').length, continuing.split('\\group').length);
        await undo(continuing);
        await select(wrapped);
        stage = 'fit once after undoing the flip';
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('image.fit-once')}).disabled`),
        );
        await click(hook('image.fit-once'));
        const once = await includes('x: -15.3mm', 'width: 81.6mm');
        assert(!once.includes('fit:'), 'no fit remains');
        assert(
            once.includes('\\group(x: 12.5mm, y: 12.5mm, width: 51mm, height: 51mm, clip: bounds)'),
        );
        witness.once = once;
        near(await imageRect(), cover, 'Fit once paints the same');
        await undo(continuing);

        stage = 'dragging an image its group fits moves the group the distance dragged';
        {
            // The cover fit scales the image by 8/5: the group moves by the page distance, not
            // by that in the image's own coordinates, and the image's bytes stay.
            await select(wrapped);
            const at = await inFrame(`[data-publishing-object=${JSON.stringify(wrapped)}] rect`);
            await b.dragBy(at, unit / 4, unit / 8);
            const moved = await includes(
                '\\group(fit: cover, x: 19mm, y: 15.5mm, width: 51mm, height: 51mm, clip: bounds){',
            );
            const image = (text) =>
                text.slice(text.indexOf('\\image(', text.indexOf('fit: cover')));
            assert.equal(image(moved), image(continuing));
            near(
                await imageRect(),
                [cover[0] + unit * (6.5 / 25.4), cover[1] + unit * (3 / 25.4), cover[2], cover[3]],
                'the picture moved with its group',
            );
            await undo(continuing);
            await select(wrapped);
        }

        stage = 'crop on a continuing fit writes where the fit put the image, then moves it';
        {
            await click(hook('tool.crop'));
            await b.wait(async () => !!(await inFrame('[data-publishing-crop-window]')));
            const before = await imageRect();
            const at = await inFrame('[data-publishing-crop-window]');
            await b.dragBy(at, unit / 4, 0);
            // From where the fit put it, 15.3mm left, a quarter inch right, to the nearest half mm.
            const moved = await includes('x: -9mm', 'width: 81.6mm');
            assert(!moved.includes('fit:'), 'a crop ends the fit');
            assert(
                moved.includes(
                    '\\group(x: 12.5mm, y: 12.5mm, width: 51mm, height: 51mm, clip: bounds)',
                ),
            );
            near(
                await imageRect(),
                [before[0] + unit / 4, before[1], before[2], before[3]],
                'the placed image moved a quarter inch, behind the same window',
            );
            await undo(continuing);
            await click(hook('tool.select'));
        }
        await undo(boxed);
        await undo(plain);

        stage = 'layers: the indicator says what a drop means before it happens';
        await click(hook('tool.select'));
        await click(`${hook('pages.list')} button`);
        const original = await source();
        assert.equal(original, plain);
        await hasRows(
            image1,
            'b',
            'group',
            'a',
            'group',
            'turned-note',
            'group',
            'plate',
            'mark',
            't',
        );
        // Each group by what it holds; the SDK below reaches the same nodes of the same source.
        const g = await holder(await key('a')),
            spun = await holder('turned-note'),
            outer = await holder(await key('plate'));
        witness.g = g;
        witness.spun = spun;
        witness.b = await key('b');
        witness.mark = await key('mark');
        const grip = await gripPoint(await key('b'));
        let reading = await during(grip, () => rowPoint('t', 0.5), said);
        assert.equal(reading.shown, false, 'over a leaf there are two readings, so no drop');
        assert.match(reading.text, /drop on the line/);
        await b.holdMove(await rowPoint('t', 0.1));
        await b.wait(async () => (await said()).kind === 'restack');
        reading = await said();
        assert.equal(reading.text, 'Restack in front of t');
        await b.holdMove(await rowPoint(g, 0.5));
        await b.wait(async () => (await said()).kind === 'into');
        assert.equal((await said()).text, 'Move into the group, at its front');
        await b.holdMove(await rowPoint(await key('a'), 0.9));
        await b.wait(async () => (await said()).text.startsWith('Move into the group,'));
        assert.equal((await said()).text, 'Move into the group, behind the rectangle');
        // Released over a leaf's middle: nothing happens, and the reason stays.
        await b.holdMove(await rowPoint('t', 0.5));
        await b.wait(async () => /drop on the line/.test((await said()).text));
        await b.release(await rowPoint('t', 0.5));
        await message(hook('layers.status'), 'drop on the line');
        assert.equal(await source(), original);

        stage = 'layers: dragging a shape or artwork clips or masks a group';
        const lens = await chipPoint('lens');
        reading = await during(lens, () => rowPoint(g, 0.5), said);
        assert.equal(reading.kind, 'clip');
        assert.equal(reading.text, 'Clip the group with lens');
        await b.holdMove(await rowPoint(await key('b'), 0.5));
        await b.wait(async () => (await said()).kind === 'none');
        // An image clips through a group holding it; this one has none.
        await b.holdMove(await rowPoint(image1, 0.5));
        await b.wait(async () => /group this image/.test((await said()).text));
        assert.equal((await said()).kind, 'none');
        await b.holdMove(await rowPoint(g, 0.5));
        await b.wait(async () => (await said()).text === 'Clip the group with lens');
        await b.release(await rowPoint(g, 0.5));
        const clipped = await includes('clip: lens');
        witness.clipped = clipped;
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${JSON.stringify(row(g) + ` ${hook('layers.badge')}[data-badge=effect]`)})`,
            ),
        );
        await undo(original);
        const fade = await chipPoint('fade');
        reading = await during(fade, () => rowPoint(g, 0.5), said);
        assert.equal(reading.kind, 'mask');
        assert.equal(reading.text, 'Mask the group with fade');
        await b.release(await rowPoint(g, 0.5));
        await includes('mask: fade');
        await undo(original);
        assert(clipped);

        stage = 'layers: a drop restacks and reparents through the checked action';
        await dropRow(await key('b'), 't', 0.1);
        await hasRows(
            image1,
            'group',
            'a',
            'group',
            'turned-note',
            'group',
            'plate',
            'mark',
            'b',
            't',
        );
        const restacked = await source();
        witness.restacked = restacked;
        assert(
            restacked.indexOf('fill:(r:20,g:0,b:0)') < restacked.indexOf('fill:(r:200,g:40,b:40)'),
            restacked,
        );
        await ready();
        await undo(original);
        await dropRow(await key('b'), g, 0.5);
        const reparented = await includes('fill:(r:20,g:0,b:0))\n  }');
        witness.reparented = reparented;
        await hasRows(
            image1,
            'group',
            'b',
            'a',
            'group',
            'turned-note',
            'group',
            'plate',
            'mark',
            't',
        );
        assert(
            reparented.indexOf('fill:(r:20,g:0,b:0)') > reparented.indexOf('fill:(r:10,g:0,b:0)'),
        );
        await undo(original);

        stage = 'a group holds what it can, and says so when it cannot';
        // Into a rotation a group keeps its appearance with a matrix of its own, as one Undo step.
        await dropRow(g, outer, 0.5);
        await includes('matrix: [');
        await undo(original);
        // A leaf holds no matrix: out of a rotation it refuses, and says why.
        await dropRow(await key('plate'), g, 0.5);
        await b.wait(() => b.evaluate(`${jsRefusal}.includes('differ by more than a move')`));
        assert.equal(await source(), original);
        await pick(spun);
        await click(hook('object.ungroup'));
        await b.wait(() => b.evaluate(`${jsRefusal}.includes('cannot be rewritten as one')`));
        assert.equal(await source(), original);

        stage = 'a drag in Layers begun before its rows follow an Undo';
        // The rows stand until the drag ends, then follow the text, and the next drag is made.
        {
            const keys = () =>
                b.evaluate(
                    `[...document.querySelectorAll(${jsHook('layers.list', ' li')})].map((e)=>e.dataset.layer).join(' ')`,
                );
            await dropRow(await key('b'), g, 0.5);
            await until(reparented);
            await queriesQuiet(b);
            const graph = await holdReads(b, 'publishing-state');
            await undo(original);
            const old = await keys(),
                grip = await gripPoint(g);
            await b.hold(grip);
            await b.holdMove({ x: grip.x, y: grip.y + 6 });
            await graph.release();
            await queriesQuiet(b);
            assert.equal(await keys(), old, `${stage}: the rows stand under the pointer`);
            await b.release(grip);
            await b.wait(async () => (await keys()) !== old);
            assert.equal(await source(), original, `${stage}: let go where it was`);
        }
        await dropRow(await key('b'), g, 0.5);
        await until(reparented);
        await undo(original);

        stage = 'object style on a group is one action, clear and undo keep its children';
        await pick(g);
        await groupReady();
        const style = fieldControl('object-style.choice');
        await b.wait(() => b.evaluate(`!!document.querySelector(${JSON.stringify(style)})`));
        await chooseValue(b, style, 'faint');
        const faint = await includes('\\group(style: faint){');
        await ready();
        await groupReady();
        await chooseValue(b, style, '');
        await until(original);
        await undo(faint);
        await undo(original);

        stage = 'group inspector writes one field at a time';
        await pick(g);
        await groupReady();
        await fill(fieldControl('group.opacity'), '50');
        const faded = await includes('opacity: 50%');
        await fill(fieldControl('group.x'), '1/4in');
        const across = await includes('x: 18pt, y: 0pt, ');
        await fill(fieldControl('group.y'), '-0.5in');
        await includes('x: 18pt, y: -36pt, ');
        await undo(across);
        await undo(faded);
        await undo(original);
        // A blend mode (LANGUAGE §5): one Undo step, painted in the preview as the SVG says.
        await pick(g);
        await groupReady();
        await chooseValue(b, fieldControl('group.blend'), 'multiply');
        const blended = await includes('blend: multiply');
        await ready();
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('g[style="mix-blend-mode:multiply"]')`,
            ),
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsFieldControl('group.blend')}).value==='multiply'`,
            ),
        );
        await chooseValue(b, fieldControl('group.blend'), '');
        await until(original);
        await undo(blended);
        await undo(original);
        // A skew (LANGUAGE §5): x's angle, one Undo step; empty removes it.
        await pick(g);
        await groupReady();
        await fill(fieldControl('group.skew'), '15');
        const skewed = await includes('skew: 15deg');
        await ready();
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsFieldControl('group.skew')}).value==='15'`),
        );
        await fill(fieldControl('group.skew-y'), '-1/2');
        const bothSkews = await includes('skew: (x: 15deg, y: -0.5deg)');
        await ready();
        await fill(fieldControl('group.skew'), '12');
        await includes('skew: (x: 12deg, y: -0.5deg)');
        await undo(bothSkews);
        await undo(skewed);
        await fill(fieldControl('group.skew'), '');
        await until(original);
        await undo(skewed);
        await undo(original);
        // An arrangement (LANGUAGE §5): one Undo step each; a grid comes with its count, and
        // the gap belongs to the arrangement.
        stage = 'group inspector arranges a group: row, column or grid, and its gap';
        await pick(g);
        await groupReady();
        await chooseValue(b, fieldControl('group.arrange'), 'grid');
        const gridded = await includes('arrange: grid, columns: 2');
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsFieldControl('group.gap')}).disabled`),
        );
        await fill(fieldControl('group.gap'), '3mm');
        await includes('gap: 3mm');
        await undo(gridded);
        await undo(original);

        stage = "group inspector clips a group to its children's outline";
        await pick(g);
        await groupReady();
        await chooseValue(b, fieldControl('group.clip'), 'outline');
        const outlined = await includes('clip: outline');
        await ready();
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('clipPath')`,
            ),
        );
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsFieldControl('group.clip')}).value==='outline'`),
        );
        assert.ok(outlined.includes('clip: outline'));
        await undo(original);

        stage = 'a selected graphic shows its own Properties, with group effects on its wrapper';
        await pick(await key('mark'));
        await b.wait(
            async () =>
                (await b.evaluate(
                    `!!document.querySelector(${jsHook('group.x')}).closest('[hidden]') && document.querySelector(${jsHook('properties.title')}).textContent!=='Group'`,
                )) === true,
        );
        assert.equal(await source(), original);

        stage = 'one object turns and flips about its own center without taking its siblings';
        const transformValue = (selector, value) =>
            b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.closest('[hidden]')&&e.value===${JSON.stringify(value)}})()`,
                ),
            );
        await transformValue(fieldControl('group.rotation'), '');
        const markBefore = await key('mark');
        stage = 'move the top left grip and undo position and size together';
        await select(markBefore);
        const nw = await inFrame(`[data-publishing-object="${markBefore}"] [data-grip="nw"]`);
        assert(nw);
        await b.dragBy(nw, unit / 8, unit / 8);
        // An eighth of an inch to the hundredth, the corner across from the grip where it was.
        const resized = await includes('x:0.63in', 'y:7.63in');
        assert.equal(
            resized,
            original.replace(
                'x:0.5in,y:7.5in,width:0.5in,height:0.5in',
                'x:0.63in,y:7.63in,width:0.37in,height:0.37in',
            ),
        );
        await undo(original);
        stage = 'drag the square’s rotation handle clockwise around its center and undo';
        await select(markBefore);
        const turnGrip = await inFrame(`[data-publishing-turn="${markBefore}"]`);
        assert(turnGrip);
        const pivot = await inFrame(`[data-publishing-object="${markBefore}"] rect`);
        await b.drag(turnGrip, { x: pivot.x + pivot.y - turnGrip.y, y: pivot.y });
        const dragged = await includes('origin: (x: 0.75in, y: 7.75in)');
        assert.match(dragged, /rotation: -(?:8[7-9]|9[0-3])deg/);
        await undo(original);
        await pick(await key('mark'));
        await transformValue(fieldControl('group.rotation'), '');
        stage = 'turn the square through Properties';
        await fill(fieldControl('group.rotation'), '90');
        const rotatedMark = await includes('rotation: 90deg', 'origin: (x: 0.75in, y: 7.75in)');
        const markAfter = await key('mark');
        assert.equal(markAfter, '#' + (Number(markBefore.slice(1)) + 1));
        await transformValue(fieldControl('group.rotation'), '90');
        const markCenter = () =>
            b.evaluate(
                `(()=>{const g=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object="${markAfter}"]');if(!g)return null;const m=g.closest('svg.page').getScreenCTM().inverse().multiply(g.getScreenCTM()),p=new DOMPoint(.75,7.75).matrixTransform(m);return [p.x,p.y,m.a*m.d-m.b*m.c]})()`,
            );
        const centered = async (area) => {
            // The page can be current before Select has drawn its handles. Read
            // the exact ordinal and its geometry together on the same DOM.
            let center;
            await b.wait(async () => !!(center = await markCenter()));
            const [x, y, det] = center;
            assert.ok(Math.hypot(x - 0.75, y - 7.75) < 0.0001, JSON.stringify({ x, y }));
            assert.ok(Math.abs(det - area) < 0.0001, String(det));
        };
        await centered(1);
        stage = 'toolbar and Object menu turn the selected leaf within its same wrapper';
        await click(hook('transform.rotate-left'));
        const twice = await includes('rotation: 180deg');
        await transformValue(fieldControl('group.rotation'), '180');
        await centered(1);
        await click(hook('menu.object'));
        await click(hook('object-menu.rotate-right'));
        await until(rotatedMark);
        await transformValue(fieldControl('group.rotation'), '90');
        await undo(twice);
        await undo(rotatedMark);
        await pick(markAfter);
        await transformValue(fieldControl('group.rotation'), '90');
        await click(hook('object.flip-x'));
        const reflectedMark = await includes('scale: (x: -100%, y: 100%)');
        await transformValue(fieldControl('group.scale-x'), '-100');
        await centered(-1);
        await fill(fieldControl('group.scale-y'), '50');
        const scaledMark = await includes('scale: (x: -100%, y: 50%)');
        await transformValue(fieldControl('group.scale-y'), '50');
        await centered(-0.5);
        stage = 'a flip preserves the other axis and the exact scale';
        await click(hook('transform.flip-x'));
        const positive = await includes('scale: (x: 100%, y: 50%)');
        await centered(0.5);
        await click(hook('menu.object'));
        await click(hook('object-menu.flip-y'));
        await includes('scale: (x: 100%, y: -50%)');
        await centered(-0.5);
        await undo(positive);
        await undo(scaledMark);
        await pick(markAfter);
        await transformValue(fieldControl('group.scale-x'), '-100');
        await click(hook('object.flip-y'));
        const flippedMark = await includes('scale: (x: -100%, y: -50%)');
        await transformValue(fieldControl('group.scale-y'), '-50');
        await centered(0.5);
        await fill(fieldControl('group.opacity'), '25');
        const faintMark = await includes('opacity: 25%');
        assert.equal(faintMark.split('\\group').length, original.split('\\group').length + 1);
        await undo(flippedMark);
        await undo(scaledMark);
        await undo(reflectedMark);
        await undo(rotatedMark);
        await undo(original);

        stage = 'a text frame gets one group and keeps its thread';
        await pick('t');
        await transformValue(fieldControl('group.rotation'), '');
        await fill(fieldControl('group.rotation'), '-15');
        const rotatedFrame = await includes('rotation: -15deg', 'origin: (x: 4.5in, y: 7.5in)');
        assert.ok(rotatedFrame.includes('\\story(s,through:[t])'));
        await undo(original);

        stage = 'a frame shares one effects group and each setting undoes separately';
        await pick('t');
        await transformValue(fieldControl('group.blend'), '');
        await click(hook('group.shadow-on'));
        const shadowFrame = await includes('shadow: black');
        await transformValue(fieldControl('group.shadow-blur'), '1mm');
        await fill(fieldControl('group.shadow-blur'), '2');
        const blurredFrame = await includes('shadow: (paint: black, blur: 2mm)');
        await transformValue(fieldControl('group.shadow-blur'), '2mm');
        await chooseValue(b, fieldControl('group.blend'), 'multiply');
        const mixedFrame = await includes('blend: multiply');
        await transformValue(fieldControl('group.blend'), 'multiply');
        await fill(fieldControl('group.feather'), '1');
        const softFrame = await includes('feather: 1mm');
        await transformValue(fieldControl('group.feather'), '1mm');
        await click(hook('group.glow-on'));
        const brightFrame = await includes('glow: white');
        assert.equal(brightFrame.split('\\group').length, original.split('\\group').length + 1);
        assert.equal(brightFrame.includes('origin:'), false);
        await undo(softFrame);
        await undo(mixedFrame);
        await undo(blurredFrame);
        await undo(shadowFrame);
        await undo(original);

        stage = 'a handle under a transform moves by an exact local delta';
        const plateKey = await key('plate');
        // Its turned group holds it, the plate painted at (5in, 1in) of the page.
        await selectInside(plateKey, 0, 5, 1);
        // Rotated a quarter turn clockwise: down the page is +x in the group's coordinates.
        const plate = await inFrame(`[data-publishing-object="${plateKey}"] rect`);
        await b.dragBy(plate, 0, unit / 2);
        await includes('\\rectangle(x:0.5in,y:0in,width:1in,height:1in,fill:(r:20,g:40,b:60))');
        await undo(original);
        await b.wait(async () => !!(await inFrame(`[data-publishing-object="${plateKey}"]`)));
        const transformHandle = await b.evaluate(
            `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object="${plateKey}"]').getAttribute('transform')`,
        );
        assert.match(transformHandle, /^matrix\(0 1 -1 0 5\.5 0\.5\)$/);

        stage = 'text in a rotated frame takes a caret where it paints';
        await click(hook('tool.text'));
        await ready();
        await b.wait(async () => !!(await inFrame('[data-publishing-guide=turned-note] rect')));
        const turned = await inFrame('[data-publishing-guide=turned-note] rect');
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().framesKnown`,
            ),
        );
        await b.click(turned.x, turned.y);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().story==='turned'`,
            ),
        );
        await b.type('Q');
        await b.wait(async () =>
            /\\story\(turned,through:\[turned-note\]\)\{[^}]*Q/.test(await source()),
        );
        await ready();
        await undo(original);
        // Ordinary text elsewhere on the page keeps its caret.
        const words = await pagePoint(0, 4, 7.2);
        await b.click(words.x, words.y);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
            ),
        );

        stage = 'a decoration: a read-only row of its page, removed and restored in Decorations';
        const pageButtons = await b.evaluate(
            `document.querySelectorAll(${jsHook('pages.list', ' button')}).length`,
        );
        assert(pageButtons >= 2);
        await click(hook('tool.select'));
        await b.evaluate(
            `[...document.querySelectorAll(${jsHook('pages.list', ' li button')})].find(e=>/notes/.test(e.getAttribute('aria-label')||'')).click()`,
        );
        await b.wait(async () => (await rows()).includes('@decoration:wash'));
        assert.match(
            await b.evaluate(
                `document.querySelector(${JSON.stringify(row('@decoration:wash'))}).textContent`,
            ),
            /wash \(decoration\)/,
        );
        const decorated = await source();
        // A page notes makes paints notes's decorations.
        await click(hook('decoration.open'));
        await message(hook('decoration.current'), 'Paints wash');
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('decoration.remove-last')}).disabled`),
        );
        await click(hook('decoration.remove-last'));
        const undecorated = await includes('\\paginate(notes,decorations:none){More words.}');
        witness.undecorated = undecorated;
        await b.wait(async () => !(await rows()).includes('@decoration:wash'));
        await undo(decorated);
        await b.wait(async () => (await rows()).includes('@decoration:wash'));

        stage = 'Hide is this workspace only: no source, no Undo step';
        await click(hook('tool.select'));
        await click(`${hook('pages.list')} button`);
        await b.wait(async () => (await rows()).includes('mark'));
        const markKey = await key('mark');
        const marked = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path[data-graphic]')].filter(e=>e.getAttribute('fill')==='#c82828').map(e=>e.style.visibility)`,
            );
        assert.deepEqual(await marked(), [''], 'the mark paints');
        // This document declares no layers: nothing is non-printing, and there is no list.
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('document-layers.panel')}).hidden`),
            true,
        );
        assert.equal(
            await b.evaluate(
                `!!document.querySelector(${JSON.stringify(row(markKey) + ` ${hook('layers.badge')}[data-badge=output]`)})`,
            ),
            false,
        );
        const before = await state();
        await click(`${row(markKey)} ${hook('layers.visibility')}`);
        await b.wait(async () => (await marked())[0] === 'hidden');
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${JSON.stringify(row(markKey) + ` ${hook('layers.badge')}[data-badge=hidden]`)})`,
            ),
        );
        assert.equal((await state()).source, before.source, 'Hide changes no source');
        assert.equal((await state()).cursor, before.cursor, 'Hide takes no Undo step');
        await click(`${row(markKey)} ${hook('layers.visibility')}`);
        await b.wait(async () => (await marked())[0] === '');
        assert.equal((await state()).source, before.source);

        stage = 'the bundled example opens and its image crops';
        {
            const bytes = await fs.readFile('examples/composition.litryn', 'utf8');
            await click(hook('file.examples'));
            await b.wait(() =>
                b.evaluate(`!!document.querySelector(${jsHook('examples.list', ' button')})`),
            );
            await b.evaluate(
                `[...document.querySelectorAll(${jsHook('examples.list', ' button')})].find((e)=>e.textContent==='Composition'||e.closest('article')?.textContent.includes('Composition')).click()`,
            );
            await b.wait(async () => (await source()) === bytes);
            await ready();
            // The proof mark is on the non-printing notes layer: the editor paints it and Layers
            // marks it; Document layers clears Non-printing in one source edit, and Undo
            // restores the bytes.
            // It has no id: its row is its `#N`, the handle standing at 5in, 8.5in.
            await click(hook('tool.select'));
            await b.wait(async () => !!(await keyAt(5, 8.5)));
            const proofMark = await keyAt(5, 8.5);
            await b.wait(async () => (await rows()).includes(proofMark));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(row(proofMark) + ` ${hook('layers.badge')}[data-badge=output]`)})?.textContent==='non-printing'`,
                ),
            );
            assert.equal(
                await b.evaluate(
                    `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path[data-graphic]')].filter(e=>e.getAttribute('fill')==='#c82828').length`,
                ),
                1,
            );
            // Layers tags it; Properties › Layers (File › Document Settings) sets it.
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('document-layers.list', ' li[data-document-layer=notes]')}).textContent.includes('non-printing')`,
                ),
                true,
            );
            await openComposition(b);
            const switches = () =>
                b.evaluate(
                    `[...document.querySelectorAll(${jsHook('document-layers.non-printing')})].map((s)=>[s.closest('[data-document-layer]').dataset.documentLayer,s.getAttribute('aria-checked')==='true'])`,
                );
            await b.wait(async () => (await switches()).length === 2);
            assert.deepEqual(await switches(), [
                ['notes', true],
                ['art', false],
            ]);
            await click(`[data-document-layer=notes] ${hook('document-layers.non-printing')}`);
            await until(bytes.replace(', non-printing: notes', ''));
            await undo(bytes);
            // The cropped river has no id: it is the page's back-most image, so its row is the
            // last image row in Layers, front first, keyed `#N` as the canvas keys it.
            const cropped = await b.evaluate(
                `[...document.querySelectorAll(${jsHook('layers.list', ' li[data-kind=image]')})].at(-1).dataset.layer`,
            );
            assert.match(cropped, /^#[0-9]+$/);
            await select(cropped);
            await click(hook('tool.crop'));
            await b.wait(async () => !!(await inFrame('[data-publishing-crop-handle=bottom]')));
            const unitHere = await inch();
            const edge = await inFrame('[data-publishing-crop-handle=bottom]');
            await b.dragBy(edge, 0, -unitHere / 2);
            // The image sits in a group with clip: bounds: the edge changes that group's box.
            await includes('\\group(x: 1in, y: 1in, width: 2in, height: 1in, clip: bounds){');
            await undo(bytes);
            // The scaled text keeps its handle under two transforms.
            await click(hook('tool.select'));
            await b.wait(
                async () => !!(await inFrame('[data-publishing-object=scaled-note] rect')),
            );
            await click(hook('tool.text'));
            await ready();
        }
        await open(document_);

        stage = 'a figure is selected on the page, and shows its semantic fields';
        {
            const figured = [
                '\\artwork(plot){\\rectangle(x:0in,y:0in,width:2in,height:2in,fill:(r:30,g:60,b:90))}',
                '\\paginate(s){Words before.',
                '',
                '\\figure(plot-one){\\group(width:2in,height:2in,alt:"A plot"){\\plot}\\caption{The plot.}}',
                '',
                'Words after.}',
                '',
            ].join('\n');
            await open(figured);
            await click(hook('tool.text'));
            await ready();
            const painted = await inFrame('[data-figure] path');
            await b.click(painted.x, painted.y);
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('structure.figure-form')}).hidden`),
            );
            assert.equal(
                await b.evaluate(`document.querySelector(${jsHook('figure.alt')}).value`),
                'A plot',
            );
            assert.equal(await source(), figured, 'Selecting a figure changes nothing');
        }

        stage = 'one artwork, two uses: each is a row of its own, edited through its artwork';
        {
            const reused = [
                '\\let(rust:(r:160,g:70,b:40))',
                '\\artwork(brand,inputs:(tone:(r:30,g:60,b:90),size:1in)){\\rectangle(x:0in,y:0in,width:size,height:1in,fill:tone)}',
                '\\story(note,through:[words]){Words.}',
                '\\page(q,width:8in,height:10in){',
                '  \\frame(words,x:1in,y:5in,width:3in,height:1in)',
                '  \\brand(x:1in,y:1in)',
                '  \\brand(x:3in,y:1in)',
                '}',
                '',
            ].join('\n');
            await open(reused);
            await click(hook('tool.select'));
            // A use has no id: its row is keyed by its node, and named by its artwork.
            const uses = await b.evaluate(
                `[...document.querySelectorAll((${jsHook('layers.list', ' [data-layer^="#"] ')}+${jsHook('layers.select')}))].map((e)=>e.textContent)`,
            );
            assert.deepEqual(
                uses.filter((t) => t.includes('brand')),
                ['brand (use)', 'brand (use)'],
                JSON.stringify(uses),
            );
            const second = await b.evaluate(
                `[...document.querySelectorAll(${jsHook('layers.list', ' [data-layer^="#"]')})].filter((e)=>e.textContent.includes('brand (use)'))[1].dataset.layer`,
            );
            await click(row(second) + ` ${hook('layers.select')}`);
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('artwork-use.panel')}).hidden`),
            );
            assert.match(
                await b.evaluate(
                    `document.querySelector(${jsHook('artwork-use.scope')}).textContent`,
                ),
                /Use of artwork brand/,
            );
            assert.equal(await source(), reused, 'Selecting a use changes nothing');
            // The use inspector (LANGUAGE §3): one field per input of its artwork, its default
            // as the placeholder; each change is one source edit of this use alone.
            const inputs = () =>
                b.evaluate(
                    `[...document.querySelectorAll(${jsHook('artwork-use.inputs', ' input')})].map((e)=>[e.dataset.input,e.value,e.placeholder])`,
                );
            assert.deepEqual(await inputs(), [
                ['tone', '', '(r:30,g:60,b:90)'],
                ['size', '', '1in'],
            ]);
            await fill(`${hook('artwork-use.inputs')} input[data-input="tone"]`, 'rust');
            // Layers lists front first: the second row is the first use in source.
            const toned = await includes('\\brand(x:1in,y:1in,tone:rust)');
            assert.ok(toned.includes('\\brand(x:3in,y:1in)\n'), 'the other use is unchanged');
            await b.wait(async () => (await inputs())[0][1] === 'rust');
            await fill(`${hook('artwork-use.inputs')} input[data-input="size"]`, '2in');
            const sized = await includes('\\brand(x:1in,y:1in,tone:rust,size:2in)');
            // A value of another kind refuses, and says so; source is unchanged.
            await fill(`${hook('artwork-use.inputs')} input[data-input="size"]`, 'rust');
            await message(hook('layers.status'), 'size takes a value');
            assert.equal(await source(), sized);
            // Empty takes the artwork's default again: the value goes from this use.
            await fill(`${hook('artwork-use.inputs')} input[data-input="tone"]`, '');
            await includes('\\brand(x:1in,y:1in,size:2in)');
            await b.wait(
                async () => JSON.stringify((await inputs()).map((i) => i[1])) === '["","2in"]',
            );
            // A use's size (LANGUAGE §5 "Placed pictures size alike"): one length scales it in
            // proportion and the other field shows what follows; the other length replaces it;
            // empty is its natural size again; a length that is not positive refuses.
            const plain = await source();
            const sizes = () =>
                b.evaluate(
                    `[${jsHook('artwork-use.width')},${jsHook('artwork-use.height')}].map((h)=>document.querySelector(h).value)`,
                );
            assert.deepEqual(await sizes(), ['', '']);
            await fill(hook('artwork-use.width'), '4in');
            const wide = await includes('\\brand(x:1in,y:1in,size:2in,width:4in)');
            await b.wait(async () => JSON.stringify(await sizes()) === '["288pt","144pt"]');
            await fill(hook('artwork-use.height'), '1in');
            const low = await includes('\\brand(x:1in,y:1in,size:2in,height:1in)');
            await b.wait(async () => JSON.stringify(await sizes()) === '["144pt","72pt"]');
            await fill(hook('artwork-use.height'), '0in');
            await message(hook('layers.status'), "A use's size is one positive length");
            assert.equal(await source(), low);
            await fill(hook('artwork-use.height'), '');
            await includes('\\brand(x:1in,y:1in,size:2in)\n');
            await undo(low);
            await undo(wide);
            await undo(plain);
            await undo(sized);
            await undo(toned);
            await undo(reused);
        }

        stage = 'Place on Page writes a use of an artwork, and its inspector edits what it gives';
        {
            // LANGUAGE §3: Layers › Shapes and artwork places a use at the end of the chosen
            // page's body, drawn where its artwork is drawn; an input with no default takes a
            // field of its own, and leaving it empty refuses with the problem named.
            const declared = [
                '\\let(star:\\ellipse(width:1in,height:1in))',
                '\\artwork(badge,inputs:(ink:color)){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:ink)}',
                '\\artwork(brand,inputs:(size:1in)){\\rectangle(x:2in,y:2in,width:size,height:1in,fill:black)}',
                '\\page(q,width:8in,height:10in){',
                '  \\rectangle(x:5in,y:5in,width:1in,height:1in,fill:black)',
                '}',
                '',
            ].join('\n');
            await open(declared);
            await click(hook('tool.select'));
            const chip = (id) => `${hook('layers.source')}[data-source=${id}]`;
            await b.wait(() =>
                b.evaluate(`!!document.querySelector(${JSON.stringify(chip('brand'))})`),
            );
            assert.deepEqual(
                await b.evaluate(
                    `[...document.querySelectorAll(${jsHook('layers.source-input')})].map((e)=>[e.dataset.testKey,e.placeholder])`,
                ),
                [['ink', 'ink: color']],
            );
            await click(`${chip('badge')} ${hook('layers.source-place')}`);
            await message(
                hook('layers.status'),
                'badge not placed: This artwork has an input with no default',
            );
            assert.equal(await b.evaluate(jsRefusal), '', 'the field says it once');
            await message(hook('layers.status'), 'badge is placed on the page chosen in Pages');
            assert.equal(await source(), declared, 'a refused placement changes nothing');
            // What is typed in a row of the list stays through a change elsewhere, the keyboard
            // with it: a new name for star, then ink for badge typed while the reading of brand
            // placed comes (held here until then).
            const name = `${chip('star')} ${hook('layers.source-name')}`;
            const ink = `${chip('badge')} ${hook('layers.source-input')}`;
            const typed = (selector) =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return [e===document.activeElement,e.value,e.selectionStart,e.selectionEnd]})()`,
                );
            await click(name);
            await b.key('a', ['Control']);
            await b.type('sun');
            const reads = await holdReads(b, 'publishing-state');
            await click(`${chip('brand')} ${hook('layers.source-place')}`);
            await b.wait(async () => (await source()).includes('fill:black)\n  \\brand\n}\n'));
            await b.wait(async () => (await reads.held()) > 0);
            await click(ink);
            await b.type('white');
            await reads.release();
            const branded = await includes('fill:black)\n  \\brand\n}\n');
            await b.wait(() =>
                b.evaluate(
                    `[...document.querySelectorAll(${jsHook('layers.list', ' li')})].some((e)=>e.textContent.includes('brand (use)'))`,
                ),
            );
            assert.deepEqual(await typed(ink), [true, 'white', 5, 5], 'badge keeps its ink typed');
            assert.equal((await typed(name))[1], 'sun', 'star its new name');
            await click(`${chip('badge')} ${hook('layers.source-place')}`);
            const badged = await includes('  \\brand\n  \\badge(ink: white)\n}\n');
            // The placed use is a row of its own; its inspector edits what it gives.
            const use = await b.evaluate(
                `[...document.querySelectorAll(${jsHook('layers.list', ' [data-layer^="#"]')})].find((e)=>e.textContent.includes('badge (use)')).dataset.layer`,
            );
            await click(row(use) + ` ${hook('layers.select')}`);
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('artwork-use.panel')}).hidden`),
            );
            const given = `${hook('artwork-use.inputs')} input[data-input="ink"]`;
            await fill(given, 'black');
            const inked = await includes('\\badge(ink: black)');
            // Renamed, star's row goes with what it held, and sun's shows its name; the use's
            // inspector keeps what is typed in it, and the keyboard, while that reading comes.
            assert.equal((await typed(name))[1], 'sun', 'still typed after those changes');
            const renaming = await holdReads(b, 'publishing-state');
            await click(`${chip('star')} ${hook('layers.source-rename')}`);
            await b.wait(async () => (await source()).includes('\\let(sun:\\ellipse'));
            await b.wait(async () => (await renaming.held()) > 0);
            await click(given);
            await b.key('a', ['Control']);
            await b.type('red');
            await renaming.release();
            await includes('\\let(sun:\\ellipse');
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${JSON.stringify(chip('star'))})`),
            );
            assert.equal((await typed(`${chip('sun')} ${hook('layers.source-name')}`))[1], 'sun');
            assert.deepEqual(await typed(given), [true, 'red', 3, 3], "the use's ink stays typed");
            // As it was when it took the keyboard, it writes nothing when it leaves it.
            await b.key('a', ['Control']);
            await b.type('black');
            await undo(inked);
            await undo(badged);
            await undo(branded);
            await undo(declared);
        }

        stage =
            "a \\body in an artwork frame's other text shows each use's body; one in a body is unknown";
        {
            // LANGUAGE §3: `\body` stands anywhere in an artwork frame's text; written in a
            // use's own body it is no `\body` of the frame's, an unknown command located there.
            const shown = [
                '\\artwork(tag){\\frame(t,x:0in,y:0in,width:3in,height:1in){Tag: \\emph{\\body} end}}',
                '\\page(q,width:8in,height:10in){',
                '  \\tag(x:1in,y:1in){Methods}',
                '  \\tag(x:1in,y:3in){Results}',
                '}',
                '',
            ].join('\n');
            // The toggle reads "No problems" with no error, "N problems" with N.
            const problems = (count) =>
                b.wait(() =>
                    b.evaluate(
                        `Number(/^(\\d+) problem/.exec(document.querySelector(${jsHook('problems.toggle')}).textContent)?.[1]??0)===${count}`,
                    ),
                );
            await open(shown);
            await problems(0);
            // Refused, the preview keeps what it showed: opened without waiting for a new one.
            const nested = shown.replace('{Results}', '{Results \\body}');
            const at = path.join(directory, 'nested-body.litryn');
            await fs.writeFile(at, nested);
            await b.files(hook('file.open-input'), [at]);
            await b.wait(async () => (await source()) === nested);
            await problems(1);
            await open(shown);
            await problems(0);
        }

        stage = "objects in a use's body and a decoration's body stand in the artwork frame's text";
        {
            // LANGUAGE §3, §5: a drawn shape or an artwork's use giving its inputs written in a
            // use's body, or in a decoration's, stands in its line where the frame shows `\body`,
            // as in the frame's own text; each shape more paints one more rust shape.
            const objects = (extra) =>
                [
                    '\\let(rust:(r:180,g:80,b:40))',
                    '\\artwork(dot,inputs:(tone:(r:0,g:0,b:0))){\\rectangle(width:3mm,height:3mm,fill:tone)}',
                    '\\artwork(tag){\\frame(t,x:0in,y:0in,width:3in,height:1in){Tag \\dot(tone:rust): \\body}}',
                    '\\paginate(r,width:6in,height:4in,decorations:[\\tag{Notes \\rectangle(width:2mm,height:4mm,fill:rust)}]){Text.}',
                    '\\page(q,width:6in,height:4in){',
                    `  \\tag(x:1in,y:1in){Methods \\rectangle(width:4mm,height:2mm,fill:rust)${extra}}`,
                    '}',
                    '',
                ].join('\n');
            const rust = () =>
                b.evaluate(
                    `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path,svg.page rect')].filter((e)=>getComputedStyle(e).fill==='rgb(180, 80, 40)').length`,
                );
            const problems = (count) =>
                b.wait(() =>
                    b.evaluate(
                        `Number(/^(\\d+) problem/.exec(document.querySelector(${jsHook('problems.toggle')}).textContent)?.[1]??0)===${count}`,
                    ),
                );
            await open(objects(''));
            await problems(0);
            // The frame's dot and the decoration's shape on the paginate's page, the dot, the
            // body's shape on the designed page.
            await b.wait(async () => (await rust()) >= 4);
            const before = await rust();
            await open(objects(' and \\dot(tone:rust)'));
            await problems(0);
            await b.wait(async () => (await rust()) === before + 1);
        }

        stage = "an artwork frame's fill from its input, given by a use and a decoration";
        {
            // LANGUAGE §3: `fill: band` reads the frame's artwork's colour input; the
            // decoration and the use each give their own, and a use giving rust paints one more
            // rust box than a use giving its default.
            const banded = (tone) =>
                [
                    '\\let(rust:(r:180,g:80,b:40))',
                    '\\artwork(tag,inputs:(band:white)){\\frame(t,x:0in,y:0in,width:3in,height:1in,fill:band){Tag}}',
                    '\\paginate(r,width:6in,height:4in,decorations:[\\tag(band:rust)]){Text.}',
                    `\\page(q,width:6in,height:4in){\\tag(x:1in,y:1in${tone})}`,
                    '',
                ].join('\n');
            const rust = () =>
                b.evaluate(
                    `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path,svg.page rect')].filter((e)=>getComputedStyle(e).fill==='rgb(180, 80, 40)').length`,
                );
            await open(banded(''));
            await b.wait(async () => (await rust()) >= 1);
            const before = await rust();
            await open(banded(',band:rust'));
            await b.wait(async () => (await rust()) === before + 1);
        }

        stage =
            "string, list and choice inputs: a frame's text and a stroke's dash and cap, given in the use inspector";
        {
            // LANGUAGE §3: `\legend` in the frame's text shows the string its use gives, else the
            // default, `dash: beat` reads the list its use gives and `cap: ends` the word; the use
            // inspector writes each as any input, and refuses a value of another kind, or a word
            // its choice does not hold, with source unchanged.
            const labelled = [
                '\\artwork(tag,inputs:(legend:"Methods",beat:[3pt,2pt],ends:\\choice([butt,round]))){\\line(x:0in,y:0in,to:(x:3in,y:0in),stroke:(width:1pt,dash:beat,cap:ends)) \\frame(t,x:0in,y:0.2in,width:3in,height:1in){\\legend}}',
                '\\page(q,width:8in,height:10in){',
                '  \\tag(x:1in,y:1in)',
                '}',
                '',
            ].join('\n');
            const problems = (count) =>
                b.wait(() =>
                    b.evaluate(
                        `Number(/^(\\d+) problem/.exec(document.querySelector(${jsHook('problems.toggle')}).textContent)?.[1]??0)===${count}`,
                    ),
                );
            await open(labelled);
            await problems(0);
            await click(hook('tool.select'));
            const use = await b.evaluate(
                `[...document.querySelectorAll(${jsHook('layers.list', ' [data-layer^="#"]')})].find((e)=>e.textContent.includes('tag (use)')).dataset.layer`,
            );
            await click(row(use) + ` ${hook('layers.select')}`);
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('artwork-use.panel')}).hidden`),
            );
            const inputs = () =>
                b.evaluate(
                    `[...document.querySelectorAll(${jsHook('artwork-use.inputs', ' input')})].map((e)=>[e.dataset.input,e.value,e.placeholder])`,
                );
            assert.deepEqual(await inputs(), [
                ['legend', '', '"Methods"'],
                ['beat', '', '[3pt,2pt]'],
                ['ends', '', '\\choice([butt,round])'],
            ]);
            await fill(`${hook('artwork-use.inputs')} input[data-input="legend"]`, '"Results"');
            const given = await includes('\\tag(x:1in,y:1in,legend:"Results")');
            await problems(0);
            await fill(`${hook('artwork-use.inputs')} input[data-input="legend"]`, '2mm');
            await message(hook('layers.status'), 'legend takes a value');
            assert.equal(await source(), given);
            await fill(`${hook('artwork-use.inputs')} input[data-input="beat"]`, '[6pt, 3pt]');
            const dashed = await includes('\\tag(x:1in,y:1in,legend:"Results",beat:[6pt, 3pt])');
            await problems(0);
            await fill(`${hook('artwork-use.inputs')} input[data-input="beat"]`, '3pt');
            await message(hook('layers.status'), 'beat takes a value');
            assert.equal(await source(), dashed);
            await fill(`${hook('artwork-use.inputs')} input[data-input="ends"]`, 'round');
            const capped = await includes(
                '\\tag(x:1in,y:1in,legend:"Results",beat:[6pt, 3pt],ends:round)',
            );
            await problems(0);
            await fill(`${hook('artwork-use.inputs')} input[data-input="ends"]`, 'square');
            await message(hook('layers.status'), 'ends takes a value');
            assert.equal(await source(), capped);
            await undo(dashed);
            await undo(given);
            await undo(labelled);
        }

        stage = "a choice input as a shape's wrap side, given in the use inspector";
        {
            // LANGUAGE §3, `side: \choice([left, right])`: the artwork's rectangle wraps on the
            // side its use gives, so the lines beside it change; a word the choice lacks is
            // refused with source unchanged.
            const sided = [
                '\\artwork(post,inputs:(side:\\choice([left,right]))){\\rectangle(width:1in,height:1in,wrap:bounds,wrap-side:side)}',
                '\\page(q,width:6in,height:6in){',
                '  \\frame(t,x:0.5in,y:0.5in,width:5in,height:5in){The tide reached the outer wall at six, and the harbour lights came on one by one along the quay while the boats turned on their moorings and the pilots waited for the flood.}',
                '  \\post(x:3in,y:0.6in)',
                '}',
                '',
            ].join('\n');
            const rooms = async () =>
                JSON.stringify(((await state()).usage?.lineDetails ?? []).map((l) => l.body));
            await open(sided);
            const left = await rooms();
            await click(hook('tool.select'));
            const use = await b.evaluate(
                `[...document.querySelectorAll(${jsHook('layers.list', ' [data-layer^="#"]')})].find((e)=>e.textContent.includes('post (use)')).dataset.layer`,
            );
            await click(row(use) + ` ${hook('layers.select')}`);
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('artwork-use.panel')}).hidden`),
            );
            await fill(`${hook('artwork-use.inputs')} input[data-input="side"]`, 'right');
            const right = await includes('\\post(x:3in,y:0.6in,side:right)');
            await b.wait(async () => (await rooms()) !== left);
            await fill(`${hook('artwork-use.inputs')} input[data-input="side"]`, 'both');
            await message(hook('layers.status'), 'side takes a value');
            assert.equal(await source(), right);
            await undo(sided);
            assert.equal(await rooms(), left);
        }

        stage = 'every frame takes text where it paints: translated, rotated, scaled, overlapping';
        {
            // Hyphenated, same-a's "Alpha over-" stands, in the local box same-b shares, where a
            // click past same-b's one line lands; the click still selects same-b's text.
            const translated = [
                '\\story(slid,through:[slid-note]){Slid words stay.}',
                '\\story(held,through:[held-note]){Held words stay.}',
                '\\story(run,through:[run-a,run-b]){Thread first half words.}',
                '\\story(same-a,through:[same-a-note]){Alpha overlaps.}',
                '\\story(same-b,through:[same-b-note]){Beta overlaps.}',
                '\\story(big,through:[big-note]){Grown words stay.}',
                '\\story(leaf,through:[leaf-note]){Leaf rotated words.}',
                '\\story(middle,through:[middle-note]){\\block(align:center){}}',
                '\\page(q,width:8in,height:10in){',
                '  \\frame(middle-note,x:3.25in,y:8in,width:2in,height:1in)',
                '  \\frame(held-note,x:0.5in,y:0.5in,width:2in,height:1in)',
                '  \\group(x:2in,y:3in){',
                '    \\frame(slid-note,x:3in,y:0.5in,width:2in,height:1in)',
                '  }',
                '  \\frame(run-a,x:0.5in,y:6in,width:0.6in,height:0.3in)',
                '  \\group(x:7in,y:6in,rotation:-90deg){',
                '    \\frame(run-b,x:2in,y:6in,width:2in,height:1in)',
                '  }',
                '  \\group(x:0.5in,y:8in){',
                '    \\frame(same-a-note,x:5in,y:0in,width:1in,height:0.5in)',
                '  }',
                '  \\group(x:-3in,y:8in){',
                '    \\frame(same-b-note,x:5in,y:0in,width:1in,height:0.5in)',
                '  }',
                '  \\group(x:0.5in,y:2in,scale:150%){',
                '    \\frame(big-note,x:0in,y:0in,width:2in,height:1in)',
                '  }',
                '  \\group(rotation:-10deg,origin:(x:5in,y:0.5in)){',
                '    \\frame(leaf-note,x:5in,y:0.5in,width:2in,height:1in)',
                '  }',
                '}',
                '',
            ].join('\n');
            await open(translated);
            // A drag on a frame in a turned group moves it by its own x and y, in the group's
            // coordinates, to a hundredth of the inches they are written in: half an inch across
            // the page is about cos 10° across and sin 10° up there. The group itself is unchanged.
            await click(hook('tool.select'));
            await b.wait(async () => !!(await inFrame('[data-publishing-object=leaf-note] rect')));
            // Its middle, (6in, 1in) of the group, stands at about (6.07in, 0.82in) of the page.
            await selectInside('leaf-note', 0, 6.07, 0.82);
            const turned = await inFrame('[data-publishing-object=leaf-note] rect');
            const inchHere = await inch();
            await b.dragBy(turned, inchHere / 2, 0);
            await b.wait(async () =>
                /\\group\(rotation:-10deg,origin:\(x:5in,y:0\.5in\)\)\{\n    \\frame\(leaf-note,x:5\.(?:4[6-9]|5[0-2]?)in,y:0\.(?:39|4[0-3]?)in,width:2in,height:1in\)/.test(
                    await source(),
                ),
            );
            await undo(translated);
            await click(hook('tool.text'));
            await ready();
            await b.wait(async () => !!(await inFrame('[data-publishing-guide=slid-note] rect')));
            const mapped = async () => {
                await ready();
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().framesKnown`,
                    ),
                );
            };
            const selection = () =>
                b.evaluate(
                    `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;const s=p.selectionState();return{story:s.story,caret:!!s.nativeSelection}})()`,
                );
            // The caret's center on the page, in inches, whatever matrix it is drawn under.
            const caretOnPage = () =>
                b.evaluate(
                    `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,c=d.querySelector('[data-native-edit=caret]'),s=c.closest('svg.page'),r=c.getBoundingClientRect(),p=s.getBoundingClientRect(),u=p.width/8;return{x:(r.left+r.width/2-p.left)/u,y:(r.top+r.height/2-p.top)/u}})()`,
                );
            const typesInto = async (frame, story, letter) => {
                await mapped();
                const at = await inFrame(`[data-publishing-guide=${frame}] rect`);
                await b.click(at.x, at.y);
                await b.wait(async () => (await selection()).story === story);
                await b.wait(() =>
                    b.evaluate(
                        `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-native-edit=caret]')`,
                    ),
                );
                const caret = await caretOnPage();
                await b.type(letter);
                await b.wait(async () =>
                    new RegExp(
                        `\\\\story\\(${story},through:\\[[^\\]]*\\]\\)\\{[^}]*${letter}`,
                    ).test(await source()),
                );
                await ready();
                const edited = await source();
                for (const other of ['slid', 'held', 'run', 'same-a', 'same-b', 'big', 'leaf']) {
                    if (other !== story)
                        assert(
                            !new RegExp(
                                `\\\\story\\(${other},through:\\[[^\\]]*\\]\\)\\{[^}]*${letter}`,
                            ).test(edited),
                            `${letter} stayed out of ${other}`,
                        );
                }
                await undo(translated);
                return caret;
            };
            // An empty centered story's caret stands where native layout centers its line.
            await mapped();
            const centered = await inFrame('[data-publishing-guide=middle-note] rect');
            await b.click(centered.x, centered.y);
            await b.wait(async () => (await selection()).story === 'middle');
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-native-edit=caret]')`,
                ),
            );
            const middle = await caretOnPage();
            assert(Math.abs(middle.x - 4.25) < 0.02, `empty centered caret x ${middle.x}`);
            const slid = await typesInto('slid-note', 'slid', 'Z');
            assert(slid.x > 5 && slid.x < 7, `caret x ${slid.x} is where the frame paints`);
            assert(slid.y >= 3.5 && slid.y < 4.5, `caret y ${slid.y} is where the frame paints`);
            const held = await typesInto('held-note', 'held', 'Y');
            assert(held.x > 0.5 && held.x < 2.5 && held.y > 0.5 && held.y < 1.5);
            // Rotated by a group, scaled by a group, and turned by a group of its own.
            await typesInto('run-b', 'run', 'X');
            const big = await typesInto('big-note', 'big', 'W');
            assert(big.x > 0.5 && big.x < 3.5 && big.y > 2 && big.y < 3.5);
            await typesInto('leaf-note', 'leaf', 'V');
            // Two frames whose local boxes coincide paint apart, and stay distinct.
            await typesInto('same-a-note', 'same-a', 'U');
            await typesInto('same-b-note', 'same-b', 'K');
            // Selecting, deleting and Undo in the rotated frame.
            await mapped();
            const leaf = await inFrame('[data-publishing-guide=leaf-note] rect');
            await b.click(leaf.x, leaf.y);
            await b.wait(async () => (await selection()).story === 'leaf');
            await b.key('Backspace');
            await b.wait(async () => (await source()) !== translated);
            await ready();
            await undo(translated);
            assert.equal(await source(), translated, 'exact bytes after Undo');
            await open(document_);
            await click(hook('tool.select'));
            await ready();
        }

        stage = 'convert to path writes plain rings, as one Undo step';
        {
            const beforeConvert = await source();
            await b.evaluate(`document.querySelector(${jsHook('pages.panel')}).hidden=false`);
            await click(`${hook('pages.list')} button`);
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('layers.sources', ' [data-convert=ring]')})`,
                ),
            );
            await click(`${hook('layers.sources')} [data-convert=ring]`);
            await b.wait(async () => !(await source()).includes('\\subtract'));
            await ready();
            assert.match(await source(), /\\let\(ring:\\path\{\\move\(/);
            await undo(beforeConvert);
        }
        assert(scaled && once);
    });

    stage = 'the SDK writes the same bytes from the same intentions';
    {
        const exact = (n, d = 1, negative = false) => ({
            numerator: String(n),
            denominator: String(d),
            negative,
        });
        const engine = await createNativePublishing({
            worker: path.resolve(worker),
            assets: process.env.LITRYN_EDITOR_ASSETS,
            fonts: fontFiles,
        });
        try {
            let state = await engine.snapshot();
            state = await engine.openSource(nextCommand(state), Buffer.from(document_));
            assert.equal(state.result.status, 0);
            const text = () => Buffer.from(state.source).toString();
            const mutate = async (command, expected, label) => {
                state = await engine.mutate(nextCommand(state), command);
                assert.equal(state.result.status, 0, label);
                assert.equal(text(), expected, label);
            };
            const crop = (imageId, window, placed) => ({
                kind: 'image-edit',
                operation: 'crop',
                imageId,
                window,
                placed,
            });
            const zero = exact(0);
            // The SDK gives exact inches. A drag gives the ruler positions checked
            // above. Check the exact call, then change just its measurements in Source
            // to give the two paths the same picture before the same crops and fits.
            const authored = 'x: 36pt, y: 36pt, width: 144pt';
            const ruler = 'x: 12.5mm, y: 12.5mm, width: 51mm';
            const bySize = witness.placed.replace(ruler, authored);
            assert.notEqual(bySize, witness.placed);
            await mutate(
                {
                    kind: 'image-edit',
                    operation: 'create',
                    imageId: '',
                    pageId: 'p',
                    digest: riverHash,
                    lengths: [exact(1, 2), exact(1, 2), exact(2), null],
                    png: riverBytes.toString('base64'),
                },
                bySize,
                'place',
            );
            const start = bySize.indexOf(authored);
            await mutate(
                {
                    kind: 'source',
                    changes: [{ from: start, to: start + authored.length, text: ruler }],
                },
                witness.placed,
                'ruler dimensions',
            );
            await mutate({ kind: 'undo' }, bySize, 'the exact values');
            await mutate({ kind: 'redo' }, witness.placed, 'restore ruler dimensions');
            // Exact tenths of a millimetre in reduced inches, and the 51 mm image's
            // natural height: 51 * 400 / 640 = 31.875 mm.
            const origin = exact(125, 254),
                full = exact(255, 127);
            const width = exact(385, 254),
                height = exact(1275, 1016);
            const offset = exact(65, 254),
                scaledOffset = exact(95, 254);

            await mutate(
                crop(witness.image, [origin, origin, width, height], [origin, origin, full]),
                witness.windowed,
                'window',
            );
            await mutate(
                crop(witness.wrapped, [zero, zero, width, height], [offset, offset, full]),
                witness.behind,
                'behind',
            );
            await mutate(
                crop(
                    witness.wrapped,
                    [zero, zero, exact(575, 254), exact(475, 254)],
                    [scaledOffset, scaledOffset, exact(380, 127)],
                ),
                witness.scaled,
                'scale',
            );
            await mutate({ kind: 'undo' }, witness.behind, 'undo');
            await mutate({ kind: 'undo' }, witness.windowed, 'undo');
            await mutate({ kind: 'undo' }, witness.plain, 'undo');
            await mutate(
                crop(witness.image, [origin, origin, full, full], [origin, origin, full]),
                witness.boxed,
                'box',
            );
            await mutate(
                { kind: 'image-edit', operation: 'fit', imageId: witness.wrapped, fit: 'cover' },
                witness.continuing,
                'continuing',
            );
            await mutate(
                { kind: 'image-edit', operation: 'fit-once', imageId: witness.wrapped },
                witness.once,
                'fit once',
            );
            await mutate({ kind: 'undo' }, witness.continuing, 'undo');
            await mutate({ kind: 'undo' }, witness.boxed, 'undo');
            await mutate({ kind: 'undo' }, witness.plain, 'undo');
            const tree = (action, ids, more = {}) => ({ kind: 'page-tree', action, ids, ...more });
            await mutate(
                tree('move', [witness.b], { before: witness.mark }),
                witness.restacked,
                'restack',
            );
            await mutate({ kind: 'undo' }, witness.plain, 'undo');
            await mutate(
                tree('move', [witness.b], { target: witness.g }),
                witness.reparented,
                'reparent',
            );
            await mutate({ kind: 'undo' }, witness.plain, 'undo');
            await mutate(
                tree('set', [witness.g], { field: 'clip', value: 'lens' }),
                witness.clipped,
                'clip',
            );
            await mutate({ kind: 'undo' }, witness.plain, 'undo');
            await mutate(
                { kind: 'owner-decorations', owner: 'notes', decorations: [] },
                witness.undecorated,
                'decorations',
            );
            await mutate({ kind: 'undo' }, witness.plain, 'undo');
            // A refusal names its reason through the same wire.
            state = await engine.mutate(nextCommand(state), tree('ungroup', [witness.spun]));
            assert.equal(state.result.treeRefusal, 'effect');
            assert.equal(text(), witness.plain);
            // A JPEG is placed as a PNG is: its file under images/ ending .jpg, its exact bytes
            // in the PDF (DCTDecode). One with a colour profile is refused and nothing changes.
            const jpeg = (bytes) => ({
                kind: 'image-edit',
                operation: 'create',
                imageId: '',
                pageId: 'p',
                digest: createHash('sha256').update(bytes).digest('hex'),
                lengths: [exact(1, 2), exact(1, 2), exact(2), null],
                png: bytes.toString('base64'),
            });
            state = await engine.mutate(nextCommand(state), jpeg(profiled));
            assert.notEqual(state.result.status, 0, 'a JPEG with a colour profile');
            assert.equal(text(), witness.plain);
            state = await engine.mutate(nextCommand(state), jpeg(harbourBytes));
            assert.equal(state.result.status, 0, 'a JPEG placed');
            assert(
                text().includes(`"images/${harbourHash}.jpg"`),
                `its acquired path ends .jpg: ${text()}`,
            );
            state = await engine.compose({ document: state.document, revision: state.revision });
            const placed = await engine.proof(
                { document: state.document, revision: state.revision },
                state.layout.publication.publication,
                { format: 'pdf' },
            );
            assert.equal(placed.status, 0);
            const pdf = Buffer.from(placed.bytes);
            assert(pdf.includes(Buffer.from('/Filter /DCTDecode')), 'embedded by DCTDecode');
            assert(pdf.includes(harbourBytes), 'as its exact bytes');
            await mutate({ kind: 'undo' }, witness.plain, 'undo the JPEG');
            // A PDF places its first page: its file ends .pdf, and the PDF output holds the page
            // as a form XObject of its crop box with the leaflet's own Type 3 font copied in.
            state = await engine.mutate(nextCommand(state), jpeg(leafletBytes));
            assert.equal(state.result.status, 0, 'a PDF page placed');
            assert(
                text().includes(`"images/${leafletHash}.pdf"`),
                `its acquired path ends .pdf: ${text()}`,
            );
            state = await engine.compose({ document: state.document, revision: state.revision });
            const page = await engine.proof(
                { document: state.document, revision: state.revision },
                state.layout.publication.publication,
                { format: 'pdf' },
            );
            assert.equal(page.status, 0);
            const form = Buffer.from(page.bytes);
            assert(
                form.includes(
                    Buffer.from('/Subtype /Form /BBox [0 0 288 180] /Matrix [1 0 0 1 0 0]'),
                ),
                'the page as a form of its box',
            );
            assert(pdfText(form).includes('/FontBBox [0 0 700 700]'), 'with its own font');
            await mutate({ kind: 'undo' }, witness.plain, 'undo the PDF page');

            // Output is the document's: an export is the same bytes each time, and non-printing
            // layers need declared layers, so here the change refuses and nothing moves.
            const composed = async () => {
                state = await engine.compose({
                    document: state.document,
                    revision: state.revision,
                });
                const exported = await engine.proof(
                    { document: state.document, revision: state.revision },
                    state.layout.publication.publication,
                    { format: 'pdf' },
                );
                assert.equal(exported.status, 0);
                return exported.bytes;
            };
            const final = await composed();
            const revision = state.revision,
                history = state.history.cursor;
            state = await engine.mutate(nextCommand(state), { kind: 'non-printing', layers: [0] });
            assert.notEqual(state.result.status, 0, 'no layers to leave out');
            assert.equal(text(), witness.plain);
            state = await engine.snapshot();
            assert.equal(state.revision, revision);
            assert.equal(state.history.cursor, history);
            assert.deepEqual(await composed(), final, 'and the export is unchanged');

            // A stale revision commits nothing.
            state = await engine.snapshot();
            const stale = await engine
                .mutate(
                    { ...nextCommand(state), revision: String(BigInt(state.revision) - 1n) },
                    tree('set', [witness.g], { field: 'clip', value: 'lens' }),
                )
                .catch((error) => error);
            assert(stale instanceof Error || stale.result.status !== 0, 'stale refuses');
            state = await engine.snapshot();
            assert.equal(text(), witness.plain);
        } finally {
            engine.close?.();
        }
    }
    console.log(`PASS composition editing on ${browser} ${route}`);
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
