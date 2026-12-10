// Anchored objects in the running editor, through visible UI and real input only (LANGUAGE_12 §5).
// The Anchored objects example opens from the gallery; clicking Figure 1 on the page shows the
// Structure form with its Anchor (Above, Top and Bottom of column; the placements not yet built
// listed and disabled) and its Align. Apply Align: End writes `align: end` on the figure, one Undo
// step, and the painted figure moves to the column's end; Undo restores the exact source and its
// place. Apply Anchor: Top writes `anchor:top`, one Undo step, and the painted figure moves up to
// the column's top, above the heading; Undo restores it. The green post, a margin note anchored
// outside, stands in the right margin; Anchor: Inside margin moves it to the left one, one Undo
// step. On the second page, in two columns, Span: All columns on Figure 4 writes `span:all`, one
// Undo step, and centres it across both columns. A click just after the
// red can set in its line and Backspace remove its whole \group command, one Undo step. The can's
// group writes no size: widening its artwork's rectangle in Source widens it. Image in text writes
// `\image("resources/star.png")` at the Source caret, painted in its line. Enter typed
// before the heading moves every object down with its text. Every step checks the exact source
// bytes.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { clickExample, withEditorBrowser } from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const example = await fs.readFile('examples/anchored-objects.litryn', 'utf8');
const figure = '\\figure(can, align: center){';
assert(example.includes(figure));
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
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false'})()`,
                ),
            );
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                const said = await b.evaluate(
                    `document.querySelector('#semantic-error')?.textContent??''`,
                );
                throw Error(
                    `${error.message}: said ${JSON.stringify(said)}; expected ${JSON.stringify(expected)}, have ${JSON.stringify(await source())}`,
                );
            }
            await ready();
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
        // A select changed with the keyboard, as a person does: the arrows pass over disabled
        // options, so the steps count the enabled ones before it.
        const choose = async (selector, value) => {
            await b.reveal(selector);
            const index = await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.focus();return [...e.options].filter(o=>!o.disabled).findIndex(o=>o.value===${JSON.stringify(value)})})()`,
            );
            assert(index >= 0, `${selector} offers ${value}`);
            await b.key('Home');
            for (let i = 0; i < index; i++) await b.key('ArrowDown');
            await b.key('Tab');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
                ),
            );
        };
        // The painted figure's left and top edges as parts of its page, and a point inside it on screen.
        const painted = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),e=f.contentDocument.querySelector('[data-figure] path,[data-figure] rect');if(!e)return null;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=e.closest('svg.page').getBoundingClientRect();return{left:(r.left-s.left)/s.width,top:(r.top-s.top)/s.height,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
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
        await ready();

        stage = 'the Anchored objects example opens from the gallery';
        await click('details.app-menu:first-of-type summary');
        await click('[data-command=examples]');
        await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
        await clickExample(b, 'Anchored objects');
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'clicking Figure 1 shows its Anchor and Align';
        // The figure is measured again for each try: a click that lands while the page's paint
        // is still settling (it moved after it was measured) selects nothing (s184, Chrome).
        let centred;
        for (let attempt = 0; ; attempt++) {
            await b.wait(async () => !!(await painted()));
            centred = await painted();
            await b.click(centred.x, centred.y);
            try {
                await b.wait(
                    () => b.evaluate(`!document.querySelector('#semantic-figure-form').hidden`),
                    80,
                );
                break;
            } catch (error) {
                if (attempt === 3) throw error;
            }
        }
        assert.equal(await b.evaluate(`document.querySelector('#figure-anchor').value`), 'above');
        assert.equal(await b.evaluate(`document.querySelector('#figure-align').value`), 'center');
        assert.deepEqual(
            await b.evaluate(
                `[...document.querySelector('#figure-anchor').options].filter(o=>!o.disabled).map(o=>o.value)`,
            ),
            ['above', 'top', 'bottom', 'outside', 'inside'],
            'Only placed anchors are offered',
        );
        assert.equal(await source(), example, 'Selecting a figure changes nothing');
        console.log(`PASS ${stage}`);

        stage = 'Align: End moves the figure to the column end, one Undo step';
        const step = (await state()).cursor;
        await choose('#figure-align', 'end');
        await click('#figure-apply');
        const ended = example.replace(figure, '\\figure(can, align: end){');
        await until(ended);
        assert.equal((await state()).cursor, step + 1, 'one history step');
        try {
            await b.wait(async () => (await painted()).left > centred.left + 0.05);
        } catch (error) {
            throw Error(
                `${error.message}: the figure stands at ${JSON.stringify(await painted())}, was ${JSON.stringify(centred)}`,
            );
        }
        await click('[data-command=undo]');
        await until(example);
        await b.wait(async () => Math.abs((await painted()).left - centred.left) < 0.001);
        console.log(`PASS ${stage}`);

        stage = "Anchor: Top moves the figure to the column's top, one Undo step";
        // A5 with an 18 mm margin: the column's top is 18/210 of the page down.
        const columnTop = 18 / 210;
        assert(centred.top > columnTop + 0.05, 'Figure 1 starts below the heading');
        const again = await painted();
        await b.click(again.x, again.y);
        await b.wait(() => b.evaluate(`!document.querySelector('#semantic-figure-form').hidden`));
        assert.equal(await b.evaluate(`document.querySelector('#figure-anchor').value`), 'above');
        const anchored = (await state()).cursor;
        await choose('#figure-anchor', 'top');
        await click('#figure-apply');
        const topped = example.replace(figure, '\\figure(can,anchor:top, align: center){');
        await until(topped);
        assert.equal((await state()).cursor, anchored + 1, 'one history step');
        try {
            await b.wait(async () => Math.abs((await painted()).top - columnTop) < 0.003);
        } catch (error) {
            throw Error(
                `${error.message}: the figure stands at ${JSON.stringify(await painted())}, the column's top is ${columnTop}`,
            );
        }
        await click('[data-command=undo]');
        await until(example);
        await b.wait(async () => Math.abs((await painted()).top - centred.top) < 0.001);
        console.log(`PASS ${stage}`);

        stage = 'Anchor: Inside margin moves the green post to the left margin, one Undo step';
        // The post: the figure painted in its green. A5 with 18 mm margins, 148 mm wide.
        const post = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame');for(const e of f.contentDocument.querySelectorAll('[data-figure] path,[data-figure] ellipse,[data-figure] rect')){if(getComputedStyle(e).fill!=='rgb(40, 120, 70)')continue;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=e.closest('svg.page').getBoundingClientRect();return{left:(r.left-s.left)/s.width,right:(r.right-s.left)/s.width,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}}return null})()`,
            );
        await b.wait(async () => !!(await post()));
        const outsideNote = await post();
        assert(
            outsideNote.left > 130 / 148,
            `the post stands in the right margin: ${JSON.stringify(outsideNote)}`,
        );
        await b.click(outsideNote.x, outsideNote.y);
        await b.wait(
            async () =>
                (await b.evaluate(`!document.querySelector('#semantic-figure-form').hidden`)) &&
                (await b.evaluate(`document.querySelector('#figure-anchor').value`)) === 'outside',
        );
        const noted = (await state()).cursor;
        await choose('#figure-anchor', 'inside');
        await click('#figure-apply');
        const insideSource = example.replace(
            '\\figure(post, anchor: outside){',
            '\\figure(post, anchor: inside){',
        );
        assert.notEqual(insideSource, example);
        await until(insideSource);
        assert.equal((await state()).cursor, noted + 1, 'one history step');
        await b.wait(async () => (await post()).right < 18 / 148);
        await click('[data-command=undo]');
        await until(example);
        await b.wait(async () => (await post()).left > 130 / 148);
        console.log(`PASS ${stage}`);

        stage = 'Span: All columns sets Figure 4 across both columns, one Undo step';
        // Figure 4 is the figure on the second page, centred in its 53 mm column (A5, 18 mm
        // margins, a 6 mm gutter): its left edge 24 mm in; across both columns, 54 mm in.
        const chart = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),p=f.contentDocument.querySelectorAll('svg.page')[1];const e=p&&p.querySelector('[data-figure] path,[data-figure] rect');if(!e)return null;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=p.getBoundingClientRect();return{left:(r.left-s.left)/s.width,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
            );
        await b.wait(async () => !!(await chart()));
        const inColumn = await chart();
        assert(
            Math.abs(inColumn.left - 24.2 / 148) < 0.01,
            `Figure 4 stands centred in its column: ${JSON.stringify(inColumn)}`,
        );
        await b.click(inColumn.x, inColumn.y);
        await b.wait(
            async () =>
                (await b.evaluate(`!document.querySelector('#semantic-figure-form').hidden`)) &&
                (await b.evaluate(`document.querySelector('#figure-span').value`)) === '',
        );
        const spanned = (await state()).cursor;
        await choose('#figure-span', 'all');
        await click('#figure-apply');
        const allSource = example.replace(
            '\\figure(chart, align: center){',
            '\\figure(chart,span:all, align: center){',
        );
        assert.notEqual(allSource, example);
        await until(allSource);
        assert.equal((await state()).cursor, spanned + 1, 'one history step');
        await b.wait(async () => Math.abs((await chart()).left - 53.7 / 148) < 0.01);
        await click('[data-command=undo]');
        await until(example);
        await b.wait(async () => Math.abs((await chart()).left - inColumn.left) < 0.001);
        console.log(`PASS ${stage}`);

        stage = 'Backspace after an object in its line removes its whole command';
        const can = '\\group(alt: "Red can"){\\can} ';
        assert(example.includes(can));
        // The can: the smallest shape painted in its rust, scrolled into view (the steps before
        // left the second page in view). A click in its right half puts the caret after it, its
        // cell's nearer edge.
        const after = await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame'),o=f.getBoundingClientRect();let found=null,width=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){const c=getComputedStyle(e).fill;if(c!=='rgb(180, 80, 40)')continue;const r=e.getBoundingClientRect();if(r.width>0&&(!found||r.width<width)){found=e;width=r.width}}if(!found)return null;found.scrollIntoView({block:'center'});const best=found.getBoundingClientRect();return{x:o.x+best.right-best.width/4,y:o.y+best.top+best.height/2,width:best.width}})()`,
        );
        assert(after, 'the red can is painted');
        await b.click(after.x, after.y);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('#native-frame').contentWindow.litrynPreview?.selectionState()?.nativeSelection?.collapsed===true`,
            ),
        );
        const before = (await state()).cursor;
        await b.key('Backspace');
        await until(example.replace(can, ''));
        assert.equal((await state()).cursor, before + 1, 'one history step');
        await click('[data-command=undo]');
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'an artwork edited in Source resizes the group showing it at its natural size';
        // The can's group writes no size: it is its artwork's. Widening its rectangle from 3mm to
        // 6mm widens what the page paints in its rust by the can's width again (the can is the
        // narrowest such shape), with nothing edited in the paragraph.
        const rust = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame');let width=0,total=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){if(getComputedStyle(e).fill!=='rgb(180, 80, 40)')continue;const r=e.getBoundingClientRect();if(r.width>0){total+=r.width;if(!width||r.width<width)width=r.width}}return{width,total}})()`,
            );
        const narrow = await rust();
        assert(narrow.width > 0, 'the red can is painted');
        // Source takes focus with the caret, as a click in it does.
        const drawn = '\\artwork(can){\\rectangle(width: 3mm';
        assert(example.includes(drawn));
        await caretAtOffset(b, example.indexOf(drawn) + drawn.length - 3);
        await b.key('ArrowRight', ['Shift']);
        await b.type('6');
        const wider = example.replace(drawn, '\\artwork(can){\\rectangle(width: 6mm');
        await until(wider);
        await b.wait(async () => (await rust()).total > narrow.total + narrow.width / 2);
        await click('[data-command=undo]');
        await until(example);
        await b.wait(async () => Math.abs((await rust()).total - narrow.total) < 0.5);
        console.log(`PASS ${stage}`);

        stage = 'Image in text writes the named image at the Source caret, painted in its line';
        const images = () =>
            b.evaluate(
                `document.querySelector('#native-frame').contentDocument.querySelectorAll('svg.page svg[data-image], svg.page image').length`,
            );
        const shown = await images();
        const at = example.indexOf('to starboard') + 'to starboard'.length;
        await caretAtOffset(b, at);
        await click('details.app-menu:nth-of-type(2) summary');
        await click('[data-menu-command=inline-image]');
        await until(example.slice(0, at) + '\\image("resources/star.png")' + example.slice(at));
        await b.wait(async () => (await images()) > shown);
        await click('[data-command=undo]');
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'Artwork figure writes a figure showing the first artwork, painted, one Undo step';
        // Its picture is the use written directly, at the buoy's natural size; the page paints one
        // more figure.
        const figures = () =>
            b.evaluate(
                `new Set([...document.querySelector('#native-frame').contentDocument.querySelectorAll('[data-figure]')].map((e)=>e.getAttribute('data-figure'))).size`,
            );
        const counted = await figures();
        const end =
            example.indexOf('the deeper water runs along the wall.') +
            'the deeper water runs along the wall.'.length;
        await caretAtOffset(b, end);
        await b.evaluate(`window.prompt=()=>'fig-buoy'`);
        const history = (await state()).cursor;
        await click('[data-menu-command=artwork-figure]');
        await until(
            example.slice(0, end) +
                '\n\n\\figure(fig-buoy){\\buoy(alt: "")\n\\caption{Caption}}\n' +
                example.slice(end),
        );
        assert.equal((await state()).cursor, history + 1, 'one history step');
        await b.wait(async () => (await figures()) > counted);
        await click('[data-command=undo]');
        await until(example);
        await b.wait(async () => (await figures()) === counted);
        console.log(`PASS ${stage}`);

        stage = 'Backspace after an artwork use in its line removes the whole use';
        const cone = '\\cone(alt: "Green cone") ';
        assert(example.includes(cone));
        // The cone: the smallest shape painted in its green (the post is larger), scrolled into
        // view; a click in its right half puts the caret after it.
        const coneAfter = await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame'),o=f.getBoundingClientRect();let found=null,width=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){const c=getComputedStyle(e).fill;if(c!=='rgb(40, 120, 70)')continue;const r=e.getBoundingClientRect();if(r.width>0&&(!found||r.width<width)){found=e;width=r.width}}if(!found)return null;found.scrollIntoView({block:'center'});const best=found.getBoundingClientRect();return{x:o.x+best.right-best.width/4,y:o.y+best.top+best.height/2}})()`,
        );
        assert(coneAfter, 'the green cone is painted');
        await b.click(coneAfter.x, coneAfter.y);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('#native-frame').contentWindow.litrynPreview?.selectionState()?.nativeSelection?.collapsed===true`,
            ),
        );
        const coneStep = (await state()).cursor;
        await b.key('Backspace');
        await until(example.replace(cone, ''));
        assert.equal((await state()).cursor, coneStep + 1, 'one history step');
        await click('[data-command=undo]');
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'Insert artwork in text writes the first artwork at the Source caret, painted';
        const sand = () =>
            b.evaluate(
                `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('svg.page path,svg.page rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length`,
            );
        const sanded = await sand();
        const word = example.indexOf('starboard');
        await caretAtOffset(b, word);
        const inserted = (await state()).cursor;
        await click('[data-menu-command=inline-artwork]');
        await until(example.slice(0, word) + '\\buoy{}' + example.slice(word));
        assert.equal((await state()).cursor, inserted + 1, 'one history step');
        await b.wait(async () => (await sand()) > sanded);
        await click('[data-command=undo]');
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'a paragraph break before the objects moves them down';
        const top = (await painted()).top;
        // A point on the first paragraph's first line, in the page's own inches (A5, an 18 mm
        // margin): a gesture input, not authority.
        const heading = await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame'),s=f.contentDocument.querySelectorAll('svg.page')[0],m=s.getScreenCTM(),o=f.getBoundingClientRect();s.scrollIntoView({block:'start'});const n=s.getScreenCTM();return{x:o.x+n.a*1.2+n.c*1.2+n.e,y:o.y+n.b*1.2+n.d*1.2+n.f}})()`,
        );
        await b.click(heading.x, heading.y);
        // From the heading's line, down into the paragraph under it.
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('#native-frame').contentWindow.litrynPreview?.selectionState()?.nativeSelection?.collapsed===true`,
            ),
        );
        await b.key('ArrowDown');
        await b.key('Home');
        await b.key('Enter');
        try {
            await b.wait(async () => (await source()) !== example);
        } catch (error) {
            const caret = await b.evaluate(
                `JSON.stringify(document.querySelector('#native-frame').contentWindow.litrynPreview?.selectionState())`,
            );
            throw Error(`${error.message}: Enter wrote nothing; the caret is ${caret}`);
        }
        await ready();
        await b.wait(async () => (await painted()).top > top + 0.001);
        await click('[data-command=undo]');
        await until(example);
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS anchored objects: the figure form offers Anchor and Align, Align writes source in one ' +
                'Undo step and moves the figure, and objects follow their text',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
