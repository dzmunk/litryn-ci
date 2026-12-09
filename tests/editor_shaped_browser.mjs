// Shaped frames in the running editor, through visible UI and real input only (LANGUAGE §5).
// The Shaped frames example opens from the gallery; the oval basin's first lines are narrowed by
// its ellipse. Selected with the frame tool, the frame inspector shows its Shape, Ellipse; Rectangle
// writes `width: 112mm, height: 90mm` in place of the shape in one Undo step and its lines take
// the whole box; Undo restores the ellipse. The declared outline `bay` is chosen by name in one
// Undo step, and `slip`, whose notch leaves text on both its sides. Every step checks the exact
// source bytes. Then the Frame alignment example: its card's
// Vertical align reads Center; Bottom writes `vertical-align: bottom` in one Undo step and its
// title, clicked into with the text tool, stands lower in the card; Undo restores it. The foot
// frame writes no height (`grow: up`): its Height is read-only, and typing a second line into it
// raises its top while its foot stays.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { clickExample, withEditorBrowser } from './editor_browser_driver.mjs';
import { fieldControl, hook, jsFieldControl, jsHook, jsHookKey } from './editor_hooks.mjs';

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
const example = await fs.readFile('examples/shaped-frames.litryn', 'utf8');
const oval = 'shape: \\ellipse(width: 112mm, height: 90mm)';
assert(example.includes(oval));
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
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                ),
            );
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                const said = await b.evaluate(
                    `[document.querySelector(${jsHook('properties.action-error')})?.textContent??'',document.querySelector(${jsHook('status.notice')})?.textContent??''].filter(Boolean).join(' / ')`,
                );
                throw Error(
                    `${error.message}: said ${JSON.stringify(said)}; expected ${JSON.stringify(expected)}, have ${JSON.stringify(await source())}`,
                );
            }
            await ready();
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() => shown(selector));
            await b.clickElement(selector);
        };
        // A select changed with the keyboard, from its value to the one asked over its enabled
        // options: each key is a change, so only the keys between them are pressed.
        const choose = async (selector, value) => {
            await b.reveal(selector);
            const [from, to] = await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.focus();const o=[...e.options].filter(o=>!o.disabled);return [o.findIndex(o=>o.value===e.value),o.findIndex(o=>o.value===${JSON.stringify(value)})]})()`,
            );
            assert(from >= 0 && to >= 0, `${selector} offers ${value}`);
            for (let i = from; i < to; i++) await b.key('ArrowDown');
            for (let i = from; i > to; i--) await b.key('ArrowUp');
            await b.key('Tab');
        };
        // A frame's handle in the page, by its id.
        const handle = (id) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.contentDocument.querySelector('[data-publishing-object=${JSON.stringify(id)}] rect');if(!o)return null;o.scrollIntoView({block:'nearest'});const a=f.getBoundingClientRect(),r=o.getBoundingClientRect();return {x:a.x+r.x+r.width/2,y:a.y+r.y+r.height/2,height:r.height}})()`,
            );
        // The page's first lines, the oval's, as the worker reports them: narrowed at the top of
        // the ellipse, each its column's width in a rectangle.
        const narrowedFirst = async () => {
            const lines = (await state()).usage?.lineDetails ?? [];
            if (lines.length < 8) return null;
            const widest = lines.reduce((m, l) => (BigInt(l.body) > m ? BigInt(l.body) : m), 0n);
            return BigInt(lines[0].body) < widest;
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
        await ready();

        stage = 'the Shaped frames example opens from the gallery';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Shaped frames');
        await until(example);
        await b.wait(async () => (await narrowedFirst()) === true);
        console.log(`PASS ${stage}`);

        stage = 'the oval selected shows its Shape';
        await click(hook('tool.select'));
        await b.wait(async () => (await handle('pond')) !== null);
        const at = await handle('pond');
        await b.click(at.x, at.y);
        await b.wait(() => shown(fieldControl('frame.shape')));
        await b.wait(
            async () =>
                (await b.evaluate(
                    `document.querySelector(${jsFieldControl('frame.shape')}).value`,
                )) === 'ellipse',
        );
        console.log(`PASS ${stage}`);

        stage = 'Shape: Rectangle writes its width and height, one Undo step';
        const before = (await state()).cursor;
        await choose(fieldControl('frame.shape'), 'rectangle');
        const boxed = example.replace(oval, 'width: 112mm, height: 90mm');
        assert.notEqual(boxed, example);
        await until(boxed);
        assert.equal((await state()).cursor, before + 1, 'one history step');
        await b.wait(async () => (await narrowedFirst()) === false);
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => (await narrowedFirst()) === true);
        console.log(`PASS ${stage}`);

        stage = 'Shape: a declared outline by its name';
        await b.wait(async () => (await handle('pond')) !== null);
        const again = await handle('pond');
        await b.click(again.x, again.y);
        await b.wait(
            async () =>
                (await b.evaluate(
                    `document.querySelector(${jsFieldControl('frame.shape')}).value`,
                )) === 'ellipse',
        );
        const named = (await state()).cursor;
        await choose(fieldControl('frame.shape'), 'bay');
        await until(example.replace(oval, 'shape: bay'));
        assert.equal((await state()).cursor, named + 1, 'one history step');
        console.log(`PASS ${stage}`);

        stage = 'Shape: slip, its notch with text on both sides';
        // Beside the notch, 46mm to 66mm down to 40mm, each row holds two lines of 40mm, the
        // stretch either side less the 3mm inset at each end.
        const notched = async () => {
            const lines = (await state()).usage?.lineDetails ?? [];
            const inch = 2 ** 32,
                room = (40 / 25.4) * inch;
            return lines.filter((l) => Math.abs(Number(l.body) - room) < inch / 50.8).length;
        };
        // From bay, the next outline offered: one key, one change.
        await b.wait(async () => (await handle('pond')) !== null);
        const third = await handle('pond');
        await b.click(third.x, third.y);
        await b.wait(
            async () =>
                (await b.evaluate(
                    `document.querySelector(${jsFieldControl('frame.shape')}).value`,
                )) === 'bay',
        );
        const slipped = (await state()).cursor;
        await choose(fieldControl('frame.shape'), 'slip');
        await until(example.replace(oval, 'shape: slip'));
        assert.equal((await state()).cursor, slipped + 1, 'one history step');
        await b.wait(async () => (await notched()) >= 4);
        await click(hook('edit.undo'));
        await until(example.replace(oval, 'shape: bay'));
        await b.wait(async () => (await notched()) < 4);
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'the buoy, a shaped frame in a turned group: Shape in one Undo step, and typing';
        // Its frame selected on the second page: Shape reads Ellipse and Rectangle writes its
        // width and height, one step. With the text tool a click at its middle places a caret in
        // its turned lines, and typing writes into its text.
        await b.wait(async () => (await handle('buoy')) !== null);
        const buoy = await handle('buoy');
        // Selected once the inspector names it (the oval, an ellipse too, was selected before).
        await b.wait(async () => {
            await b.click(buoy.x, buoy.y);
            await ready();
            return b.evaluate(
                `!!document.querySelector(${jsHookKey('properties.object', 'buoy', ':not([hidden])')})&&document.querySelector(${jsFieldControl('frame.shape')}).value==='ellipse'`,
            );
        });
        const grouped = (await state()).cursor;
        await choose(fieldControl('frame.shape'), 'rectangle');
        await b.wait(async () =>
            (await source()).includes('\\frame(buoy, width: 90mm, height: 70mm'),
        );
        await ready();
        assert.equal((await state()).cursor, grouped + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(example);
        await click(hook('tool.text'));
        // Above the frame's middle, in its text: the lines fill the oval's upper part and end
        // near its middle.
        await b.click(buoy.x, buoy.y - 0.15 * buoy.height);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-native-edit=caret]')`,
            ),
        );
        await b.type('Tide ');
        await b.wait(async () => (await source()).length === example.length + 5);
        const typed = await source();
        let changed = 0;
        while (typed[changed] === example[changed]) changed++;
        assert(
            changed > example.indexOf('\\frame(buoy') &&
                changed < example.indexOf('\\seal(x: 20mm'),
            'typed into the buoy',
        );
        for (let i = 0; i < 5; i++) await b.key('Backspace');
        await until(example);
        console.log(`PASS ${stage}`);

        stage = "the Frame alignment example: the card's Vertical align reads Center";
        const aligned = await fs.readFile('examples/frame-alignment.litryn', 'utf8');
        assert(aligned.includes('vertical-align: center'));
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Frame alignment');
        await until(aligned);
        // A point in the card, `down` of the way from its top, as the page shows it.
        const inCard = (down) =>
            `(first)=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.contentDocument.querySelector('[data-publishing-object="card"] rect');if(!o)return null;if(first)o.scrollIntoView({block:'nearest'});const a=f.getBoundingClientRect(),r=o.getBoundingClientRect();return {x:a.x+r.x+r.width/2,y:a.y+r.y+r.height*${down},within:f}}`;
        const selectCard = async () => {
            await click(hook('tool.select'));
            await b.wait(async () => {
                await b.clickAt(inCard(0.5));
                await ready();
                return b.evaluate(
                    `!!document.querySelector(${jsHookKey('properties.object', 'card', ':not([hidden])')})`,
                );
            });
        };
        // The caret a click on the title places, `down` of the way from the card's top, measured
        // while the frame tool shows the card's handle (the text tool shows none). Its top is
        // measured from the page's, so a notice closing above the page does not move it.
        const caretTop = async (down) => {
            const at = await b.evaluate(
                `(${inCard(down)})(true)&&(()=>{const p=(${inCard(down)})(false);return {x:p.x,y:p.y}})()`,
            );
            await click(hook('tool.text'));
            await b.clickAt(
                `(first)=>({x:${at.x},y:${at.y},within:document.querySelector(${jsHook('preview.frame')})})`,
            );
            let top = null;
            await b.wait(async () => {
                top = await b.evaluate(
                    `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,c=d.querySelector('[data-native-edit=caret]'),o=d.querySelector('svg.page');return c&&o?c.getBoundingClientRect().y-o.getBoundingClientRect().y:null})()`,
                );
                return top !== null;
            });
            return top;
        };
        await selectCard();
        await b.wait(
            async () =>
                (await b.evaluate(
                    `document.querySelector(${jsFieldControl('frame.vertical-align')}).value`,
                )) === 'center',
        );
        const centred = await caretTop(0.5);
        console.log(`PASS ${stage}`);

        stage = 'Vertical align: Bottom moves the title down, one Undo step';
        await selectCard();
        const placed = (await state()).cursor;
        await choose(fieldControl('frame.vertical-align'), 'bottom');
        await until(aligned.replace('vertical-align: center', 'vertical-align: bottom'));
        assert.equal((await state()).cursor, placed + 1, 'one history step');
        // Its title's line now stands near the card's foot, inside its 4mm inset.
        const lowered = await caretTop(0.82);
        assert(lowered > centred + 10, `the title moved down: ${centred} to ${lowered}`);
        await click(hook('edit.undo'));
        await until(aligned);
        console.log(`PASS ${stage}`);

        stage = "First baseline: the guide's Cap height to Ascent, one Undo step";
        assert(aligned.includes('stroke: rust, first-baseline: cap-height)'));
        await click(hook('tool.select'));
        await b.wait(async () => {
            await b.clickAt(
                `(first)=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.contentDocument.querySelector('[data-publishing-object="guide"] rect');if(!o)return null;if(first)o.scrollIntoView({block:'nearest'});const a=f.getBoundingClientRect(),r=o.getBoundingClientRect();return {x:a.x+r.x+r.width/2,y:a.y+r.y+r.height/2,within:f}}`,
            );
            await ready();
            return b.evaluate(
                `!!document.querySelector(${jsHookKey('properties.object', 'guide', ':not([hidden])')})`,
            );
        });
        await b.wait(
            async () =>
                (await b.evaluate(
                    `document.querySelector(${jsFieldControl('frame.first-baseline')}).value`,
                )) === 'cap-height',
        );
        const based = (await state()).cursor;
        await choose(fieldControl('frame.first-baseline'), 'ascent');
        // The option goes with the comma before it.
        await until(aligned.replace(', first-baseline: cap-height)', ')'));
        assert.equal((await state()).cursor, based + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(aligned);
        console.log(`PASS ${stage}`);

        stage = 'the auto-size frame: its Height read-only, typing grows it up from its foot';
        assert(aligned.includes('inset: 2mm, fill: sand, grow: up){'));
        // The foot frame's box on the page, as the page shows it now.
        const foot = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.contentDocument.querySelector('[data-publishing-object="foot"] rect');if(!o)return null;o.scrollIntoView({block:'nearest'});const a=f.getBoundingClientRect(),r=o.getBoundingClientRect();return {x:a.x+r.x+r.width/2,y:a.y+r.y+r.height/2,top:a.y+r.y,bottom:a.y+r.y+r.height}})()`,
            );
        await click(hook('tool.select'));
        await b.wait(async () => {
            const at = await foot();
            if (!at) return false;
            await b.click(at.x, at.y);
            await ready();
            return b.evaluate(
                `!!document.querySelector(${jsHookKey('properties.object', 'foot', ':not([hidden])')})`,
            );
        });
        stage = 'the auto-size frame selected: its Height shown but not written';
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsFieldControl('frame.height')}).disabled`),
        );
        stage = 'the auto-size frame: typing a second line raises its top, its foot stays';
        const footBefore = await foot();
        await click(hook('tool.text'));
        await b.click(footBefore.x, footBefore.y);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-native-edit=caret]')`,
            ),
        );
        // Written after the word the click lands on: a space before it and none after, so no
        // two spaces stand together.
        const more = ' and the frame takes a second line of text above its foot';
        stage = 'the auto-size frame: typing into it with the text tool';
        await b.type(more);
        try {
            // At least its bytes: a space typed beside another is written `\space{}`.
            await b.wait(async () => (await source()).length >= aligned.length + more.length);
            await ready();
        } catch (error) {
            const now = await source();
            let at = 0;
            while (now[at] === aligned[at]) at++;
            const said = await b.evaluate(
                `document.querySelector(${jsHook('properties.action-error')})?.textContent??''`,
            );
            throw Error(
                `${error.message}: said ${JSON.stringify(said)}; ${now.length - aligned.length} bytes more, from ${at}: ${JSON.stringify(now.slice(at - 20, at + 80))}`,
            );
        }
        stage = 'the auto-size frame: its box grows up once its text takes a second line';
        // The frame tool shows its handle (the text tool shows none).
        await click(hook('tool.select'));
        let after = null;
        await b.wait(async () => {
            after = await foot();
            return after !== null && after.top < footBefore.top - 5;
        });
        assert(Math.abs(after.bottom - footBefore.bottom) < 1, 'its foot stays where y puts it');
        // Undone a step at a time: typing may have written a space as `\space{}`.
        for (let i = 0; i < more.length && (await source()) !== aligned; i++) {
            await click(hook('edit.undo'));
            await ready();
        }
        await until(aligned);
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS shaped frames: the frame inspector sets Shape in one Undo step, the text keeps ' +
                'inside the ellipse, takes the whole box as a rectangle and runs on both sides of ' +
                'a notch, and a shaped frame in a turned group takes its Shape and typing; Vertical ' +
                "align moves a frame's text in one Undo step; an auto-size frame grows with its text",
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
