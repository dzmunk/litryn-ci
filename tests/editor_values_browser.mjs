// Shared values in the running editor: a drag on a field that reads a value moves nothing and asks,
// keeping the relationship writes nothing, changing the definition moves every reader, and fixing
// a field writes its exact value and then applies the drag, with exact Undo. In Boxes a corner
// dragged keeps a rectangle's inside stroke and round corners as wide.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    chooseValue,
    closeEditStyle,
    found,
    openAdvanced,
    openEditStyle,
    selectObject,
    setStyleField,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, hookKey, jsFieldControl, jsHook } from './editor_hooks.mjs';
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
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
const document_ = [
    '\\let(margin:1in)',
    '\\command(lines, inputs: (count: integer, leading: 0.25in), subject: count, value: count * leading)',
    '\\style(basic,font-family:"Tinos")\n\\document(style:basic)',
    '\\story(a,through:[left]){Alpha words.}',
    '\\story(b,through:[right]){Beta words.}',
    '\\page(p,width:6in,height:9in){',
    '  \\frame(left,x:margin,y:1in,width:2in,height:\\lines(8))',
    '  \\frame(right,x:margin,y:4in,width:2in,height:2in)',
    '}',
    '',
].join('\n');
const directory = temporaryDirectory('litryn-values-');
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const shown = (selector) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.closest('[hidden]')&&e.getClientRects().length>0})()`,
            );
        // Current pages and a drained queue: the canvas refuses a press during a query.
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
                ),
            );
        // A source that never comes says what the editor showed instead.
        const until = async (expected) => {
            await b
                .wait(async () => (await source()) === expected)
                .catch(async (error) => {
                    const seen = await b.evaluate(
                        `JSON.stringify({notice:document.querySelector(${jsHook('status.notice')})?.textContent,action:document.querySelector(${jsHook('properties.action-error')})?.textContent,canvas:document.querySelector(${jsHook('canvas.error')})?.textContent,graphic:document.querySelector(${jsHook('properties.graphic')})?.dataset.testKey,fill:document.querySelector(${jsFieldControl('graphic.fill')})?.value,pressed:[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[aria-pressed=true]')].map((e)=>e.getAttribute('data-publishing-object')),queue:JSON.parse(document.querySelector(${jsHook('problems.diagnostics')})?.textContent||'{}').queue??null})`,
                    );
                    throw Error(
                        `the source never came: ${seen} source ${JSON.stringify(await source())}`,
                        {
                            cause: error,
                        },
                    );
                });
            await ready();
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() => shown(selector));
            await b.clickElement(selector);
        };
        // A frame's handle in the page: the rectangle the canvas draws for its selection.
        // A drawn shape has no id: its handle is found by where it stands, in inches, scrolled
        // into the canvas's view and pressed where it shows, as `handle` below.
        const handleAt = (x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=[...f.contentDocument.querySelectorAll('[data-publishing-object] rect')].find(r=>Math.abs(Number(r.getAttribute('x'))-${x})<0.01&&Math.abs(Number(r.getAttribute('y'))-${y})<0.01);if(!o)return null;o.scrollIntoView({block:'nearest',inline:'nearest'});const a=f.getBoundingClientRect(),r=o.getBoundingClientRect(),x0=Math.max(r.left,0),x1=Math.min(r.right,f.clientWidth),y0=Math.max(r.top,0),y1=Math.min(r.bottom,f.clientHeight);if(x1<=x0||y1<=y0)return null;return {x:a.x+(x0+x1)/2,y:a.y+(y0+y1)/2}})()`,
            );
        // The centre of the part of it the canvas shows: a frame partly below the canvas's visible
        // area (a short window, a taller status bar) is pressed where it can be seen, never at a
        // point outside the canvas, where another control would take the press.
        const handle = (id) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.contentDocument.querySelector('[data-publishing-object=${JSON.stringify(id)}] rect');if(!o)return null;const a=f.getBoundingClientRect(),r=o.getBoundingClientRect(),x0=Math.max(r.left,0),x1=Math.min(r.right,f.clientWidth),y0=Math.max(r.top,0),y1=Math.min(r.bottom,f.clientHeight);if(x1<=x0||y1<=y0)return null;return {x:a.x+(x0+x1)/2,y:a.y+(y0+y1)/2}})()`,
            );
        const undo = async (expected) => {
            await click(hook('edit.undo'));
            await until(expected);
        };
        const choose = async (selector, value) => {
            await chooseValue(b, selector, value);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
                ),
            );
        };
        stage = 'startup';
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
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
            ),
        );

        stage = 'open';
        const at = path.join(directory, 'values.litryn');
        await fs.writeFile(at, document_);
        await b.files(hook('file.open-input'), [at]);
        await until(document_);
        await click(hook('tool.select'));

        stage = 'explanation';
        const from = await found(b, () => handle('left'));
        await b.click(from.x, from.y);
        await b.wait(() => shown(`${hook('shared-value.fields')} [data-relationship-field="x"]`));
        const reads = await b.evaluate(
            `document.querySelector(${jsHook('shared-value.fields', ' [data-relationship-field="x"]')}).textContent`,
        );
        assert.match(reads, /x reads margin = 1in/);
        // A value function's call is a relationship too, computed with no Lua to trust.
        const height = await b.evaluate(
            `document.querySelector(${jsHook('shared-value.fields', ' [data-relationship-field="height"]')})?.textContent ?? ''`,
        );
        assert.match(height, /height reads a value function = 2in/);
        const row = await b.evaluate(
            `document.querySelector(${jsHook('shared-value.list', ' [data-shared-value="margin"]')}).textContent`,
        );
        assert.match(row, /margin = 1in · 2 readers/);

        stage = 'a drag asks and writes nothing';
        await b.dragBy(from, 48, 0);
        await b.wait(() => shown(hook('shared-value.prompt-text')));
        const asked = await b.evaluate(
            `document.querySelector(${jsHook('shared-value.prompt-text')}).textContent`,
        );
        assert.match(asked, /x, which reads margin \(1in\), so nothing moved/);
        assert.equal(await source(), document_);

        stage = 'keep the relationship';
        await click(hook('shared-value.keep'));
        await b.wait(async () => !(await shown(hook('shared-value.prompt-text'))));
        assert.equal(await source(), document_);

        stage = 'a definition that cannot resolve';
        const input = `${hook('shared-value.list')} [data-shared-value="margin"] input`;
        const apply = `${hook('shared-value.list')} [data-shared-value="margin"] button`;
        await click(input);
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(input)});e.value='margin + 1';})()`,
        );
        await click(apply);
        await b.wait(async () =>
            (
                await b.evaluate(
                    `document.querySelector(${jsHook('shared-value.error')}).textContent`,
                )
            ).includes('does not resolve'),
        );
        assert.equal(await source(), document_);

        stage = 'a pending drag belongs to just the source and page pressed';
        await ready();
        const pressed = await handle('left');
        await b.dragBy(pressed, 48, 0);
        await b.wait(() => shown(hook('shared-value.fix')));
        assert.equal(await source(), document_);

        stage = 'change the definition for every reader';
        await b.wait(() => shown(input));
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(input)});e.value='1.5in';})()`,
        );
        await click(apply);
        const changed = document_.replace('margin:1in', 'margin:1.5in');
        await until(changed);
        await b.wait(async () =>
            (
                await b.evaluate(
                    `document.querySelector(${jsHook('shared-value.list', ' [data-shared-value="margin"]')})?.textContent??''`,
                )
            ).includes('margin = 1.5in'),
        );
        assert.equal(await shown(hook('shared-value.fix')), false, 'old drag still offered');
        await undo(document_);
        assert.equal(await shown(hook('shared-value.fix')), false, 'Undo revived a drag');

        stage = 'use fixed values and apply';
        await click(hook('tool.select'));
        // Choosing the tool reads the selection again; the canvas admits a press once it drained.
        await ready();
        await b.wait(async () =>
            (
                await b.evaluate(
                    `document.querySelector(${jsHook('shared-value.list', ' [data-shared-value="margin"]')})?.textContent??''`,
                )
            ).includes('margin = 1in'),
        );
        const again = await found(b, () => handle('left'));
        // After the queue drained, neither the click nor the drag is refused.
        await b.evaluate(
            `(()=>{const e=document.querySelector(${jsHook('canvas.error')});window.litrynCanvasReports=[];new MutationObserver(()=>window.litrynCanvasReports.push(e.textContent)).observe(e,{childList:true,characterData:true,subtree:true})})()`,
        );
        await b.click(again.x, again.y);
        await b.wait(() => shown(`${hook('shared-value.fields')} [data-relationship-field="x"]`));
        await b.dragBy(again, 48, 0);
        await b.wait(() => shown(hook('shared-value.fix')));
        assert.deepEqual(
            (await b.evaluate('window.litrynCanvasReports')).filter(Boolean),
            [],
            'the click and drag were refused',
        );
        await click(hook('shared-value.fix'));
        // The field took its exact value, then the drag; the other frame keeps reading margin.
        await b
            .wait(async () => /\\frame\(left,x:(?!margin|1in,)[0-9.]+in,/.test(await source()))
            .catch(async (error) => {
                const said = await b.evaluate(
                    `[document.querySelector(${jsHook('shared-value.error')}).textContent,document.querySelector(${jsHook('canvas.error')}).textContent]`,
                );
                throw Error(`${error.message}: said ${said.join(' | ')}; have ${await source()}`);
            });
        const moved = await source();
        assert.match(moved, /\\frame\(right,x:margin,/);
        assert.doesNotMatch(moved, /\\frame\(left,x:1in/);

        stage = 'undo restores the relationship';
        const fixed = document_.replace('\\frame(left,x:margin', '\\frame(left,x:1in');
        await undo(fixed);
        await undo(document_);

        // Colour values (LANGUAGE §5): a swatch names a shape's fill, and a colour's
        // definition changes every reader; each is one Undo step.
        stage = 'swatches name a colour, and its definition changes every reader';
        // Beside the example's own colours, a gradient of many stops and a name with letters past
        // ASCII.
        const spread = Array.from({ length: 40 }, (_, k) => (k % 2 ? 'sand' : 'rust'));
        const swatched = (await fs.readFile('examples/swatches.litryn', 'utf8')).replace(
            '  shore: (',
            `  spread: \\linear-gradient([${spread.join(', ')}], angle: 90deg),\n  place: "Ærø",\n  shore: (`,
        );
        assert(swatched.includes('spread: '));
        const colours = path.join(directory, 'swatches.litryn');
        await fs.writeFile(colours, swatched);
        await b.files(hook('file.open-input'), [colours]);
        await until(swatched);
        assert.match(
            await b.evaluate(
                `document.querySelector(${jsHook('shared-value.list', ' [data-shared-value="rust"]')}).textContent`,
            ),
            /rust = #b45028/,
        );
        assert(
            await b.evaluate(
                `!!document.querySelector((${jsHook('shared-value.list', ' [data-shared-value="rust"] ')}+${jsHook('shared-value.swatch')}))`,
            ),
        );
        await click(hook('tool.select'));
        // The marker stands at 12mm, 30mm.
        const marker = await found(b, () => handleAt(12 / 25.4, 30 / 25.4));
        await b.click(marker.x, marker.y);
        // Each stop is in the swatch of Shared values.
        const stops = await b.evaluate(
            `(getComputedStyle(document.querySelector(${jsHook('shared-value.list', ' [data-shared-value="spread"] ')}+${jsHook('shared-value.swatch')})??document.documentElement).backgroundImage.match(/rgb\\(/g)??[]).length`,
        );
        assert.equal(stops, spread.length, `the gradient's swatch paints ${stops} stops`);
        // A definition's field holds its source's letters, which a change writes back.
        assert.equal(
            await b.evaluate(
                `document.querySelector(${jsHook('shared-value.list', ' [data-shared-value="place"] input')}).value`,
            ),
            '"Ærø"',
        );
        // A shape's Colour takes a swatch by its name: one edit of its fill.
        const colour = async (name) => {
            const field = fieldControl('graphic.fill');
            await b.reveal(field);
            await b.wait(() => shown(field));
            await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(field)});e.value=${JSON.stringify(name)};e.dispatchEvent(new Event('change',{bubbles:true}))})()`,
            );
        };
        await colour('sand');
        const sanded = swatched.replace(
            'width: 8mm, height: 8mm, fill: rust)',
            'width: 8mm, height: 8mm, fill: sand)',
        );
        await until(sanded);
        await undo(swatched);
        // A gradient is a swatch too: the marker filled with the sky.
        await colour('sky');
        await until(
            swatched.replace(
                'width: 8mm, height: 8mm, fill: rust)',
                'width: 8mm, height: 8mm, fill: sky)',
            ),
        );
        assert(
            await b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('linearGradient')`,
            ),
        );
        await undo(swatched);
        // A gradient strokes as it fills (LANGUAGE §5): the rule under the sand takes dusk as
        // its stroke's paint, and the preview strokes it through a gradient definition.
        stage = 'a gradient swatch paints a line';
        const rule = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=[...f.contentDocument.querySelectorAll('[data-publishing-object] rect')].find(r=>{const x=Number(r.getAttribute('x')),y=Number(r.getAttribute('y')),w=Number(r.getAttribute('width')),h=Number(r.getAttribute('height'));return x<=${12 / 25.4}+0.05&&x+w>=${93 / 25.4}-0.05&&y<=${60 / 25.4}+0.05&&y+h>=${60 / 25.4}-0.05&&h<0.5});if(!o)return null;const a=f.getBoundingClientRect(),r=o.getBoundingClientRect();return {x:a.x+r.x+r.width/2,y:a.y+r.y+r.height/2}})()`,
        );
        assert(rule, 'the rule has a handle');
        await b.click(rule.x, rule.y);
        await colour('dusk');
        await until(
            swatched.replace(
                'stroke: (paint: \\tint(rust, amount: 50%), width: 0.5pt)',
                'stroke: (paint: dusk, width: 0.5pt)',
            ),
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('path[stroke^="url(#litryn-gradient-"]').length === 3`,
            ),
        );
        await undo(swatched);
        // Gradient text (LANGUAGE §5): the heading's colour is tide, spanning the legend
        // frame's box; Edit Style names dusk instead, one Undo step, and the canvas follows.
        stage = 'a gradient colours the heading across its frame; Edit Style names another';
        const shades = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.gradient&&g.ink).map(g=>g.gradient)})()`,
            );
        const tide = await shades();
        // "The lower reach": thirteen glyphs with ink, harbour to rust from the frame's left.
        assert.equal(tide.length, 13, JSON.stringify(tide[0]));
        assert(
            tide.every(
                (g) =>
                    !g.radial &&
                    g.stops.map((s) => s[1]).join() === '#1f4e79,#b45028' &&
                    Math.abs(g.geometry[0] - 12 / 25.4) < 1e-6 &&
                    Math.abs(g.geometry[2] - 93 / 25.4) < 1e-6,
            ),
            JSON.stringify(tide[0]),
        );
        const step = (await state()).cursor;
        await openEditStyle(b, 'lead');
        // The colour reads tide: Edit Style marks it as Properties does, and a typed colour
        // asks before it writes; Use Fixed Value writes it on the style alone.
        const link = hookKey('properties.link', 'color');
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(`${hook('edit-style.dialog')} ${link}`)})?.dataset.tooltip==='Reads the shared value tide'`,
            ),
        );
        await setStyleField(b, 'color', 'dusk');
        await click(hook('properties.link-fixed'));
        const dusked = swatched.replace(
            '\\style(lead, font-size: 14pt, color: tide, underline: true)',
            '\\style(lead, font-size: 14pt, color: dusk, underline: true)',
        );
        await until(dusked);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        await b.wait(async () =>
            (await shades()).every((g) => g.stops.map((s) => s[1]).join() === '#b45028,#decba4'),
        );
        await closeEditStyle(b);
        await undo(swatched);
        // Every line takes a gradient (LANGUAGE §5): the heading's underline in its colour
        // clips tide's span of the frame, the shore's top edge is the line `shore` in tide, and
        // the frame inspector gives the legend a top edge in dusk, one Undo step.
        stage =
            'a gradient underlines the heading and edges the shore; the inspector edges a frame';
        const preview = (selector) =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll(${JSON.stringify(selector)}).length`,
            );
        assert(swatched.includes('stroke: (top: shore))'));
        await b.wait(
            async () => (await preview('path[data-rule][fill^="url(#litryn-gradient-"]')) >= 1,
        );
        const edges = await preview('path[stroke^="url(#litryn-gradient-"]');
        assert.equal(edges, 2, "the sun's ring and the shore's edge");
        if (!(await b.evaluate(`document.querySelector(${jsHook('properties.panel')}).hidden`)))
            await click(hook('properties.toggle'));
        await click(hook('properties.toggle'));
        await openAdvanced(b);
        await selectObject(b, 'legend');
        await choose(fieldControl('frame.edge'), 'top');
        const edgePaint = fieldControl('frame.edge-paint');
        await b.wait(() =>
            b.evaluate(
                `(()=>{const e=document.querySelector('${edgePaint}');return !!e&&!e.disabled})()`,
            ),
        );
        const edgeStep = (await state()).cursor;
        await b.evaluate(
            `(()=>{const e=document.querySelector('${edgePaint}');e.value='dusk';e.dispatchEvent(new Event('change',{bubbles:true}));})()`,
        );
        await b.wait(async () => (await source()) !== swatched);
        await ready();
        const edged = await source();
        assert.equal(edged.replace('stroke: (top: dusk), ', ''), swatched, edged);
        assert.equal((await state()).cursor, edgeStep + 1, 'one history step');
        await b.wait(async () => (await preview('path[stroke^="url(#litryn-gradient-"]')) === 3);
        await undo(swatched);
        await b.wait(async () => (await preview('path[stroke^="url(#litryn-gradient-"]')) === 2);
        stage = 'swatches name a colour, and its definition changes every reader';
        const rust = `${hook('shared-value.list')} [data-shared-value="rust"] input`;
        await b.wait(() => shown(rust));
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(rust)});e.value='(r: 150, g: 40, b: 30)';})()`,
        );
        await click(`${hook('shared-value.list')} [data-shared-value="rust"] button`);
        await until(
            swatched.replace('rust: (r: 180, g: 80, b: 40)', 'rust: (r: 150, g: 40, b: 30)'),
        );
        assert(
            await b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[fill="#96281e"]')`,
            ),
            'the marker is the new rust',
        );
        await undo(swatched);

        // Strings, records and lists (LANGUAGE §3): a string written as a command is shown as
        // text, and a record's field is read where it is named; each lists under Shared values.
        stage = 'a string value lists under Shared values and its definition changes every reader';
        const shared = await fs.readFile('examples/shared-values.litryn', 'utf8');
        const sharedAt = path.join(directory, 'shared-values.litryn');
        await fs.writeFile(sharedAt, shared);
        await b.files(hook('file.open-input'), [sharedAt]);
        await until(shared);
        const valueRow = (id) =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(`${hook('shared-value.row')}[data-shared-value=${JSON.stringify(id)}]`)})?.textContent??''`,
            );
        await b.wait(async () =>
            (await valueRow('edition')).includes('edition = "Second printing"'),
        );
        assert.match(await valueRow('rule'), /rule = \(weight: 2pt, inset: 0\.375in\) · 2 readers/);
        assert.match(await valueRow('steps'), /steps = \[1, 2, 3\]/);
        const edition = `${hook('shared-value.list')} [data-shared-value="edition"] input`;
        // The inspector shows Shared values with a selected frame, as for the frames above.
        await click(hook('tool.select'));
        await ready();
        const column = await found(b, () => handle('left'));
        await b.click(column.x, column.y);
        await b.reveal(edition);
        await b.wait(() => shown(edition));
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(edition)});e.value='"Third printing"';})()`,
        );
        await click(`${hook('shared-value.list')} [data-shared-value="edition"] button`);
        await until(shared.replace('edition: "Second printing"', 'edition: "Third printing"'));
        await b.wait(async () => (await valueRow('edition')).includes('"Third printing"'));
        await undo(shared);
        await b.wait(async () => (await valueRow('edition')).includes('"Second printing"'));

        // Corner and edge records named with \let (LANGUAGE §3, §5): listed with the other
        // values, and a definition changed there reaches the box that reads it.
        stage =
            'a named corner record lists under Shared values and its definition reaches its box';
        const boxes = await fs.readFile('examples/boxes.litryn', 'utf8');
        const boxesAt = path.join(directory, 'boxes.litryn');
        await fs.writeFile(boxesAt, boxes);
        await b.files(hook('file.open-input'), [boxesAt]);
        await until(boxes);
        await b.wait(async () =>
            /leaf = \(top-left: 12mm, bottom-right: 12mm\) · 1 reader/.test(await valueRow('leaf')),
        );
        assert.match(
            await valueRow('ruled'),
            /ruled = \(top: hairline, bottom: hairline\) · 1 reader/,
        );
        const leaf = `${hook('shared-value.list')} [data-shared-value="leaf"] input`;
        stage = 'the boxes example selects its sand box to show Shared values';
        await click(hook('tool.select'));
        await ready();
        // The sand box stands at 12mm, 12mm, near the top of the first page.
        const sand = await found(b, () => handleAt(12 / 25.4, 12 / 25.4));
        await b.click(sand.x, sand.y);
        stage = 'the named corner record shows an editable definition';
        await b.reveal(leaf);
        await b.wait(() => shown(leaf));
        stage = 'a named corner record changed under Shared values writes its definition';
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(leaf)});e.value='(top-left: 4mm, bottom-right: 12mm)';})()`,
        );
        await click(`${hook('shared-value.list')} [data-shared-value="leaf"] button`);
        await until(
            boxes.replace(
                'leaf: (top-left: 12mm, bottom-right: 12mm)',
                'leaf: (top-left: 4mm, bottom-right: 12mm)',
            ),
        );
        await undo(boxes);
        // A rectangle's whole stroke from the shape inspector (Boxes step 10): the rust leaf has
        // none, so Stroke shows None and its width waits; choosing ink writes `stroke: ink`.
        stage = 'the shape inspector strokes a rectangle that had no stroke';
        const leafBox = await found(b, () => handleAt(58 / 25.4, 12 / 25.4));
        await b.click(leafBox.x, leafBox.y);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${jsFieldControl('graphic.stroke-paint')});return !!e&&!e.disabled&&e.value==='none'&&document.querySelector(${jsFieldControl('graphic.line-width')}).disabled})()`,
            ),
        );
        // Set at once: an arrow key on a closed select changes it, and each change is an edit.
        await b.evaluate(
            `(()=>{const e=document.querySelector(${jsFieldControl('graphic.stroke-paint')});e.value='ink';e.dispatchEvent(new Event('change'))})()`,
        );
        await until(
            boxes.replace(
                '\\rectangle(x: 58mm, y: 12mm, width: 36mm, height: 24mm,\n    corner: (top-left',
                '\\rectangle(stroke: ink, x: 58mm, y: 12mm, width: 36mm, height: 24mm,\n    corner: (top-left',
            ),
        );
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsFieldControl('graphic.line-width')}).disabled`),
        );
        await undo(boxes);
        // One corner from the shape inspector (Boxes step 1): Corners Top right shows that
        // corner's radius; 0 is written in the record of the four corners, the others as written,
        // and emptied the corner goes, leaving the other three.
        stage = 'the shape inspector squares one corner of a rounded rectangle';
        // After Undo the preview is drawn again: its handle exists once that publication shows.
        const sandBox = await found(b, () => handleAt(12 / 25.4, 12 / 25.4));
        await b.click(sandBox.x, sandBox.y);
        await b.evaluate(
            `(()=>{const e=document.querySelector(${jsFieldControl('graphic.corner-which')});e.value='top-right';e.dispatchEvent(new Event('change'))})()`,
        );
        await b.wait(() =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${jsFieldControl('graphic.corner')});return !e.disabled&&e.value==='11.3386'})()`,
            ),
        );
        await b.evaluate(
            `(()=>{const e=document.querySelector(${jsFieldControl('graphic.corner')});e.value='0';e.dispatchEvent(new Event('change'))})()`,
        );
        const zeroed = boxes.replace(
            'height: 24mm, corner: 4mm, fill: sand,',
            'height: 24mm, corner: (top-left: 4mm, top-right: 0pt, bottom-right: 4mm, bottom-left: 4mm), fill: sand,',
        );
        await until(zeroed);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${jsFieldControl('graphic.corner')});return !e.disabled&&e.value==='0'})()`,
            ),
        );
        await b.evaluate(
            `(()=>{const e=document.querySelector(${jsFieldControl('graphic.corner')});e.value='';e.dispatchEvent(new Event('change'))})()`,
        );
        const squared = boxes.replace(
            'height: 24mm, corner: 4mm, fill: sand,',
            'height: 24mm, corner: (top-left: 4mm, bottom-right: 4mm, bottom-left: 4mm), fill: sand,',
        );
        await until(squared);
        await undo(zeroed);
        await undo(boxes);
        await b.evaluate(
            `(()=>{const e=document.querySelector(${jsFieldControl('graphic.corner-which')});e.value='all';e.dispatchEvent(new Event('change'))})()`,
        );
        const stadium = await found(b, () => handleAt(58 / 25.4, 44 / 25.4));
        await b.click(stadium.x, stadium.y);
        // Its corner dragged, its outline follows the box; its stroke, drawn inside through a clip,
        // and its corners stay as wide. Escape puts all of it back.
        stage = 'a resize keeps an inside stroke and round corners';
        const stadiumPaint = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument,g=d.querySelector('[data-publishing-object][aria-pressed="true"]'),grip=g?.querySelector('[data-publishing-resize]'),near=(a,b)=>Math.abs(a-b)<0.01,box=g&&[...g.querySelectorAll('rect')].map((r)=>['x','y','width','height'].map((k)=>Number(r.getAttribute(k)))).find((r)=>near(r[0],${58 / 25.4})&&near(r[1],${44 / 25.4}));if(!grip||!box||getComputedStyle(grip).visibility!=='visible')return null;const page=g.ownerSVGElement,mark=[...page.querySelectorAll('path[data-graphic][clip-path]')].find((p)=>near(p.getBBox().x,box[0])&&near(p.getBBox().y,box[1])),clip=page.querySelector(mark.getAttribute('clip-path').slice(4,-1)+' path'),m=page.getScreenCTM(),t=m.inverse().multiply(mark.getScreenCTM()),l=mark.getBBox(),a=f.getBoundingClientRect(),r=grip.getBoundingClientRect(),v=mark.getAttribute('d').split(' ').map(Number).filter((n)=>!Number.isNaN(n)),xs=v.filter((_,i)=>i%2===0);return {box,inch:m.a,grip:{x:a.x+r.x+r.width/2,y:a.y+r.y+r.height/2},d:mark.getAttribute('d'),clip:clip.getAttribute('d'),painted:[l.x*t.a+t.e,l.y*t.d+t.f,l.width*t.a,l.height*t.d],widths:[t.a,t.d].map((k)=>k*Number(mark.getAttribute('stroke-width'))),corner:t.a*(Math.min(...xs.filter((x)=>x>l.x+0.01))-l.x)}})()`,
            );
        const close = (actual, expected, what) =>
            assert(
                actual.every((v, i) => Math.abs(v - expected[i]) < 0.002),
                `${what}: ${JSON.stringify(actual)}, not ${JSON.stringify(expected)}`,
            );
        const round = await found(b, stadiumPaint);
        close(round.painted, round.box, 'the outline before the drag');
        await b.hold(round.grip);
        await b.holdMove({ x: round.grip.x + round.inch / 4, y: round.grip.y });
        await b.holdMove({ x: round.grip.x + round.inch / 2, y: round.grip.y });
        const pulled = await found(b, async () => {
            const now = await stadiumPaint();
            return now && now.box[2] > round.box[2] + 0.4 ? now : null;
        });
        close(pulled.painted, pulled.box, 'the outline in the drag');
        close(pulled.widths, round.widths, "the stroke's width in the drag");
        close([pulled.corner], [round.corner], 'the corner in the drag');
        assert.equal(pulled.clip, pulled.d, "the stroke's clip follows its outline");
        await b.key('Escape');
        await b.release({ x: round.grip.x + round.inch / 2, y: round.grip.y });
        const back = await found(b, stadiumPaint);
        assert.deepEqual([back.d, back.clip, back.box], [round.d, round.clip, round.box]);
        assert.equal(await source(), boxes);
        await ready();
        // Duplicate copies the stadium's own bytes a quarter inch on, to the half millimetre (Boxes
        // step 11): its corner and its whole stroke record are kept, the copy just after it.
        stage = 'duplicate keeps a rectangle stroke and corner';
        await click(hook('object.duplicate'));
        const stroked =
            'width: 36mm, height: 24mm, corner: 30mm,\n    stroke: (paint: ink, width: 2pt, position: inside))';
        await b.wait(async () => {
            const now = await source();
            return now.split(stroked).length === 3 && now.length > boxes.length;
        });
        const copied = await source();
        const copyAt = copied.indexOf(stroked) + stroked.length;
        assert.match(
            copied.slice(copyAt, copied.indexOf('\n  \\frame(note', copyAt)),
            /^\n  \\rectangle\(x: 64\.5mm, y: 50\.5mm, width: 36mm/,
        );
        await ready();
        await undo(boxes);

        stage = 'the bundled publication opens with its files, and Dependencies lists them';
        const before = (await state()).document;
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await b.evaluate(
            `[...document.querySelectorAll(${jsHook('examples.list', ' button')})].find((e)=>e.textContent==='Mixed publication and its closure').click()`,
        );
        await b.wait(async () => (await state()).document !== before);
        await ready();
        const rendered = await state();
        assert.equal(rendered.renderStatus, 0, rendered.diagnostic);
        await click(hook('menu.file'));
        await click(hook('file.dependencies'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelectorAll(${jsHook('dependencies.list', ' [data-project-file]')}).length===6`,
            ),
        );
        // Edit Style's Font family offers the families the document declares, then the release
        // catalogue's text families (LANGUAGE "Font catalogue"), then the release fallback's
        // (LANGUAGE "Selection").
        await click(hook('dependencies.close'));
        await click(hook('menu.type'));
        await click(hook('menu.style-edit'));
        const families = () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('typography.font-families', ' option')})].map((o)=>o.value).join()`,
            );
        const catalogue = JSON.parse(
            await fs.readFile('dependencies/fonts/catalogue.json', 'utf8'),
        ).families;
        const fallback = JSON.parse(
            await fs.readFile('dependencies/fonts/fallback.json', 'utf8'),
        ).families;
        const offered = [
            'Tinos',
            'Source Serif',
            ...catalogue.filter((f) => f.kind !== 'maths').map((f) => f.family),
            ...fallback.map((f) => f.family),
        ].join();
        await b.wait(async () => (await families()) === offered);
        assert.equal(await families(), offered);
        await closeEditStyle(b);
        console.log(
            'PASS a drag asks; a definition and a fixed value are separate undoable choices',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
