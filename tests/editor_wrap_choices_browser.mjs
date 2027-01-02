// Every text wrap choice on every kind of object, through visible UI and real input only (LANGUAGE
// §5 "Text wrap", EDITOR_APP "Text wrap"). A shape, a picture, a group and a use of an artwork stand
// in the same column of the same text, once on a page and once in the text itself, free there, with
// a shape on lines of its own beside them. Each takes None, Around its box, Around its shape, Above
// and below and Jump to next column, then each Side, in turn from the toolbar's icons, Properties,
// the Object menu and a right click's; each is one Undo step writing exactly its option, and the
// text's own lines are read from the installed page after it: over the object, on the side chosen,
// on both, past it below or in the next column. A gap is one length until its link opens a field to
// each edge, and is again one length as it closes. Where a choice cannot be made (a use's shape, an
// object in its line, a figure) its icon is disabled, saying why, and so does the menu's item.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    awaitPublication,
    chooseFromMenu,
    openLayers,
    queriesQuiet,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, jsFieldControl, jsHook, jsWhy } from './editor_hooks.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';

/** The choices of an object's Text wrap menu. */
const ITEMS = {
    none: hook('object-menu.wrap-none'),
    bounds: hook('object-menu.wrap-bounds'),
    outline: hook('object-menu.wrap-outline'),
    jump: hook('object-menu.wrap-jump'),
    'jump-column': hook('object-menu.wrap-jump-column'),
};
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
const star = path.resolve('examples/resources/star.png');
const mm = 1 / 25.4;
// Two columns of 80mm; an object 24mm by 20mm leaves 24mm of the first on its left and 32mm on its
// right, each more than the quarter of a column a line needs.
const words = `The harbour is sheltered by two breakwaters, the north one running out from the lighthouse and
the south one from the old customs house. Between their heads the fairway is buoyed on both
sides, red cans to port and green cones to starboard going in, and the pilots keep to it on
every tide. Inside, the water is deep along the quay and shoals towards the slipway, where the
fishing boats are drawn up at night. The tide table is posted on the office door. High water
at the bar comes an hour before it does at the quay, and the pilots board outside the
breakwater heads in all but the worst weather, the launch waiting in the lee of the north head
until the ship has slowed to take it alongside. The lights are lit at dusk and burn until the
morning watch puts them out, and in a fog the bell is rung by hand.`;
const sheet = 'width: 190mm, height: 110mm';
const page = (body) =>
    `\\page(${sheet}){\n  \\frame(x: 10mm, y: 10mm, width: 170mm, height: 90mm, columns: 2, gutter: 10mm){\n${words}\n}\n${body}}\n`;
const text = (id, body) =>
    `\\paginate(${id}, ${sheet}, margin: 10mm, columns: 2, gutter: 10mm){\n${body}\n}\n`;
const size = 'width: 24mm, height: 20mm';
const at = 'x: 34mm, y: 26mm';
const free = 'anchor: free, x: 24mm, y: 16mm';
const disc = `\\ellipse(${size}, fill: sand)`;
// The calls whose wrap is chosen, by the page each stands on. The pictures are placed by hand.
const objects = [
    {
        what: 'a shape on a page',
        title: 'Ellipse',
        page: 1,
        call: `\\ellipse(${at}, ${size}, fill: sand)`,
    },
    {
        what: 'a group on a page',
        title: 'Group',
        page: 2,
        call: `\\group(${at}, ${size})`,
        body: `{${disc}}`,
    },
    // A use on a page has no handle of its own there.
    {
        what: 'a use on a page',
        title: 'Artwork',
        page: 3,
        call: `\\post(${at})`,
        row: 'instance',
        boxed: /only its box/,
    },
    { what: 'a picture on a page', title: 'Image', page: 4 },
    {
        what: 'a shape free in text',
        title: 'Ellipse',
        page: 5,
        call: `\\ellipse(${free}, ${size}, fill: sand)`,
    },
    {
        what: 'a group free in text',
        title: 'Group',
        page: 6,
        call: `\\group(${free}, ${size})`,
        body: `{${disc}}`,
    },
    { what: 'a use free in text', title: 'post', page: 7, call: `\\post(${free})` },
    { what: 'a picture free in text', title: 'Image', page: 8 },
];
const opened = [
    '\\let(sand: (r: 238, g: 228, b: 205))\n\\document(font-size: 10pt, leading: 13pt)\n',
    `\\artwork(post){\\rectangle(${size}, fill: sand)}\n`,
    ...objects.map(({ call, body = '', page: n }) =>
        n < 5
            ? page(call ? `  ${call}${body}\n` : '')
            : text(`text-${n}`, call ? `${call}${body}\n${words}` : words),
    ),
    text('last', `In its line \\post() it wraps nothing.\n\n\\figure{\\post()}\n\n${words}`),
].join('');
const BARS = {
    page: {
        x: fieldControl('placement.x'),
        y: fieldControl('placement.y'),
        width: fieldControl('placement.width'),
        wrap: hook('placement.wrap'),
        side: fieldControl('placement.wrap-side'),
        gap: fieldControl('placement.wrap-gap'),
    },
    text: {
        x: fieldControl('selection.x'),
        y: fieldControl('selection.y'),
        width: fieldControl('selection.width'),
        wrap: hook('selection.wrap'),
        side: fieldControl('selection.wrap-side'),
        gap: fieldControl('selection.wrap-gap'),
    },
};
const WRAPS = ['bounds', 'outline', 'jump', 'jump-column'];
const SIDES = ['left', 'right', 'largest', 'inside', 'outside', 'both'];

