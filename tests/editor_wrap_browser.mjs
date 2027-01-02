// Text wrap in the running editor, through visible UI and real input only (LANGUAGE §5). The
// Text wrap example opens from the gallery; the harbour office, a rectangle with wrap: bounds,
// narrows the first column's lines beside it. Selected with the frame tool, Properties' Text wrap
// shows its Wrap; Above and below writes `wrap: jump` in one Undo step and the lines
// beside it go below it; Undo restores them. Moving it with its x moves the text
// around it to where it now stands, one Undo step. The gap edited, undone and redone shows the
// source's gap with the controls enabled when the office is selected again. The sand post has lines
// on both its sides; Side set to Larger side keeps them to one, one Undo step. The cropped
// photograph's lines keep to the part that shows; the Crop tool's left edge dragged moves them,
// one Undo step. The breakwater, a triangle with wrap: outline, has lines beside its outline
// that start past its edge as it widens; set to Around its box, one Undo step, the line beside
// its tip goes below it, and Around its shape again writes the example's bytes back. The tide
// tab, a decoration with its own wrap on the tide notes' later pages, takes Above and below from
// Layers, one Undo step. The tide board's footnote, at the foot of a page with a wrap, takes typing
// from the page and Undo. The quay's figure, anchored at its column's top beside a wrap, is set
// Above from Structure in one Undo step; set Bottom, it is a problem at the figure (3160), the
// text set as if no wrap reached it, until Undo.
// The beacon's star, a PNG with wrap: outline, takes Around its box and Around its shape
// again from Layers, one Undo step each.
// Every step checks the exact source bytes.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    NEAR,
    chooseFromMenu,
    chooseValue,
    clickExample,
    found,
    openLayers,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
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
const example = await fs.readFile('examples/text-wrap.litryn', 'utf8');
const office = '\\rectangle(x: 60mm, y: 40mm, width: 35mm, height: 30mm, fill: sand, wrap: bounds,';
assert(example.includes(office));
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
        // A visible page can be current while other pages are pending. Their
        // completion replaces the publication, retiring an open menu's reading.
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&!p.pendingNear(${NEAR})&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                ),
            );
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                const said = await b.evaluate(
                    `[...document.querySelectorAll('[role=alert]')].filter(e=>e.getClientRects().length).map(e=>e.textContent).join(' ')`,
                );
                const have = await source();
                let k = 0;
                while (k < have.length && have[k] === expected[k]) k++;
                const [got, want] = [have, expected].map((text) =>
                    JSON.stringify(text.slice(Math.max(0, k - 80), k + 80)),
                );
                throw Error(
                    `${error.message}: said ${JSON.stringify(said)}, have ${got}, want ${want}`,
                );
            }
            await ready();
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() => shown(selector));
            await b.clickElement(selector);
        };
        // Undo and Redo: the menu's item is disabled while a command, a source edit or a render is
        // in flight, and a press on a disabled one is no press. Each opens the menu, waits for the
        // enabled item, then for the history cursor to take its step.
        const history = async (name) => {
            const selector = { undo: hook('edit.undo'), redo: hook('edit.redo') }[name];
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${JSON.stringify(selector)}).disabled`),
            );
            const from = (await state()).cursor;
            await click(selector);
            await b.wait(async () => (await state()).cursor === from + (name === 'undo' ? -1 : 1));
        };
        // A select changed with the keyboard, from its value to the one asked over its enabled
        // options: each key is a change, so only the keys between them are pressed.
        const choose = (selector, value) => chooseValue(b, selector, value);
        const fill = async (selector, value) => {
            await click(selector);
            await b.key('a', ['Control']);
            await b.type(value);
            await b.key('Tab');
        };
        // A shape's field in Properties, its section opened when closed; a choice commits as it
        // is chosen.
        const field = async (control) => {
            await b.reveal(control);
            await b.wait(() => shown(control));
        };
        const pick = (control, value) => chooseFromMenu(b, control, value);
        const valueOf = (control) =>
            b.evaluate(`document.querySelector(${JSON.stringify(control)}).value`);
        // A point of the first page, x and y in inches, in the top document's coordinates; the
        // pane scrolls it into view.
        const pagePoint = (x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelector('svg.page'),w=f.contentWindow,o=f.getBoundingClientRect(),at=()=>{const m=s.getScreenCTM();return{x:m.a*${x}+m.c*${y}+m.e,y:m.b*${x}+m.d*${y}+m.f}},seen=Math.min(w.innerHeight,innerHeight-o.y);let p=at();if(p.y<24||p.y>seen-24){w.scrollBy(0,p.y-seen/2);p=at()}return{x:o.x+p.x,y:o.y+p.y}})()`,
            );
        // A drawn shape's handle in the page, where it stands, in inches.
        const handleAt = (x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=[...f.contentDocument.querySelectorAll('[data-publishing-object] rect')].find(r=>Math.abs(Number(r.getAttribute('x'))-${x})<0.01&&Math.abs(Number(r.getAttribute('y'))-${y})<0.01);if(!o)return null;o.scrollIntoView({block:'nearest'});const a=f.getBoundingClientRect(),r=o.getBoundingClientRect();return {x:a.x+r.x+r.width/2,y:a.y+r.y+r.height/2}})()`,
            );
        // The first lines of the page, as the worker reports them (in 2^32ths of an inch): the
        // first column's, set from its top. Beside the office a line has the room left of it and
        // its 3mm gap, 57mm less the column's 18mm; the buoy further down leaves 26mm. Lines are
        // matched to half a millimetre.
        const withRoom = async (mm) => {
            const lines = (await state()).usage?.lineDetails ?? [];
            if (lines.length < 16) return -1;
            const inch = 2 ** 32,
                room = (mm / 25.4) * inch;
            return lines.filter((l) => Math.abs(Number(l.body) - room) < inch / 50.8).length;
        };
        const besideOffice = () => withRoom(39);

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
        await ready();

        stage = 'the Text wrap example opens from the gallery';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Text wrap');
        await until(example);
        await b.wait(async () => (await besideOffice()) > 0);
        console.log(`PASS ${stage}`);

        stage = 'the office selected shows its Wrap';
        await click(hook('tool.select'));
        const at = { x: 60 / 25.4, y: 40 / 25.4 };
        const handle = await found(b, () => handleAt(at.x, at.y));
        await b.click(handle.x, handle.y);
        await field(fieldControl('wrap.choice'));
        await b.wait(async () => (await valueOf(fieldControl('wrap.choice'))) === 'bounds');
        console.log(`PASS ${stage}`);

        stage = 'Wrap: Above and below sets the lines beside it below it, one Undo step';
        const before = (await state()).cursor;
        await pick(fieldControl('wrap.choice'), 'jump');
        const jumped = example.replace(office, office.replace('wrap: bounds,', 'wrap: jump,'));
        assert.notEqual(jumped, example);
        await until(jumped);
        assert.equal((await state()).cursor, before + 1, 'one history step');
        await b.wait(async () => (await besideOffice()) === 0);
        await history('undo');
        await until(example);
        await b.wait(async () => (await besideOffice()) > 0);
        console.log(`PASS ${stage}`);

        stage = 'Gap: 12 points keeps the text further from the office, one Undo step';
        const gapHandle = await found(b, () => handleAt(at.x, at.y));
        await b.click(gapHandle.x, gapHandle.y);
        await field(fieldControl('wrap.gap'));
        const gapped = (await state()).cursor;
        await fill(fieldControl('wrap.gap'), '12pt');
        await until(example.replace('wrap-gap: 3mm)', 'wrap-gap: 12pt)'));
        assert.equal((await state()).cursor, gapped + 1, 'one history step');
        // The room beside it: 60mm less 12pt, less the column's 18mm.
        await b.wait(
            async () => (await besideOffice()) === 0 && (await withRoom(42 - 12 * (25.4 / 72))) > 0,
        );
        await history('undo');
        await until(example);
        await b.wait(async () => (await besideOffice()) > 0);
        console.log(`PASS ${stage}`);

        stage = 'Gap: Redo writes it again; re-selected, the controls are enabled and show it';
        // The gap shown is the source's, in its own unit.
        const gapShown = () =>
            b.evaluate(
                `(()=>{const g=document.querySelector(${jsFieldControl('wrap.gap')});return g.disabled?null:g.value})()`,
            );
        const reselect = async () => {
            const h = await found(b, () => handleAt(at.x, at.y));
            await b.click(h.x, h.y);
            await field(fieldControl('wrap.gap'));
        };
        await reselect();
        await b.wait(async () => (await gapShown()) === '3mm');
        await history('redo');
        await until(example.replace('wrap-gap: 3mm)', 'wrap-gap: 12pt)'));
        await reselect();
        await b.wait(async () => (await gapShown()) === '12pt');
        await history('undo');
        await until(example);
        await reselect();
        await b.wait(async () => (await gapShown()) === '3mm');
        console.log(`PASS ${stage}`);

        stage = 'moving the office moves the text around it';
        // Moved right, clear of the first column: its lines take their whole measure again, and
        // the second column's go to the office's left.
        const again = await found(b, () => handleAt(at.x, at.y));
        await b.click(again.x, again.y);
        await field(fieldControl('graphic.x'));
        const moved = (await state()).cursor;
        await fill(fieldControl('graphic.x'), '4in');
        await b.wait(async () => (await source()) !== example);
        await ready();
        assert.match(await source(), /\\rectangle\(x: 101\.6mm, y: 40mm,/);
        assert.equal((await state()).cursor, moved + 1, 'one history step');
        await b.wait(async () => (await besideOffice()) === 0);
        await history('undo');
        await until(example);
        await b.wait(async () => (await besideOffice()) > 0);
        console.log(`PASS ${stage}`);

        stage = 'the jetty, a rectangle in a group, shows its Wrap';
        // A shape in a group wraps. A press on it chooses its group, and a double click goes
        // inside to it: selected, its Wrap is enabled and reads Above and below.
        await b.wait(async () => (await handleAt(18 / 25.4, 150 / 25.4)) !== null);
        const jetty = await pagePoint(43 / 25.4, 155 / 25.4);
        await b.clicks(jetty.x, jetty.y, { count: 2 });
        await b.wait(() =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsFieldControl('wrap.choice')});return !!w&&!w.disabled&&w.value==='jump'})()`,
            ),
        );
        console.log(`PASS ${stage}`);

        stage = "the post's Side: Larger side keeps the text to one side, one Undo step";
        // The sand post, text on both its sides, stands at the top of the first column: beside it a row
        // holds a line of 24.5mm on its left and one of 16.5mm on its right; on its larger side
        // only the left ones stand.
        const postAt = { x: 44 / 25.4, y: 23 / 25.4 };
        await b.wait(async () => (await withRoom(16.5)) > 0 && (await withRoom(24.5)) > 0);
        const postHandle = await found(b, () => handleAt(postAt.x, postAt.y));
        await b.click(postHandle.x, postHandle.y);
        await field(fieldControl('wrap.side'));
        await b.wait(async () => (await valueOf(fieldControl('wrap.side'))) === 'both');
        const sided = (await state()).cursor;
        await pick(fieldControl('wrap.side'), 'largest');
        const post = 'wrap: bounds,\n           wrap-gap: 1.5mm)';
        assert(example.includes(post));
        await until(
            example.replace(post, 'wrap: bounds,\n           wrap-gap: 1.5mm, wrap-side: largest)'),
        );
        assert.equal((await state()).cursor, sided + 1, 'one history step');
        await b.wait(async () => (await withRoom(16.5)) === 0 && (await withRoom(24.5)) > 0);
        await history('undo');
        await until(example);
        await b.wait(async () => (await withRoom(16.5)) > 0);
        console.log(`PASS ${stage}`);

        stage =
            'the cropped photograph wraps what shows of it; a crop moves the text, one Undo step';
        // Its group (98mm, 80mm, 32mm wide, clip: bounds) shows the photograph's right part: the
        // second column's lines beside it end left of it, by 98mm less its 2mm gap. The whole
        // photograph, from 68mm, would leave them no room. The worker reports the first
        // column's lines only, so the lines are read with the caret: clicked into each line
        // beside it and moved to its end.
        // The caret's centre on the page, in millimetres.
        const caretAt = () =>
            b.evaluate(
                `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,c=d.querySelector('[data-native-edit=caret]');if(!c)return null;const s=c.closest('svg.page'),r=c.getBoundingClientRect(),p=s.getBoundingClientRect(),u=p.width/148;return{x:(r.left+r.width/2-p.left)/u,y:(r.top+r.height/2-p.top)/u}})()`,
            );
        // The furthest end of the second column's lines beside it: each clicked into at its
        // start, its caret then moved to its end.
        const lineEnds = async () => {
            let most = 0;
            for (const y of [82, 88, 93, 97.5]) {
                const at = await pagePoint(77.5 / 25.4, y / 25.4);
                await b.click(at.x, at.y);
                await b.wait(async () => {
                    const c = await caretAt();
                    return c !== null && Math.abs(c.y - y) < 2.3 && c.x > 76 && c.x < 80;
                });
                // Right, cluster by cluster, until the caret leaves the line.
                const line = (await caretAt()).y;
                for (let i = 0; i < 40; i++) {
                    const was = await caretAt();
                    most = Math.max(most, was.x);
                    await b.key('ArrowRight');
                    await b.wait(async () => {
                        const c = await caretAt();
                        return c.x !== was.x || c.y !== was.y;
                    });
                    if (Math.abs((await caretAt()).y - line) > 2) break;
                }
            }
            return most;
        };
        // The text tool to place the caret, the frame tool to select objects.
        const tool = (frames) => click(frames ? hook('tool.select') : hook('tool.text'));
        await tool(false);
        const ends = await lineEnds();
        assert(ends > 90 && ends <= 96.2, `lines beside the photograph end at ${ends}mm`);
        await tool(true);
        const photo = await pagePoint(114 / 25.4, 89 / 25.4);
        // Selected once the frame tool has taken over the page's clicks.
        await b.wait(async () => {
            await b.click(photo.x, photo.y);
            await ready();
            return b.evaluate(
                `document.querySelector(${jsHook('properties.title')}).textContent==='Image'`,
            );
        });
        const cropped = (await state()).cursor;
        await click(hook('tool.crop'));
        const inFrame = (selector) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),e=f.contentDocument.querySelector(${JSON.stringify(selector)});if(!e)return null;const o=f.getBoundingClientRect(),r=e.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
            );
        const left = await found(b, () => inFrame('[data-publishing-crop-handle=left]'));
        const inch = (await pagePoint(1, 0)).x - (await pagePoint(0, 0)).x;
        // A quarter inch narrower from the left: the window starts 6.35mm further right.
        await b.dragBy(left, inch / 4, 0);
        await b.wait(async () => (await source()) !== example);
        await ready();
        assert.match(await source(), /\\group\([^)]*clip: bounds\)\{/);
        assert.equal((await state()).cursor, cropped + 1, 'one history step');
        await tool(false);
        const wider = await lineEnds();
        assert(wider > 97 && wider <= 102.6, `cropped, the lines end at ${wider}mm`);
        await history('undo');
        await until(example);
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);
        stage =
            "Home and End: a line's first and last native caret positions, beside the post and on a full line; Shift+End selects";
        // The post (44mm to 53mm, 1.5mm gap, text on both sides) parts the first column's lines at
        // 28mm into stretches from 18mm to 42.5mm and from 54.5mm to 71mm: Home and End keep to
        // the stretch clicked. A line at 95mm runs the column's width; End is where Right walks
        // to before the caret leaves the line.
        await tool(false);
        const clickAt = async (x, y) => {
            const at = await pagePoint(x / 25.4, y / 25.4);
            await b.click(at.x, at.y);
            await b.wait(async () => {
                const c = await caretAt();
                return c !== null && Math.abs(c.y - y) < 2.3 && Math.abs(c.x - x) < 3;
            });
            return caretAt();
        };
        const press = async (key, modifiers = []) => {
            const was = await caretAt();
            await b.key(key, modifiers);
            await b.wait(async () => {
                const c = await caretAt();
                return c !== null && (c.x !== was.x || c.y !== was.y);
            });
            return caretAt();
        };
        const inLeft = await clickAt(30, 28);
        const leftEnd = await press('End');
        assert(
            leftEnd.x > inLeft.x && leftEnd.x < 42.6 && Math.abs(leftEnd.y - inLeft.y) < 0.5,
            `End in the left stretch at ${JSON.stringify(leftEnd)}`,
        );
        const leftHome = await press('Home');
        assert(leftHome.x < 18.6 && Math.abs(leftHome.y - inLeft.y) < 0.5, 'Home at 18mm');
        const right = await clickAt(62, 28);
        const rightHome = await press('Home');
        assert(
            rightHome.x > 54.4 && rightHome.x < 58 && Math.abs(rightHome.y - right.y) < 0.5,
            `Home in the right stretch at ${JSON.stringify(rightHome)}`,
        );
        const rightEnd = await press('End');
        assert(rightEnd.x > right.x && rightEnd.x < 71.1 && Math.abs(rightEnd.y - right.y) < 0.5);
        const full = await clickAt(40, 95);
        const fullHome = await press('Home');
        assert(fullHome.x < 18.6 && Math.abs(fullHome.y - full.y) < 0.5);
        let walked = fullHome.x;
        for (let i = 0; i < 120; i++) {
            const c = await press('ArrowRight');
            if (Math.abs(c.y - full.y) > 2) break;
            walked = Math.max(walked, c.x);
        }
        await clickAt(40, 95);
        const fullEnd = await press('End');
        assert(
            Math.abs(fullEnd.x - walked) < 0.02 && Math.abs(fullEnd.y - full.y) < 0.5,
            `End at ${fullEnd.x}mm, Right's last stop on the line at ${walked}mm`,
        );
        await press('Home');
        const selected = await press('End', ['Shift']);
        assert(Math.abs(selected.x - fullEnd.x) < 0.02, 'Shift+End moves the focus to the end');
        // The highlight, in the page's millimetres, covers the line from Home's place to End's.
        const highlight = await b.evaluate(
            `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument;return[...d.querySelectorAll('rect[data-native-edit=range]')].map(e=>{const p=e.closest('svg.page').getBoundingClientRect(),u=p.width/148,r=e.getBoundingClientRect();return{left:(r.left-p.left)/u,right:(r.right-p.left)/u,top:(r.top-p.top)/u,bottom:(r.bottom-p.top)/u}})})()`,
        );
        const onLine = highlight.filter((r) => r.top <= full.y && r.bottom >= full.y);
        assert(
            onLine.length > 0 &&
                Math.min(...onLine.map((r) => r.left)) < fullHome.x + 0.5 &&
                Math.max(...onLine.map((r) => r.right)) > fullEnd.x - 0.5,
            `Shift+End selects the line: ${JSON.stringify(onLine)}`,
        );
        assert.equal(await source(), example, 'navigation writes nothing');
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);
        stage =
            'the breakwater wraps its outline: a line near its tip starts inside its box; Around its box and Around its shape again from Properties, one step each';
        // The weed triangle (wrap: outline, 1.5mm gap) stands at the second column's left edge,
        // its tip at (77mm, 103mm), its foot 18mm wide at 119mm: a line just below its tip starts
        // a little right of the edge, where its outline is, and each line below it further
        // right. Around its box (77mm to 95mm, grown by its gap) every line beside it starts at
        // the gap's edge: the one that also meets the photograph's wrap above it has no room there
        // and goes down past that alone. Home on the line clicked reads where it starts.
        const besideTip = async () => {
            const was = await caretAt();
            const at = await pagePoint(110 / 25.4, 106 / 25.4);
            await b.click(at.x, at.y);
            await b.wait(async () => {
                const c = await caretAt();
                return c !== null && (!was || c.x !== was.x || c.y !== was.y) && c.x > 80;
            });
            const line = await caretAt();
            return { y: line.y, start: (await press('Home')).x };
        };
        await tool(false);
        const outlined = await besideTip();
        assert(
            Math.abs(outlined.y - 106) < 2.3 && outlined.start > 77 && outlined.start < 90,
            `beside the outline a line starts at ${JSON.stringify(outlined)}`,
        );
        await tool(true);
        const breakwater = await found(b, () => handleAt(77 / 25.4, 103 / 25.4));
        await b.click(breakwater.x, breakwater.y);
        await b.wait(async () => (await valueOf(fieldControl('wrap.choice'))) === 'outline');
        const boxed = (await state()).cursor;
        await pick(fieldControl('wrap.choice'), 'bounds');
        const breakwaterWrap = 'y: 103mm, fill: weed, wrap: outline,';
        assert(example.includes(breakwaterWrap));
        await until(example.replace(breakwaterWrap, 'y: 103mm, fill: weed, wrap: bounds,'));
        assert.equal((await state()).cursor, boxed + 1, 'one history step');
        await tool(false);
        const around = await besideTip();
        assert(
            Math.abs(around.y - 106) < 3 && Math.abs(around.start - 96.5) < 0.1,
            `around its box a line starts at ${JSON.stringify(around)}`,
        );
        // Around its shape again from Properties: the example's bytes, one more step.
        await tool(true);
        const boxedHandle = await found(b, () => handleAt(77 / 25.4, 103 / 25.4));
        await b.click(boxedHandle.x, boxedHandle.y);
        await b.wait(async () => (await valueOf(fieldControl('wrap.choice'))) === 'bounds');
        await pick(fieldControl('wrap.choice'), 'outline');
        await until(example);
        assert.equal((await state()).cursor, boxed + 2, 'one history step back');
        await tool(false);
        const restored = await besideTip();
        assert(
            Math.abs(restored.y - 106) < 2.3 && Math.abs(restored.start - outlined.start) < 0.02,
        );
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);
        stage = "the lighthouse group's own wrap: Above and below from Layers, one Undo step";
        // A group of two shapes with wrap: bounds and a 2mm gap: the second column's lines beside
        // it end left of 113mm less 2mm; jumped, no line stands beside it.
        await tool(false);
        const besideLighthouse = async () => {
            const at = await pagePoint(84 / 25.4, 135 / 25.4);
            await b.click(at.x, at.y);
            await b.wait(async () => (await caretAt()) !== null);
            return caretAt();
        };
        const beside = await besideLighthouse();
        assert(Math.abs(beside.y - 135) < 3, `a line beside the lighthouse at ${beside.y}mm`);
        await b.evaluate(`document.querySelector(${jsHook('pages.panel')}).hidden=false`);
        await openLayers(b);
        await click(`${hook('pages.list')} button`);
        stage = 'ignore wraps on this frame, then clear the flag and undo both edits';
        const frameRow = `${hook('layers.list')} [data-layer="text"] ${hook('layers.select')}`;
        const selectFrame = async (on) => {
            // Moving to a page can publish its viewport before the graph is read.
            await ready();
            await click(frameRow);
            await ready();
            await field(hook('frame.wrap-ignore'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('frame.wrap-ignore')}).checked===${on}`,
                ),
            );
        };
        await selectFrame(false);
        const steps = (await state()).cursor;
        const ignored = example.replace('\\frame(text, ', '\\frame(text, wrap-ignore: true, ');
        assert.notEqual(ignored, example);
        await click(hook('frame.wrap-ignore'));
        await until(ignored);
        assert.equal(await besideOffice(), 0, 'no line wraps beside the harbour office');
        assert.equal((await state()).cursor, steps + 1);
        await selectFrame(true);
        await click(hook('frame.wrap-ignore'));
        await until(example);
        await b.wait(async () => (await besideOffice()) > 0);
        assert.equal((await state()).cursor, steps + 2);
        await history('undo');
        await until(ignored);
        await history('undo');
        await until(example);
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);
        stage = "the lighthouse group's own wrap: Above and below from Layers, one Undo step";
        // Front first: the lighthouse is the page's frontmost group.
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('layers.list', ' li[data-kind=group]')})`,
            ),
        );
        const row = await b.evaluate(
            `document.querySelector(${jsHook('layers.list', ' li[data-kind=group]')}).dataset.layer`,
        );
        await click(
            `${hook('layers.list')} [data-layer=${JSON.stringify(row)}] ${hook('layers.select')}`,
        );
        await field(fieldControl('wrap.choice'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsFieldControl('wrap.choice')})?.value==='bounds'&&document.querySelector(${jsFieldControl('wrap.gap')})?.value==='2mm'`,
            ),
        );
        const lit = (await state()).cursor;
        await pick(fieldControl('wrap.choice'), 'jump');
        const lighthouse = '\\group(wrap: bounds, wrap-gap: 2mm){';
        assert(example.includes(lighthouse));
        await until(example.replace(lighthouse, '\\group(wrap: jump, wrap-gap: 2mm){'));
        assert.equal((await state()).cursor, lit + 1, 'one history step');
        await tool(false);
        const past = await besideLighthouse();
        assert(past.y < 116 || past.y > 150, `no line beside it: one at ${past.y}mm`);
        await history('undo');
        await until(example);
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);

        stage = "the bollard's own wrap, a use of an artwork: Side Left from Layers, one Undo step";
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('layers.list', ' li[data-kind=instance]')})`,
            ),
        );
        const used = await b.evaluate(
            `document.querySelector(${jsHook('layers.list', ' li[data-kind=instance]')}).dataset.layer`,
        );
        await click(
            `${hook('layers.list')} [data-layer=${JSON.stringify(used)}] ${hook('layers.select')}`,
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsFieldControl('wrap.choice')})?.value==='bounds'&&document.querySelector(${jsFieldControl('wrap.side')})?.value==='right'`,
            ),
        );
        const bollard = 'wrap: bounds, wrap-side: right, wrap-gap: 1.5mm)';
        assert(example.includes(bollard));
        const sided2 = (await state()).cursor;
        // Choosing Left commits the new side once.
        await pick(fieldControl('wrap.side'), 'left');
        await until(example.replace(bollard, 'wrap: bounds, wrap-side: left, wrap-gap: 1.5mm)'));
        assert.equal((await state()).cursor, sided2 + 1, 'one history step');
        await history('undo');
        await until(example);
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);

        stage =
            "the tide tab's own wrap, a decoration on the tide notes' later pages: Above and below from Layers, one Undo step";
        // The paginate's second page, the document's third: Layers lists its decoration, whose
        // Text wrap edits its `decorations:` entry.
        await click(`${hook('pages.list')} li:nth-child(3) ${hook('pages.select')}`);
        await b.wait(() =>
            b.evaluate(
                `[...document.querySelectorAll((${jsHook('layers.list', ' li[data-kind=instance] ')}+${jsHook('layers.select')}))].some(e=>e.textContent.startsWith('tide'))`,
            ),
        );
        await ready();
        const tab = await b.evaluate(
            `[...document.querySelectorAll(${jsHook('layers.list', ' li[data-kind=instance]')})].find(e=>e.querySelector(${jsHook('layers.select')}).textContent.startsWith('tide')).dataset.layer`,
        );
        await click(
            `${hook('layers.list')} [data-layer=${JSON.stringify(tab)}] ${hook('layers.select')}`,
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsFieldControl('wrap.choice')})?.value==='bounds'&&document.querySelector(${jsFieldControl('wrap.gap')})?.value==='3mm'`,
            ),
        );
        const decorated = '\\tide(wrap: bounds, wrap-gap: 3mm)';
        assert(example.includes(decorated));
        const tabbed = (await state()).cursor;
        await pick(fieldControl('wrap.choice'), 'jump');
        await until(example.replace(decorated, '\\tide(wrap: jump, wrap-gap: 3mm)'));
        assert.equal((await state()).cursor, tabbed + 1, 'one history step');
        // The row represents a decoration. Its entry can change, its generated
        // instance never becomes an ordinary object selection.
        await click(
            `${hook('layers.list')} [data-layer=${JSON.stringify(tab)}] ${hook('layers.select')}`,
        );
        await field(fieldControl('wrap.gap'));
        assert.equal(await shown(hook('object.delete')), false);
        assert.equal(await shown(fieldControl('object-style.choice')), false);
        await fill(fieldControl('wrap.gap'), '12pt');
        await until(example.replace(decorated, '\\tide(wrap: jump, wrap-gap: 12pt)'));
        assert.equal((await state()).cursor, tabbed + 2, 'one gap change');
        await history('undo');
        await until(example.replace(decorated, '\\tide(wrap: jump, wrap-gap: 3mm)'));
        await history('undo');
        await until(example);
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);

        stage =
            "the tide board's footnote at the foot of the tide notes' first page, beside the needle's wrap: typed into from the page, Undo";
        // The note's first line at 178mm to 183mm down page 2, from 19mm across (its number),
        // its text from 24mm: the whole measure, no wrap in its area.
        await tool(false);
        await click(`${hook('pages.list')} li:nth-child(2) ${hook('pages.select')}`);
        await ready();
        const notePoint = (x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[1],w=f.contentWindow,o=f.getBoundingClientRect(),at=()=>{const m=s.getScreenCTM();return{x:m.a*${x}+m.c*${y}+m.e,y:m.b*${x}+m.d*${y}+m.f}},seen=Math.min(w.innerHeight,innerHeight-o.y);let p=at();if(p.y<24||p.y>seen-24){w.scrollBy(0,p.y-seen/2);p=at()}return{x:o.x+p.x,y:o.y+p.y}})()`,
            );
        const board = await notePoint(34 / 25.4, 180.7 / 25.4);
        await b.click(board.x, board.y);
        await b.wait(async () => {
            const c = await caretAt();
            return c !== null && Math.abs(c.y - 180.7) < 2.3 && c.x > 24 && c.x < 45;
        });
        const noted = (await state()).cursor;
        await b.key('Home');
        await b.wait(async () => {
            const c = await caretAt();
            return c !== null && c.x < 25.5 && Math.abs(c.y - 180.7) < 2.3;
        });
        await b.type('Chalked. ');
        const board0 = '\\footnote{The board is wiped';
        assert(example.includes(board0));
        await until(example.replace(board0, '\\footnote{Chalked. The board is wiped'));
        const typed = (await state()).cursor - noted;
        assert(typed >= 1, 'typing is in the history');
        for (let i = 0; i < typed; i++) await history('undo');
        await until(example);
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);

        stage =
            "the quay's figure at its column's top beside the gauge house's wrap: Anchor Above from Structure, one Undo step";
        // Written after the quay's first paragraph, the figure stands at the column's top and
        // moves only that paragraph's lines, none of which the gauge house's wrap meets.
        await click(`${hook('pages.list')} li:nth-child(4) ${hook('pages.select')}`);
        await ready();
        const gauge = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),e=f.contentDocument.querySelector('[data-figure] path,[data-figure] rect');if(!e)return null;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=e.closest('svg.page').getBoundingClientRect();return{top:(r.top-s.top)/s.height,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
            );
        // The text controls above Structure show their last reading until the page's
        // selection has been read. After Undo that can move Apply by a panel's height.
        // Wait for this selection (or for its reading to clear) before using the form.
        const setAnchor = async (value) => {
            const { revision, artifact } = await state();
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,t=p?.commandSelection(p.publication),r=document.querySelector(${jsHook('properties.text')})?.dataset.revision;return p?.isActive()&&p.identity.revision===${JSON.stringify(revision)}&&p.identity.publication===${JSON.stringify(artifact.publication)}&&(t?r?.endsWith(':'+t.join(':')):!r)})()`,
                ),
            );
            await choose(hook('figure.anchor'), value);
            await click(hook('figure.apply'));
        };
        const atTop = await found(b, gauge);
        assert(Math.abs(atTop.top - 18 / 210) < 0.003, `the figure at ${atTop.top} of the page`);
        await b.click(atTop.x, atTop.y);
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('structure.figure-form')}).hidden`),
        );
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('figure.anchor')}).value`),
            'top',
        );
        const lifted = (await state()).cursor;
        await setAnchor('above');
        const topped = '\\figure(anchor: top){';
        assert(example.includes(topped));
        // Above is where a figure stands when it says nothing, so its option goes.
        await until(example.replace(topped, '\\figure{'));
        assert.equal((await state()).cursor, lifted + 1, 'one history step');
        await b.wait(async () => (await gauge()).top > atTop.top + 0.05);
        await history('undo');
        await until(example);
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);

        stage =
            "the quay's figure at its column's bottom would move lines beside the wrap: a problem at the figure (3160), the text set as if no wrap reached it";
        await ready();
        const bottomed = example.replace(topped, '\\figure(anchor: bottom){');
        await b.wait(async () => Math.abs((await gauge())?.top - atTop.top) < 0.003);
        const figure = await gauge();
        await b.click(figure.x, figure.y);
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${jsHook('structure.figure-form')}).hidden&&document.querySelector(${jsHook('figure.anchor')}).value==='top'`,
            ),
        );
        await setAnchor('bottom');
        await until(bottomed);
        assert.equal((await state()).cursor, lifted + 1, 'one anchor change');
        await b.wait(
            async () =>
                ((await state()).problems ?? []).some(
                    (problem) =>
                        problem.code === 3160 &&
                        problem.from === bottomed.indexOf('\\figure(anchor: bottom)'),
                ) && (await state()).preview === 'current',
        );
        await history('undo');
        await until(example);
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);

        stage =
            "the beacon's star, a PNG wrapping its alpha outline: Around its box and Around its shape again from Layers, one Undo step each";
        // Page 5: Layers lists the star's image, whose Text wrap edits its own wrap.
        await click(`${hook('pages.list')} li:nth-child(5) ${hook('pages.select')}`);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('layers.list', ' li[data-kind=image]')})`,
            ),
        );
        const starRow = await b.evaluate(
            `document.querySelector(${jsHook('layers.list', ' li[data-kind=image]')}).dataset.layer`,
        );
        await click(
            `${hook('layers.list')} [data-layer=${JSON.stringify(starRow)}] ${hook('layers.select')}`,
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsFieldControl('wrap.choice')})?.value==='outline'&&document.querySelector(${jsFieldControl('wrap.choice')}).choices.some(c=>c.value==='outline'&&!c.disabled)`,
            ),
        );
        const starWrap = 'width: 36mm, wrap: outline,';
        assert(example.includes(starWrap));
        const starred = (await state()).cursor;
        await pick(fieldControl('wrap.choice'), 'bounds');
        const starBoxed = example.replace(starWrap, 'width: 36mm, wrap: bounds,');
        await until(starBoxed);
        assert.equal((await state()).cursor, starred + 1, 'one history step');
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsFieldControl('wrap.choice')})?.value==='bounds'`,
            ),
        );
        await pick(fieldControl('wrap.choice'), 'outline');
        await until(example);
        assert.equal((await state()).cursor, starred + 2, 'one more history step');
        assert.deepEqual(b.errors, []);
        console.log(`PASS ${stage}`);
        console.log(
            'PASS text wrap: Properties sets Wrap, Side and Gap in one Undo step each, ' +
                'the text goes around the shape, on both its sides or below it, around what shows ' +
                "of a cropped photograph, a group's shapes together and an artwork's use, and moving the shape " +
                'moves the text around it',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