// How the first column's lines stand at the object (`around` below) for each choice: over it,
// beside it on one side or both, past it below, or none from its top down.
const HOW = {
    bounds: (a) => !a.over && a.left > 0 && a.right > 0,
    outline: (a, was) => a.over > 0 && a.over < was.over && a.left > 0 && a.right > 0,
    jump: (a) => !a.over && !a.left && !a.right && a.below > 0,
    'jump-column': (a) => !a.over && !a.left && !a.right && !a.below,
    left: (a) => !a.over && a.left > 0 && !a.right,
    right: (a) => !a.over && !a.left && a.right > 0,
};
// The side with more room is the right; with no binding a page is a right-hand one, its spine left.
Object.assign(HOW, { both: HOW.bounds, largest: HOW.right, inside: HOW.left, outside: HOW.right });

let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const bytes = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () => awaitPublication(b);
        const click = async (selector) => {
            const control = `document.querySelector(${JSON.stringify(selector)})`;
            await b.reveal(selector);
            await b
                .wait(() =>
                    b.evaluate(
                        `(()=>{const e=${control};return !!e&&!e.matches(':disabled')&&!e.closest('[hidden]')&&e.getBoundingClientRect().width>0})()`,
                    ),
                )
                .catch(async (error) => {
                    const why = await b.evaluate(
                        `${control}?(${control}.outerHTML+(${control}.closest('[hidden]')?' hidden':'')):'absent'`,
                    );
                    throw Error(`${error.message}: ${selector}: ${why}`);
                });
            await b.clickElement(selector);
        };
        // The source is `expected`, one step on, and its pages are shown with no problem.
        const step = async (expected, before) => {
            await b
                .wait(async () => (await bytes()) === expected)
                .catch(async (error) => {
                    const said = await b.evaluate(
                        `[...document.querySelectorAll('[role=alert],[role=status]')].filter(e=>e.getClientRects().length).map(e=>e.textContent).join(' ')`,
                    );
                    const have = await bytes();
                    let k = 0;
                    while (k < have.length && have[k] === expected[k]) k++;
                    const [got, want] = [have, expected].map((s) =>
                        JSON.stringify(s.slice(Math.max(0, k - 80), k + 80)),
                    );
                    throw Error(`${error.message}: said "${said}", have ${got}, want ${want}`);
                });
            await ready();
            const now = await state();
            assert.equal(now.cursor, before + 1, `${stage}: one Undo step`);
            assert.deepEqual(now.problems ?? [], [], `${stage}: no problem`);
        };
        // A point of page `n` in inches, on screen, the page in the middle of the window.
        const point = async (n, x, y) => {
            let found = null;
            await b.wait(async () => {
                found = await b.evaluate(
                    `new Promise((done)=>{const s=${frame}.contentDocument.querySelectorAll('svg.page')[${n - 1}];if(!s)return done(null);s.scrollIntoView({block:'center',inline:'center'});const m=()=>{const p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=${frame}.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y}};const a=m();requestAnimationFrame(()=>requestAnimationFrame(()=>{const c=m();done(a.x===c.x&&a.y===c.y?c:null)}))})`,
                );
                return found !== null;
            });
            return found;
        };
        // The cells of page `n`'s text, read from the packet the page shows: where each stands, and
        // its line's top and bottom, in inches.
        const cellsOf = (n) =>
            b.evaluate(
                `(async()=>{const w=${frame}.contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),u=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+u(64)*64+(u(128)?u(72)*56:0)+u(88)*16+u(96)*104+u(104)*8,c=[];for(let i=0;i<u(120);i++){const p=cells+i*96;if(!(u(p+80)&2)&&u(p+8)===${n - 1})c.push({left:q(p+48),right:q(p+64),top:q(p+56),bottom:q(p+72)});}return c;})()`,
            );
        // How many cells of the first column stand level with the box, on its left, on its right and
        // over it, and how many below it; and where the lines on its left end and on its right start.
        const around = async (n, box) => {
            const found = { left: 0, right: 0, over: 0, below: 0, ends: 0, starts: Infinity };
            for (const cell of await cellsOf(n)) {
                const across = (cell.left + cell.right) / 2;
                const down = (cell.top + cell.bottom) / 2;
                if (across > 90 * mm || down < box.top) continue;
                if (down > box.bottom) found.below++;
                else if (across < box.left + 0.5 * mm) {
                    found.left++;
                    found.ends = Math.max(found.ends, cell.right);
                } else if (across > box.right - 0.5 * mm) {
                    found.right++;
                    found.starts = Math.min(found.starts, cell.left);
                } else found.over++;
            }
            return found;
        };

        const fill = async (selector, value) => {
            await click(selector);
            await b.key('a', ['Control']);
            if (value) await b.type(value);
            else await b.key('Backspace');
            await b.key('Tab');
        };
        // The four places a wrap is chosen: the toolbar's icons, Properties, the Object menu and a
        // right click's on the object.
        const fromMenu = async (menu, kind) => {
            await click(`${menu} ${hook('object-menu.wrap')}`);
            await click(`${menu} ${ITEMS[kind]}`);
        };
        const middle = (o) => point(o.page, (o.box.left + o.box.right) / 2, o.box.top + 10 * mm);
        const PLACES = [
            (o, kind) => click(`${o.bar.wrap} [data-value="${kind}"]`),
            (_, kind) => chooseFromMenu(b, fieldControl('wrap.choice'), kind),
            async (_, kind) => {
                await click(hook('menu.object'));
                await fromMenu('.kit-menu-bar__list:not([hidden])', kind);
            },
            async (o, kind) => {
                const spot = await middle(o);
                await b.rightClick(spot.x, spot.y);
                await fromMenu(hook('canvas.object-menu'), kind);
            },
        ];
        PLACES[0].by = 'its toolbar';
        PLACES[1].by = 'Properties';
        PLACES[2].by = 'the Object menu';
        PLACES[3].by = 'a right click';
        const shows = (control, value) =>
            b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(control)})?.value===${JSON.stringify(value)}`,
                ),
            );
        // The pages where an object is drawn chosen, and what Properties calls the one it shows.
        const chosen = () =>
            b.evaluate(
                `(()=>{const d=${frame}.contentDocument,p=[...d.querySelectorAll('svg.page')],n=[...d.querySelectorAll('[data-chosen-in-text],[data-publishing-object][aria-pressed=true]')].map(e=>p.indexOf(e.closest('svg.page'))+1);return [...new Set(n)].join()+' '+document.querySelector(${jsHook('properties.title')}).textContent.trim()})()`,
            );
        const select = async (o) => {
            stage = `${o.what}: chosen${o.row ? ' in Layers' : ''}`;
            await queriesQuiet(b);
            const spot = await middle(o);
            await b.click(spot.x, spot.y);
            if (o.row) {
                const row = hook('layers.list', ` li[data-kind=${o.row}]`);
                await b.wait(() => b.evaluate(`!!document.querySelector(${JSON.stringify(row)})`));
                await click(`${row} ${hook('layers.select')}`);
            }
            await b
                .wait(
                    async () =>
                        (await chosen()) === (o.row ? ` ${o.title}` : `${o.page} ${o.title}`),
                )
                .catch(async (error) => {
                    throw Error(`${error.message}: chosen ${JSON.stringify(await chosen())}`);
                });
            await shows(fieldControl('wrap.choice'), 'none');
        };
        // Why a choice's icon is disabled, '' where it is not.
        const refused = (bar, kind) =>
            b.evaluate(
                jsWhy(
                    `document.querySelector(${JSON.stringify(`${bar.wrap} [data-value="${kind}"]`)})`,
                ),
            );
        // What a right click's menu says under the item `test` of the object at `spot`, '' where the
        // item can be chosen; `held` opens the menu that holds it first.
        const said = async (spot, test, held) => {
            const menu = hook('canvas.object-menu');
            await b.rightClick(spot.x, spot.y);
            if (held) await click(`${menu} ${held}`);
            const item = `document.querySelector(${JSON.stringify(`${menu} ${test}`)})`;
            await b.wait(() => b.evaluate(`!!${item}?.getClientRects().length`));
            const why = await b.evaluate(
                `(()=>{const e=${item},n=e.querySelector('.kit-menu__note');return e.disabled&&getComputedStyle(e).opacity==='1'?n?.textContent:e.disabled?'dimmed':''})()`,
            );
            await b.key('Escape');
            await b.wait(() => b.evaluate(`!${item}?.getClientRects().length`));
            return why;
        };

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('menu.file')})`));
        await ready();
        await b.evaluate('window.confirm=()=>true');
        await click(hook('view.workspace-design'));
        const file = path.join(b.downloadDir, 'wrap-choices.litryn');
        await fs.writeFile(file, opened);
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await bytes()) === opened);
        await ready();
        await queriesQuiet(b);
        assert.deepEqual((await state()).problems ?? [], [], 'the fixture has no problem');
        await click(hook('tool.select'));
        await openLayers(b);

        for (const o of objects) {
            o.bar = o.page < 5 ? BARS.page : BARS.text;
            o.boxed ??= o.page < 5 ? null : /on a page only/;
            const tall = o.call ? 20 : 24;
            o.box = { left: 34 * mm, right: 58 * mm, top: 26 * mm, bottom: (26 + tall) * mm };
            if (o.call) continue;
            stage = `${o.what} placed with Image, its place and width typed in its toolbar`;
            const before = await bytes();
            await b.files(hook('image.place-file'), [star]);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('tool.image')}).getAttribute('aria-pressed')==='true'`,
                ),
            );
            await queriesQuiet(b);
            // Beside the first line, so in text its call stands before the paragraph.
            const beside = await point(o.page, 34 * mm, 12 * mm);
            await b.click(beside.x, beside.y);
            await b.wait(async () => (await bytes()) !== before);
            await ready();
            // The call as it stands, read anew after each value typed: the last of its kind.
            const call = async () => {
                const text = await bytes();
                return /^\\image\([^)]*\)/.exec(text.slice(text.lastIndexOf('\\image(')))[0];
            };
            for (const [axis, value] of [
                ['x', o.page < 5 ? '34mm' : '24mm'],
                ['y', o.page < 5 ? '26mm' : '16mm'],
                ['width', '24mm'],
            ]) {
                await fill(o.bar[axis], value);
                const option = new RegExp(`\\b${axis}: ${value}[,)\\s]`);
                await b.wait(async () => option.test(await call()));
            }
            await ready();
            o.call = await call();
            console.log(`PASS ${stage}`);
        }

        // `base` with `options` last in the list of the object's call, which stands there once.
        const withOptions = (base, o, options) => {
            assert.equal(base.split(o.call).length, 2, `${o.what}: its call stands once`);
            return base.replace(o.call, () => o.call.replace(/\s*\)$/, (end) => options + end));
        };
        for (const [i, o] of objects.entries()) {
            const base = await bytes();
            const { box } = o;
            const written = (options) => withOptions(base, o, options);
            const choose = async (kind, place, options) => {
                stage = `${o.what}: ${kind}, by ${PLACES[place].by}`;
                const { cursor } = await state();
                await PLACES[place](o, kind);
                await step(written(options), cursor);
                await shows(fieldControl('wrap.choice'), kind);
                return around(o.page, box);
            };
            // Whether the lines stand so.
            const stand = (found, how, was) =>
                assert(
                    HOW[how](found, was),
                    `${stage}: its lines stand ${JSON.stringify(found)}, without a wrap ${JSON.stringify(was)}`,
                );
            await select(o);
            const plain = await around(o.page, box);
            assert(plain.over > 0 && plain.left > 0 && plain.right > 0, JSON.stringify(plain));
            for (const [k, kind] of WRAPS.entries()) {
                if (kind === 'outline' && o.boxed) {
                    assert.match(await refused(o.bar, kind), o.boxed, `${o.what}: its shape`);
                    continue;
                }
                stand(await choose(kind, (i + k) % PLACES.length, `, wrap: ${kind}`), kind, plain);
                if (kind !== 'bounds') continue;
                for (const [n, side] of SIDES.entries()) {
                    stage = `${o.what}: side ${side}, by ${n % 2 ? 'Properties' : 'its toolbar'}`;
                    const { cursor } = await state();
                    await chooseFromMenu(b, n % 2 ? fieldControl('wrap.side') : o.bar.side, side);
                    const own = side === 'both' ? '' : `, wrap-side: ${side}`;
                    await step(written(`, wrap: bounds${own}`), cursor);
                    await shows(o.bar.side, side);
                    await shows(fieldControl('wrap.side'), side);
                    stand(await around(o.page, box), side, plain);
                }
            }
            assert.deepEqual(await choose('none', (i + 2) % PLACES.length, ''), plain, stage);
            const { cursor } = await state();
            await b.key('z', ['Control']);
            await b.wait(async () => (await state()).cursor === cursor - 1);
            assert.equal(await bytes(), written(', wrap: jump-column'), `${stage}: undone`);
            await b.key('y', ['Control']);
            await step(base, cursor - 1);
            assert(!b.errors.length, JSON.stringify(b.errors));
            console.log(`PASS ${o.what}: every wrap and side`);
        }

        // A gap, `act` giving it: one Undo step writing `options`, the lines on the object's left
        // and right ending and starting that far from its box, in millimetres.
        for (const o of [objects[0], objects[4]]) {
            const base = await bytes();
            const gives = async (what, act, options, left, right = left) => {
                stage = `${o.what}: ${what}`;
                const { cursor } = await state();
                await act();
                await step(withOptions(base, o, options), cursor);
                const found = await around(o.page, o.box);
                assert(
                    !found.over &&
                        found.ends < o.box.left - (left - 0.01) * mm &&
                        Math.abs(found.starts - o.box.right - right * mm) < 0.01 * mm,
                    `${stage}: its lines stand ${JSON.stringify(found)}`,
                );
            };
            await select(o);
            const box = () => click(`${o.bar.wrap} [data-value="bounds"]`);
            await gives('around its box', box, ', wrap: bounds', 0);
            const typed = () => fill(o.bar.gap, '2mm');
            await gives('2mm typed in its toolbar', typed, ', wrap: bounds, wrap-gap: 2mm', 2);
            await shows(fieldControl('wrap.gap'), '2mm');
            // The link opens a field to each edge and writes nothing.
            await click(hook('wrap.gap-linked'));
            for (const edge of [
                fieldControl('wrap.gap-top'),
                fieldControl('wrap.gap-bottom'),
                fieldControl('wrap.gap-left'),
                fieldControl('wrap.gap-right'),
            ])
                await shows(edge, '2mm');
            const edges =
                ', wrap: bounds, wrap-gap: (top: 2mm, right: 5mm, bottom: 2mm, left: 2mm)';
            const one = () => fill(fieldControl('wrap.gap-right'), '5mm');
            await gives('5mm on its right alone', one, edges, 2, 5);
            await shows(o.bar.gap, '');
            const linked = () => click(hook('wrap.gap-linked'));
            await gives('one length again', linked, ', wrap: bounds, wrap-gap: 2mm', 2);
            const empty = () => fill(fieldControl('wrap.gap'), '');
            await gives('its gap emptied', empty, ', wrap: bounds', 0);
            const again = () => fill(fieldControl('wrap.gap'), '3mm');
            await gives('3mm typed in Properties', again, ', wrap: bounds, wrap-gap: 3mm', 3);
            stage = `${o.what}: None takes the gap out too`;
            const { cursor } = await state();
            await chooseFromMenu(b, fieldControl('wrap.choice'), 'none');
            await step(base, cursor);
            assert(!b.errors.length, JSON.stringify(b.errors));
            console.log(`PASS ${o.what}: its gap, on every side and to an edge`);
        }

        // Where a choice cannot be made, its icon and the menu's item say why before it is tried.
        const inText = objects[4];
        stage = `${inText.what}: its shape refused in the menu`;
        await select(inText);
        assert.match(
            await said(
                await middle(inText),
                hook('object-menu.wrap-outline'),
                hook('object-menu.wrap'),
            ),
            inText.boxed,
        );
        for (const [k, title, why] of [
            [0, 'post', /^In its line it wraps no text/],
            [1, 'Figure', /^A figure's text runs above and below it/],
        ]) {
            stage = `${title} in text: no wrap can be chosen`;
            const before = await bytes();
            const at = await b.evaluate(
                `(()=>{const s=${frame}.contentDocument.querySelectorAll('svg.page')[8],r=s.querySelectorAll('g[data-object]')[${k}].getBoundingClientRect(),p=new DOMPoint(r.x+r.width/2,r.y+r.height/2).matrixTransform(s.getScreenCTM().inverse());return{x:p.x,y:p.y}})()`,
            );
            const spot = await point(9, at.x, at.y);
            await b.click(spot.x, spot.y);
            await b.wait(async () => (await chosen()) === `9 ${title}`);
            for (const kind of WRAPS) assert.match(await refused(BARS.text, kind), why);
            assert.match(await said(spot, hook('object-menu.wrap')), why);
            assert.equal(await bytes(), before, 'nothing written');
            console.log(`PASS ${stage}`);
        }
        assert(!b.errors.length, JSON.stringify(b.errors));
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
