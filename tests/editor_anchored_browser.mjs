// Anchored objects in the running editor, through visible UI and real input only (LANGUAGE §5). The
// Anchored objects example opens from the gallery; clicking Figure 1 on the page shows the
// Structure form with its Anchor (Above, Top and Bottom of column; the placements not yet built
// listed and disabled) and its Align. Apply Align: End writes `align: end` on the figure, one Undo
// step, and the painted figure moves to the column's end; Undo restores the exact source and its
// place. Apply Anchor: Top writes `anchor: top`, one Undo step, and the painted figure moves up to
// the column's top, above the heading; Undo restores it. The green post, a margin note anchored
// outside, stands in the right margin; Anchor: Inside margin moves it to the left one, one Undo
// step. The amber flag, a margin note written after text of its paragraph, stands beside the line
// holding it: words typed before it carry it down a line, and a click just after it and Backspace
// remove its whole command, one Undo step. On the second page, in two columns, Span: All columns on
// Figure 4 writes `span: all`, one Undo step, and centres it across both columns, and Its column
// takes it out again; the press's own move of the page's caret, held until the keyboard is in that
// list, leaves it there. A click just after the red can set in its line and Backspace remove its
// whole \group command, the spaces round it staying, one Undo step. The can's group writes no size: widening its artwork's
// rectangle in Source widens it. Insert Image writes `\image("resources/star.png")` at the Source
// caret, painted in its line; chosen there, Properties gives it a height, a width in the height's
// place, alternative text and Decorative image, each one Undo step. Enter just before the green
// cone, an artwork's use in its line, splits its paragraph there, one Undo step. Enter typed before
// the heading moves every object down with its text. The amber cone's input, renamed in Source,
// repaints it. With Select, the can a group draws on the quay's last line moves by its x and its
// corner writes the group's box with `fit: stretch`; the star a group fits into its box is sized by
// its corner, its fit kept; the post, an artwork's use, moves by its y and its corner writes its
// one width.
// Every step checks the exact source bytes.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    chooseValue,
    clickExample,
    pdfCheck,
    problemsListed,
    queriesQuiet,
    withEditorBrowser,
    chooseImageFile,
} from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
import { fieldControl, hook, jsHook, jsRefusal, jsWhy } from './editor_hooks.mjs';
import { pdfText } from './pdf_streams.mjs';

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
const example = await fs.readFile('examples/anchored-objects.litryn', 'utf8');
const figure = '\\figure(can){';
assert(example.includes(figure));
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        // Ready: the current publication shown, and its page placed for input (a page with
        // transformed frames takes a click only once the parent has given it its frames' map from
        // the publication graph; before that a click is refused, EDITOR_APP).
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&p.inputReady?.(p.publication)!==false&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                ),
            );
        // A page past the viewport keeps its last paint until the session is quiet (PUBLISHING
        // "Pending pages"), so a count over every page is taken once no page is pending.
        const settled = async (count) => {
            await queriesQuiet(b);
            return count();
        };
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                const said = await b.evaluate(
                    `document.querySelector(${jsHook('structure.error')})?.textContent??''`,
                );
                throw Error(
                    `${error.message}: said ${JSON.stringify(said)}; expected ${JSON.stringify(expected)}, have ${JSON.stringify(await source())}`,
                );
            }
            await ready();
        };
        const click = async (selector) => {
            await b.reveal(selector);
            const control = `document.querySelector(${JSON.stringify(selector)})`;
            await b
                .wait(() =>
                    b.evaluate(
                        `(()=>{const e=${control};return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                    ),
                )
                .catch(async (error) => {
                    const why = await b.evaluate(`${control}?${jsWhy(control)}:'absent'`);
                    throw Error(`${error.message}: ${selector} ${JSON.stringify(why)}`);
                });
            await b.clickElement(selector);
        };
        // A select changed with the keyboard, as a person does: the arrows pass over disabled
        // options, so the steps count the enabled ones before it.
        const choose = (selector, value) => chooseValue(b, selector, value);
        // A click in the page placed a collapsed native caret (diagnosed when it did not).
        // An object in its line chosen by a click: its handle holds the focus.
        const chosenInLine = () =>
            b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.activeElement?.closest('[data-publishing-in-text]')`,
                ),
            );
        // The page's caret, collapsed, standing at `x` in the window: Escape on an object in its
        // line gives it back just after the object.
        const caretBeside = async (x) => {
            await caretPlaced();
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),c=f.contentDocument.querySelector('[data-native-edit=caret]');if(!c)return false;const r=c.getBoundingClientRect();return Math.abs(f.getBoundingClientRect().x+r.x+r.width/2-${x})<3})()`,
                ),
            );
        };
        const caretPlaced = async () => {
            try {
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.selectionState()?.nativeSelection?.collapsed===true`,
                    ),
                );
            } catch (error) {
                console.error(
                    JSON.stringify({
                        caretDiagnosis: await b.evaluate(
                            `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,p=w.litrynPreview,s=await(await fetch('state')).json();return{notice:document.querySelector(${jsHook('status.notice')}).textContent,refusal:${jsRefusal},inputReady:p?.inputReady?.(p.publication),active:document.activeElement?.id||document.activeElement?.tagName,frameActive:w.document.activeElement?.tagName,busy:document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy'),preview:s.preview,revision:s.revision,artifact:s.artifact?.publication,identity:p&&{active:p.isActive(),revision:p.identity.revision,publication:p.identity.publication},selection:p?.selectionState()??null}})()`,
                        ),
                    }),
                );
                throw error;
            }
        };
        // The painted figure's left and top edges as parts of its page, and a point inside it on screen.
        const painted = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),e=f.contentDocument.querySelector('[data-figure] path,[data-figure] rect');if(!e)return null;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=e.closest('svg.page').getBoundingClientRect();return{left:(r.left-s.left)/s.width,top:(r.top-s.top)/s.height,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
            );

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

        stage = 'the Anchored objects example opens from the gallery';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Anchored objects');
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'clicking Figure 1 shows its Anchor and Align';
        // A visible figure may still belong to the previous publication. Finish
        // pending pages and their queries before measuring, then check the
        // scroll has settled. Send one click using the final coordinates.
        const figurePoint = async (read) => {
            await queriesQuiet(b);
            await ready();
            let point = null;
            await b.wait(async () => {
                const was = point;
                point = await read();
                return !!was && !!point && was.x === point.x && was.y === point.y;
            });
            return point;
        };
        const centred = await figurePoint(painted);
        await b.click(centred.x, centred.y);
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('structure.figure-form')}).hidden`),
        );
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('figure.anchor')}).value`),
            'above',
        );
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('figure.align')}).value`),
            '',
            'a figure that writes none has the default',
        );
        assert.deepEqual(
            await b.evaluate(
                `[...document.querySelector(${jsHook('figure.anchor')}).options].filter(o=>!o.disabled).map(o=>o.value)`,
            ),
            ['above', 'top', 'bottom', 'outside', 'inside'],
            'Only placed anchors are offered',
        );
        assert.equal(await source(), example, 'Selecting a figure changes nothing');
        console.log(`PASS ${stage}`);

        stage = 'Align: End moves the figure to the column end, one Undo step';
        const step = (await state()).cursor;
        await choose(hook('figure.align'), 'end');
        await click(hook('figure.apply'));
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
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => Math.abs((await painted()).left - centred.left) < 0.001);
        console.log(`PASS ${stage}`);

        stage = "Ctrl+R gives the chosen figure the column's end, one Undo step";
        const upright = await figurePoint(painted);
        await b.click(upright.x, upright.y);
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('structure.figure-form')}).hidden`),
        );
        const pressed = (await state()).cursor;
        await b.key('r', ['Control']);
        await until(ended);
        assert.equal((await state()).cursor, pressed + 1, 'one history step');
        await b.wait(async () => (await painted()).left > centred.left + 0.05);
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => Math.abs((await painted()).left - centred.left) < 0.001);
        console.log(`PASS ${stage}`);

        stage = "Anchor: Top moves the figure to the column's top, one Undo step";
        // A5 with a 15 mm margin at the top: the column's top is 15/210 of the page down.
        const columnTop = 15 / 210;
        assert(centred.top > columnTop + 0.05, 'Figure 1 starts below the heading');
        const again = await figurePoint(painted);
        await b.click(again.x, again.y);
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('structure.figure-form')}).hidden`),
        );
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('figure.anchor')}).value`),
            'above',
        );
        const anchored = (await state()).cursor;
        await choose(hook('figure.anchor'), 'top');
        await click(hook('figure.apply'));
        const topped = example.replace(figure, '\\figure(can, anchor: top){');
        await until(topped);
        assert.equal((await state()).cursor, anchored + 1, 'one history step');
        try {
            await b.wait(async () => Math.abs((await painted()).top - columnTop) < 0.003);
        } catch (error) {
            throw Error(
                `${error.message}: the figure stands at ${JSON.stringify(await painted())}, the column's top is ${columnTop}`,
            );
        }
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => Math.abs((await painted()).top - centred.top) < 0.001);
        console.log(`PASS ${stage}`);

        stage = 'Anchor: Inside margin moves the green post to the left margin, one Undo step';
        // The post: the figure painted in its green. A5 with 18 mm margins, 148 mm wide.
        const post = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')});for(const e of f.contentDocument.querySelectorAll('[data-figure] path,[data-figure] ellipse,[data-figure] rect')){if(getComputedStyle(e).fill!=='rgb(40, 120, 70)')continue;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=e.closest('svg.page').getBoundingClientRect();return{left:(r.left-s.left)/s.width,right:(r.right-s.left)/s.width,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}}return null})()`,
            );
        const outsideNote = await figurePoint(post);
        assert(
            outsideNote.left > 130 / 148,
            `the post stands in the right margin: ${JSON.stringify(outsideNote)}`,
        );
        await b.click(outsideNote.x, outsideNote.y);
        await b.wait(
            async () =>
                (await b.evaluate(
                    `!document.querySelector(${jsHook('structure.figure-form')}).hidden`,
                )) &&
                (await b.evaluate(`document.querySelector(${jsHook('figure.anchor')}).value`)) ===
                    'outside',
        );
        const noted = (await state()).cursor;
        await choose(hook('figure.anchor'), 'inside');
        await click(hook('figure.apply'));
        const insideSource = example.replace(
            '\\figure(post, anchor: outside){',
            '\\figure(post, anchor: inside){',
        );
        assert.notEqual(insideSource, example);
        await until(insideSource);
        assert.equal((await state()).cursor, noted + 1, 'one history step');
        await b.wait(async () => (await post()).right < 18 / 148);
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => (await post()).left > 130 / 148);
        console.log(`PASS ${stage}`);

        stage = 'a margin note opening a list item: Anchor: Inside margin moves it, one Undo step';
        // The pier light, `\\figure(pier, anchor: outside)` on lines of its own first in the
        // pilot's first step (LANGUAGE "Where blocks stand"), painted in its blue on page 2.
        const pier = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')});for(const e of f.contentDocument.querySelectorAll('[data-figure] path,[data-figure] rect')){if(getComputedStyle(e).fill!=='rgb(30, 90, 160)')continue;e.scrollIntoView({block:'center'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=e.closest('svg.page').getBoundingClientRect();return{left:(r.left-s.left)/s.width,right:(r.right-s.left)/s.width,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}}return null})()`,
            );
        const lightNote = await figurePoint(pier);
        assert(
            lightNote.left > 130 / 148,
            `the light stands in the right margin: ${JSON.stringify(lightNote)}`,
        );
        await b.click(lightNote.x, lightNote.y);
        await b.wait(
            async () =>
                (await b.evaluate(
                    `!document.querySelector(${jsHook('structure.figure-form')}).hidden`,
                )) &&
                (await b.evaluate(`document.querySelector(${jsHook('figure.anchor')}).value`)) ===
                    'outside' &&
                // The light's form, not the post's still shown from the stage before.
                (await b.evaluate(`document.querySelector(${jsHook('figure.alt')}).value`)) ===
                    'The pier light',
        );
        const lit = (await state()).cursor;
        await choose(hook('figure.anchor'), 'inside');
        await click(hook('figure.apply'));
        const insideLight = example.replace(
            '\\figure(pier, anchor: outside){',
            '\\figure(pier, anchor: inside){',
        );
        assert.notEqual(insideLight, example);
        await until(insideLight);
        assert.equal((await state()).cursor, lit + 1, 'one history step');
        await b.wait(async () => (await pier()).right < 18 / 148);
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => (await pier()).left > 130 / 148);
        console.log(`PASS ${stage}`);

        stage = 'a margin note written in its line stands beside that line and follows its text';
        // The amber flag, `\\flag(anchor: outside, …)` written after "a smaller mark",
        // stands in the right margin with its line. Words typed in Source before it carry it to a
        // later line, still in the right margin; Undo restores its place.
        const flag = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')});for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){if(getComputedStyle(e).fill!=='rgb(220, 160, 30)')continue;const r=e.getBoundingClientRect(),s=e.closest('svg.page').getBoundingClientRect();return{left:(r.left-s.left)/s.width,right:(r.right-s.left)/s.width,top:(r.top-s.top)/s.height}}return null})()`,
            );
        await b.wait(async () => !!(await flag()));
        const inLine = await flag();
        assert(
            inLine.left > 130 / 148,
            `the flag stands in the right margin: ${JSON.stringify(inLine)}`,
        );
        const marked = 'Further in, a smaller mark';
        assert(example.includes(marked));
        const words =
            'Past the old crane, the boat sheds and the long row of moorings by the wall. ';
        await caretAtOffset(b, example.indexOf(marked));
        await b.type(words);
        await until(example.replace(marked, words + marked));
        await b.wait(async () => (await flag()).top > inLine.top + 10 / 595);
        assert((await flag()).left > 130 / 148, 'still in the right margin');
        // Undo as often as Source recorded the typing.
        for (let i = 0; i < words.length && (await source()) !== example; ++i) {
            const was = await source();
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) !== was);
        }
        await until(example);
        await b.wait(async () => Math.abs((await flag()).top - inLine.top) < 0.001);
        console.log(`PASS ${stage}`);

        stage =
            'a click just after a margin note in its line and Backspace remove its whole command';
        // The flag's cell in its line is empty: its zero-advance glyph and the space after it are
        // painted at one place on the flag's line. A click in the left of that space puts the
        // caret just after the flag, and Backspace removes the whole `\\flag(…)`, one
        // Undo step.
        const note = '\\flag(anchor: outside, alt: "The small mark")';
        assert(example.includes(note));
        const point = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,svgs=[...w.document.querySelectorAll('svg.page')];let flag=null;for(const e of w.document.querySelectorAll('svg.page path,svg.page rect')){if(getComputedStyle(e).fill==='rgb(220, 160, 30)'){flag=e;break}}if(!flag)return null;const svg=flag.ownerSVGElement,page=svgs.indexOf(svg),r=flag.getBoundingClientRect(),corner=svg.createSVGPoint();corner.x=r.left;corner.y=r.top;const inv=svg.getScreenCTM().inverse(),t0=corner.matrixTransform(inv);corner.y=r.bottom;const box={y:t0.y,height:corner.matrixTransform(inv).y-t0.y},top=box.y,gs=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===page);for(let i=0;i+1<gs.length;++i){const a=gs[i],c=gs[i+1];if(a.ink||Math.abs(a.matrix[4]-c.matrix[4])>1e-6||Math.abs(a.matrix[5]-c.matrix[5])>1e-6||a.matrix[5]<top||a.matrix[5]>top+box.height*2)continue;const next=gs[i+2],x=a.matrix[4]+(next?Math.min(next.matrix[4]-a.matrix[4],0.02):0.02)/4,p=svg.createSVGPoint();p.x=x;p.y=a.matrix[5]-0.03;svg.scrollIntoView({block:'center'});const sc=p.matrixTransform(svg.getScreenCTM()),q=f.getBoundingClientRect();return{x:q.x+sc.x,y:q.y+sc.y}}return null})()`,
        );
        assert(point, 'the flag and its empty cell are painted on its line');
        await b.click(point.x, point.y);
        await caretPlaced();
        const beforeNote = (await state()).cursor;
        await b.key('Backspace');
        await until(example.replace(note, ''));
        assert.equal((await state()).cursor, beforeNote + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'Span: All columns sets Figure 4 across both columns, one Undo step';
        // Figure 4 is the figure on the second page, centred in its 53 mm column (A5, 18 mm
        // margins, a 6 mm gutter): its left edge 24 mm in; across both columns, 54 mm in.
        const chart = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),p=f.contentDocument.querySelectorAll('svg.page')[1];const e=p&&p.querySelector('[data-figure] path,[data-figure] rect');if(!e)return null;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=p.getBoundingClientRect();return{left:(r.left-s.left)/s.width,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
            );
        await b.wait(async () => !!(await chart()));
        const inColumn = await chart();
        assert(
            Math.abs(inColumn.left - 24.2 / 148) < 0.01,
            `Figure 4 stands centred in its column: ${JSON.stringify(inColumn)}`,
        );
        // A press on a figure selects it and asks the worker for its place on the page, to move the
        // page's caret there. That answer is held until the person is in the form's list, as a
        // slow worker's is: it moves the caret and leaves the keyboard in the list.
        await b.evaluate(
            `(()=>{const original=window.fetch;window.placeHeld=null;window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='reveal'&&!JSON.parse(args[1].body).visual){window.fetch=original;await new Promise((done)=>{window.placeHeld=done;});}return response;};})()`,
        );
        await b.click(inColumn.x, inColumn.y);
        await b.wait(() => b.evaluate('!!window.placeHeld'));
        // The form shows Figure 4 itself (its id, chart), not the figure the caret stood in
        // before the click, whose form a choice made now would leave behind.
        await b.wait(
            async () =>
                (await b.evaluate(
                    `!document.querySelector(${jsHook('structure.figure-form')}).hidden`,
                )) &&
                (await b.evaluate(`document.querySelector(${jsHook('structure.label')}).value`)) ===
                    'chart' &&
                (await b.evaluate(`document.querySelector(${jsHook('figure.span')}).value`)) === '',
        );
        const spanned = (await state()).cursor;
        await b.reveal(hook('figure.span'));
        await b.evaluate(`document.querySelector(${jsHook('figure.span')}).focus()`);
        await b.evaluate('window.placeHeld()');
        await queriesQuiet(b);
        assert.equal(
            await b.evaluate('document.activeElement?.dataset.test'),
            'figure.span',
            'the list keeps the keyboard once the page has its caret',
        );
        await choose(hook('figure.span'), 'all');
        await click(hook('figure.apply'));
        const allSource = example.replace('\\figure(chart){', '\\figure(chart, span: all){');
        assert.notEqual(allSource, example);
        await until(allSource);
        assert.equal((await state()).cursor, spanned + 1, 'one history step');
        await b.wait(async () => Math.abs((await chart()).left - 53.7 / 148) < 0.01);
        await choose(hook('figure.span'), '');
        await click(hook('figure.apply'));
        await until(example);
        await click(hook('edit.undo'));
        await until(allSource);
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => Math.abs((await chart()).left - inColumn.left) < 0.001);
        console.log(`PASS ${stage}`);

        stage = 'Backspace after an object in its line removes its whole command';
        const can = '\\group(alt: "Red can"){\\can} ';
        assert(example.includes(can));
        // The can: the smallest shape painted in its rust, not through a group's opacity (the
        // faded can's), the first in page order of the cans drawn alike (the text's own, before
        // the table's), in the middle of the view, so that the caret beside it needs no scrolling. A
        // click on it chooses it; Escape gives the caret back after it.
        const after = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.getBoundingClientRect();let found=null,width=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){const c=getComputedStyle(e).fill;if(c!=='rgb(180, 80, 40)')continue;let faded=false;for(let n=e;n&&n.tagName!=='svg';n=n.parentElement)faded||=Number(getComputedStyle(n).opacity)<1||Number(n.getAttribute('opacity')??1)<1;if(faded)continue;const r=e.getBoundingClientRect();if(r.width>0&&(!found||r.width<width-0.5)){found=e;width=r.width}}if(!found)return null;found.scrollIntoView({block:'center',inline:'center'});const best=found.getBoundingClientRect();return{left:o.x+best.left,right:o.x+best.right,x:o.x+best.left+best.width/2,y:o.y+best.top+best.height/2,width:best.width}})()`,
        );
        assert(after, 'the red can is painted');
        await b.click(after.x, after.y);
        await chosenInLine();
        await b.key('Escape');
        await caretBeside(after.right);
        const before = (await state()).cursor;
        await b.key('Backspace');
        await until(example.replace(can, '\\space()'));
        assert.equal((await state()).cursor, before + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'an artwork edited in Source resizes the group showing it at its natural size';
        // The can's group writes no size: it is its artwork's. Widening its rectangle from 3mm to
        // 6mm widens what the page paints in its rust by the can's width again (the can is the
        // narrowest such shape), with nothing edited in the paragraph.
        const rust = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')});let width=0,total=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){if(getComputedStyle(e).fill!=='rgb(180, 80, 40)')continue;const r=e.getBoundingClientRect();if(r.width>0){total+=r.width;if(!width||r.width<width)width=r.width}}return{width,total}})()`,
            );
        const narrow = await settled(rust);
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
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => Math.abs((await rust()).total - narrow.total) < 0.5);
        console.log(`PASS ${stage}`);

        stage = 'Insert Image writes the chosen file at the Source caret, painted in its line';
        const images = () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page svg[data-image], svg.page image').length`,
            );
        const shown = await settled(images);
        const at = example.indexOf('to starboard') + 'to starboard'.length;
        /** The example with the image written there, given `options`. */
        const imaged = (options = '') =>
            `${example.slice(0, at)}\\image("resources/star.png"${options})${example.slice(at)}`;
        await caretAtOffset(b, at);
        await chooseImageFile(
            b,
            () => click(hook('menu.inline-image')),
            path.resolve('examples/resources/star.png'),
        );
        await until(imaged());
        await b.wait(async () => (await images()) > shown);
        console.log(`PASS ${stage}`);

        stage = 'Properties gives the image one length and its text, each one Undo step';
        // At its natural size it is the widest picture on the page, 148 mm across.
        const widest = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')});let e=null,w=0;for(const each of f.contentDocument.querySelectorAll('svg.page svg[data-image], svg.page image')){const r=each.getBoundingClientRect();if(r.width>w){e=each;w=r.width}}if(!e)return null;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=e.closest('svg.page').getBoundingClientRect();return{inches:r.width/s.width*148/25.4,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}})()`,
            );
        const star = await figurePoint(widest);
        await b.click(star.x, star.y);
        await chosenInLine();
        const field = async (control, typed) => {
            await b.reveal(control);
            await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(control)});e.focus();e.select()})()`,
            );
            await b.type(typed);
            await b.key('Enter');
        };
        const wide = (inches) =>
            b.wait(async () => Math.abs((await widest())?.inches - inches) < 0.02);
        const unsized = (await state()).cursor;
        const written = [
            imaged(),
            imaged(', height: 1in'),
            imaged(', width: 2in'),
            imaged(', width: 50%'),
            imaged(', width: 40%'),
            imaged(', width: 2in'),
            imaged(', width: 2in, alt: "A \\"pole\\" star"'),
            imaged(', width: 2in, alt: ""'),
        ];
        await field(fieldControl('in-text.height'), '1in');
        await until(written[1]);
        await wide(1);
        await field(fieldControl('in-text.width'), '2in');
        await until(written[2]);
        await wide(2);
        // A share of its column, 112 mm wide; a bare number typed over a share is one.
        await field(fieldControl('in-text.width'), '50%');
        await until(written[3]);
        await wide(56 / 25.4);
        await field(fieldControl('in-text.width'), '40');
        await until(written[4]);
        await wide(44.8 / 25.4);
        await field(fieldControl('in-text.width'), '2in');
        await until(written[5]);
        await wide(2);
        await field(fieldControl('in-text.alt'), 'A "pole" star');
        await until(written[6]);
        await click(hook('in-text.decorative'));
        await until(written[7]);
        assert.equal((await state()).cursor, unsized + 7, 'each one history step');
        for (const was of [...written.slice(0, -1).reverse(), example]) {
            await click(hook('edit.undo'));
            await until(was);
        }
        console.log(`PASS ${stage}`);

        stage = 'Artwork figure writes a figure showing the first artwork, painted, one Undo step';
        // Its picture is the use written directly, at the buoy's natural size; the page paints one
        // more figure.
        const figures = () =>
            b.evaluate(
                `new Set([...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-figure]')].map((e)=>e.getAttribute('data-figure'))).size`,
            );
        const counted = await settled(figures);
        const end =
            example.indexOf('the deeper water runs along the wall.') +
            'the deeper water runs along the wall.'.length;
        await caretAtOffset(b, end);
        const history = (await state()).cursor;
        await click(hook('menu.artwork-figure'));
        await until(
            example.slice(0, end) +
                '\n\n\\figure{\n  \\buoy(alt: "")\n  \\caption{Caption}\n}' +
                example.slice(end),
        );
        assert.equal((await state()).cursor, history + 1, 'one history step');
        await b.wait(async () => (await figures()) > counted);
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => (await figures()) === counted);
        console.log(`PASS ${stage}`);

        stage = 'Backspace after an artwork use in its line removes the whole use';
        const cone = '\\cone(alt: "Green cone") ';
        assert(example.includes(cone));
        // The cone: the smallest shape painted in its green (the post is larger), the first in page
        // order of the cones drawn alike, scrolled into view; a click on it chooses it and Escape
        // puts the caret after it.
        const coneAfter = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.getBoundingClientRect();let found=null,width=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){const c=getComputedStyle(e).fill;if(c!=='rgb(40, 120, 70)')continue;const r=e.getBoundingClientRect();if(r.width>0&&(!found||r.width<width-0.5)){found=e;width=r.width}}if(!found)return null;found.scrollIntoView({block:'center',inline:'center'});const best=found.getBoundingClientRect();return{left:o.x+best.left,right:o.x+best.right,x:o.x+best.left+best.width/2,y:o.y+best.top+best.height/2}})()`,
        );
        assert(coneAfter, 'the green cone is painted');
        await b.click(coneAfter.x, coneAfter.y);
        await chosenInLine();
        await b.key('Escape');
        await caretBeside(coneAfter.right);
        const coneStep = (await state()).cursor;
        await b.key('Backspace');
        await until(example.replace(cone, '\\space()'));
        assert.equal((await state()).cursor, coneStep + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'Enter just before an artwork use in its line splits its paragraph there';
        // The cone chosen, Escape and Left put the caret before it; Enter there is the text's
        // before it, the space before the cone staying where it is written, ending the paragraph
        // before (EDITING "Enter").
        const coneBefore = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.getBoundingClientRect();let found=null,width=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){const c=getComputedStyle(e).fill;if(c!=='rgb(40, 120, 70)')continue;const r=e.getBoundingClientRect();if(r.width>0&&(!found||r.width<width-0.5)){found=e;width=r.width}}if(!found)return null;found.scrollIntoView({block:'center',inline:'center'});const best=found.getBoundingClientRect();return{left:o.x+best.left,right:o.x+best.right,x:o.x+best.left+best.width/2,y:o.y+best.top+best.height/2}})()`,
        );
        assert(coneBefore, 'the green cone is painted');
        await b.click(coneBefore.x, coneBefore.y);
        await chosenInLine();
        await b.key('Escape');
        await caretBeside(coneBefore.right);
        await b.key('ArrowLeft');
        await caretBeside(coneBefore.left);
        const split = (await state()).cursor;
        await b.key('Enter');
        await until(example.replace('cone ' + cone, 'cone \n\n' + cone));
        assert.equal((await state()).cursor, split + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'Insert artwork in text writes the first artwork at the Source caret, painted';
        const sand = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path,svg.page rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length`,
            );
        const sanded = await settled(sand);
        const word = example.indexOf('starboard');
        await caretAtOffset(b, word);
        const inserted = (await state()).cursor;
        await click(hook('menu.inline-artwork'));
        await until(example.slice(0, word) + '\\buoy()' + example.slice(word));
        assert.equal((await state()).cursor, inserted + 1, 'one history step');
        await b.wait(async () => (await sand()) > sanded);
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage =
            'Insert shape in text writes a drawn shape at the Source caret, painted in its line';
        // The example's perch is the one ink shape in text; the inserted square is black.
        const black = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path,svg.page rect')].filter((e)=>getComputedStyle(e).fill==='rgb(0, 0, 0)').length`,
            );
        const blacked = await settled(black);
        const port = example.indexOf('to port');
        await caretAtOffset(b, port);
        const shaped = (await state()).cursor;
        await click(hook('menu.inline-shape'));
        await until(
            example.slice(0, port) +
                '\\rectangle(width: 3mm, height: 3mm, fill: black)' +
                example.slice(port),
        );
        assert.equal((await state()).cursor, shaped + 1, 'one history step');
        await b.wait(async () => (await black()) > blacked);
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = "objects stand in a heading's line, a note's and a table header row's";
        // The second page's heading ends with a cone, its table's header row holds a can and its
        // footnote one of each (LANGUAGE §5); a shape inserted in the heading's text paints
        // there too, one Undo step.
        const second = (fill) =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')[1].querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill===${JSON.stringify(fill)}).length`,
            );
        await b.wait(
            async () =>
                (await second('rgb(40, 120, 70)')) >= 2 && (await second('rgb(180, 80, 40)')) >= 2,
        );
        const headed = await settled(() => second('rgb(0, 0, 0)'));
        const inHeading = example.indexOf('The outer harbour') + 'The outer'.length;
        await caretAtOffset(b, inHeading);
        const headingStep = (await state()).cursor;
        await click(hook('menu.inline-shape'));
        await until(
            example.slice(0, inHeading) +
                '\\rectangle(width: 3mm, height: 3mm, fill: black)' +
                example.slice(inHeading),
        );
        assert.equal((await state()).cursor, headingStep + 1, 'one history step');
        await b.wait(async () => (await second('rgb(0, 0, 0)')) > headed);
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = "an artwork's text frame in text is set where its use stands";
        // The pilot's tag, `\\tag` in the second page's last paragraph, holds a text frame,
        // `{… Page \\page-number}`: its copy is set in that line on the page it lands on, so one
        // letter typed into the frame's text adds one glyph to the second page.
        const pageGlyphs = (page) =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter((g)=>g.page===${page}).length})()`,
            );
        const label = '{Page \\page-number}';
        assert(example.includes(label) && example.includes("pilot's\ntag \\tag is set"));
        await b.wait(async () => (await pageGlyphs(1)) > 0);
        await queriesQuiet(b);
        const firstPage = await pageGlyphs(0);
        const secondPage = await pageGlyphs(1);
        await caretAtOffset(b, example.indexOf(label) + '{Page'.length);
        await b.type('r');
        await until(example.replace(label, '{Pager \\page-number}'));
        await queriesQuiet(b);
        await b.wait(async () => (await pageGlyphs(1)) === secondPage + 1);
        assert.equal(await pageGlyphs(0), firstPage, 'the first page keeps its glyphs');
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => (await pageGlyphs(1)) === secondPage);
        console.log(`PASS ${stage}`);

        stage = 'a y nudge moves an object in text and leaves its line where it was';
        // The perch, `\\rectangle(width: 1.5mm, height: 5mm, y: 1mm, fill: ink)`, sinks 1mm below
        // its place; `y: 10mm` sinks it 9mm more: one ink shape moves down, the beacon and every
        // rust shape where they were (page-relative tops, in CSS pixels).
        const nudge = 'height: 5mm, y: 1mm,';
        assert(example.includes(nudge));
        const tops = (fill) =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')[0],t=p.getBoundingClientRect().top;return[...p.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill===${JSON.stringify(fill)}).map((e)=>e.getBoundingClientRect().top-t)})()`,
            );
        const inkBefore = await tops('rgb(32, 40, 52)');
        const rustBefore = await tops('rgb(180, 80, 40)');
        await caretAtOffset(b, example.indexOf(nudge) + 'height: 5mm, y: 1'.length);
        await b.type('0');
        await until(example.replace(nudge, 'height: 5mm, y: 10mm,'));
        await b.wait(async () => {
            const now = await tops('rgb(32, 40, 52)');
            const moved = now.filter((top, i) => Math.abs(top - inkBefore[i]) > 0.5);
            return now.length === inkBefore.length && moved.length === 1;
        });
        const inkAfter = await tops('rgb(32, 40, 52)');
        const sunk = inkAfter.findIndex((top, i) => Math.abs(top - inkBefore[i]) > 0.5);
        assert(inkAfter[sunk] > inkBefore[sunk], 'the nudged perch is painted lower');
        assert.deepEqual(await tops('rgb(180, 80, 40)'), rustBefore, 'every other line stays');
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = "a figure's x nudge moves its caption's lines with its picture";
        // The leading light's figure, its caption above its star: `x: 6mm` moves every glyph of
        // its caption right alike and no other glyph.
        const light = '\\figure(light)';
        assert(example.includes(light));
        // Each glyph's left on the first page, in inches, from the preview's glyph records.
        const glyphLefts = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter((g)=>g.page===0).map((g)=>g.matrix[4])})()`,
            );
        // Typing may take several history steps: undo until the example is back.
        const undoTo = async (expected) => {
            for (let i = 0; i < 20 && (await source()) !== expected; i++) {
                const before = (await state()).cursor;
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).cursor !== before);
            }
            await until(expected);
        };
        const glyphsBefore = await glyphLefts();
        await caretAtOffset(b, example.indexOf(light) + light.length - 1);
        await b.type(', x: 6mm');
        await until(example.replace(light, '\\figure(light, x: 6mm)'));
        let shifts = [];
        await b.wait(async () => {
            const now = await glyphLefts();
            shifts = now
                .map((left, i) => left - glyphsBefore[i])
                .filter((shift) => Math.abs(shift) > 0.001);
            return now.length === glyphsBefore.length && shifts.length >= 20;
        });
        assert(
            shifts.every((shift) => Math.abs(shift - 6 / 25.4) < 1e-6),
            `the caption's glyphs move right alike: ${shifts}`,
        );
        await undoTo(example);
        console.log(`PASS ${stage}`);

        stage = "a table's x nudge moves its rows' text";
        // The tide table, `\\table(anchor: above, …)`: `x: -4mm, ` moves every glyph of its cells
        // left alike and no other glyph.
        const tide = '\\table(anchor: above';
        assert(example.includes(tide));
        const tableBefore = await glyphLefts();
        await caretAtOffset(b, example.indexOf(tide) + '\\table('.length);
        await b.type('x: -4mm, ');
        await until(example.replace(tide, '\\table(x: -4mm, anchor: above'));
        let tableShifts = [];
        await b.wait(async () => {
            const now = await glyphLefts();
            tableShifts = now
                .map((left, i) => left - tableBefore[i])
                .filter((shift) => Math.abs(shift) > 0.001);
            return now.length === tableBefore.length && tableShifts.length >= 15;
        });
        assert(
            tableShifts.every((shift) => Math.abs(shift + 4 / 25.4) < 1e-6),
            `the table's glyphs move left alike: ${tableShifts}`,
        );
        await undoTo(example);
        console.log(`PASS ${stage}`);

        stage = "a use's input given in text paints it as its artwork's input does";
        // The second page's amber cone, `\\cone(tone: amber, …)` (LANGUAGE §3): its input
        // renamed rust, one amber shape fewer and one rust more there; Undo restores both.
        const toned = 'tone: amber';
        assert.equal(example.split(toned).length, 2, 'one amber cone');
        const amberBefore = await second('rgb(220, 160, 30)');
        const rustSecond = await second('rgb(180, 80, 40)');
        assert(amberBefore >= 1, 'the amber cone is painted');
        await caretAtOffset(b, example.indexOf(toned) + toned.length);
        for (let i = 0; i < 'amber'.length; i++) await b.key('Backspace');
        await b.type('rust');
        await until(example.replace(toned, 'tone: rust'));
        await b.wait(
            async () =>
                (await second('rgb(220, 160, 30)')) === amberBefore - 1 &&
                (await second('rgb(180, 80, 40)')) === rustSecond + 1,
        );
        await undoTo(example);
        await b.wait(async () => (await second('rgb(220, 160, 30)')) === amberBefore);
        console.log(`PASS ${stage}`);

        stage = 'an object style named by a use in text is checked at its name';
        // The cone given `style: plate`, a name no style has: a problem at the name, in the
        // problem list, the cone standing as its bytes; Undo restores the publication.
        const alt = '\\cone(alt: "Green cone"';
        assert(example.includes(alt));
        await caretAtOffset(b, example.indexOf(alt) + alt.length);
        await b.type(', style: plate');
        await until(example.replace(alt, alt + ', style: plate'));
        await problemsListed(
            b,
            (said) => said.length === 1 && said[0].includes('No style has this name'),
        ).catch(async (error) => {
            const { revision, preview, problems } = await state();
            const app = await b.evaluate(
                `document.querySelector(${jsHook('problems.diagnostics')})?.textContent`,
            );
            throw Error(
                `${error.message}: ${JSON.stringify({ revision, preview, problems, app })}`,
            );
        });
        await undoTo(example);
        console.log(`PASS ${stage}`);

        stage = 'a paragraph break before the objects moves them down';
        const top = (await painted()).top;
        // A point on the first paragraph's first line, in the page's own inches (A5, an 18 mm
        // margin): a gesture input, not authority.
        const heading = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[0],m=s.getScreenCTM(),o=f.getBoundingClientRect();s.scrollIntoView({block:'start'});const n=s.getScreenCTM();return{x:o.x+n.a*1.2+n.c*1.2+n.e,y:o.y+n.b*1.2+n.d*1.2+n.f}})()`,
        );
        await b.click(heading.x, heading.y);
        // From the heading's line, down into the paragraph under it.
        await caretPlaced();
        await b.key('ArrowDown');
        await b.key('Home');
        await b.key('Enter');
        try {
            await b.wait(async () => (await source()) !== example);
        } catch (error) {
            const caret = await b.evaluate(
                `JSON.stringify(document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.selectionState())`,
            );
            throw Error(`${error.message}: Enter wrote nothing; the caret is ${caret}`);
        }
        await ready();
        await b.wait(async () => (await painted()).top > top + 0.001);
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);

        stage = 'Select moves free objects in text and sizes them by their options';
        // The quay's last line holds a group drawing its can as it is, a group fitting the
        // star into its box, and the post, an artwork's use: each free, each sized by Select.
        const freeCan = '\\group(anchor: free, x: 50mm, y: -2mm){\\can}';
        const freeStar =
            '\\group(anchor: free, x: 56mm, y: -3mm, width: 6mm, height: 6mm, fit: contain){\\image("resources/star.png")}';
        const freePost = '\\post(anchor: free, x: 50mm, y: 6mm)';
        assert(
            example.includes(freeCan + freeStar + freePost),
            'the quay holds three free objects',
        );
        await click(hook('view.workspace-design'));
        await click(hook('tool.select'));
        // Each free object's handle, by its key, with its box's centre (its grips, smaller on a
        // small box, stand clear of it) and its bottom right grip's centre on screen, shown on the
        // chosen object alone; the grip only where Select sizes it. The three
        // stand by one line: the first, scrolled to the middle of the window across and down,
        // shows them all; its paint is, where its page is far from the view and the canvas draws
        // no handle there. A reading that scrolls reports nothing, and the next one measures the
        // view it scrolled to. Only a handle a point there reaches counts, so each drag begins
        // where it shows.
        const handles = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument,o=f.getBoundingClientRect(),hit=(e,k)=>{if(!e)return null;const r=e.getBoundingClientRect(),x=r.x+r.width*k,y=r.y+r.height*k;return e.contains(d.elementFromPoint(x,y))?{x:o.x+x,y:o.y+y}:null};const all=[...d.querySelectorAll('[data-publishing-free^="quay "]')];const w=f.contentWindow,first=all[0]??d.querySelector('g[data-free][data-object^="quay "]');if(first){const r=first.getBoundingClientRect(),dx=r.x+r.width/2-w.innerWidth/2,dy=r.y+r.height/2-w.innerHeight/2;if(Math.abs(dx)>w.innerWidth/4||Math.abs(dy)>w.innerHeight/4){w.scrollBy(dx,dy);return{}}}return Object.fromEntries(all.map((h)=>[h.dataset.publishingFree,{box:hit(h.querySelector('rect'),0.5),corner:hit(h.querySelector('[data-publishing-resize]'),0.5),sized:!!h.querySelector('[data-publishing-resize]')}]).filter(([,e])=>e.box))})()`,
            );
        let held = {};
        await b
            .wait(async () => Object.keys((held = await handles())).length === 3)
            .catch(async (error) => {
                // What each handle's centre reaches, and the frame's view, when one is out of reach.
                const facts = await b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=f.contentDocument,n=(e)=>e?e.tagName+(e.getAttribute('data-publishing-free')?'['+e.getAttribute('data-publishing-free')+']':''):null;return JSON.stringify({view:[w.innerWidth,w.innerHeight,w.scrollX,w.scrollY],handles:[...d.querySelectorAll('[data-publishing-free]')].map((h)=>{const r=h.querySelector('rect')?.getBoundingClientRect();return r?{key:h.dataset.publishingFree,rect:[r.x,r.y,r.width,r.height].map(Math.round),hit:n(d.elementFromPoint(r.x+r.width/2,r.y+r.height/2)),over:n(d.elementFromPoint(r.x+r.width/2,r.y+r.height/2)?.closest('[data-publishing-free]'))}:{key:h.dataset.publishingFree}})})})()`,
                );
                throw Error(`${error.message}: the quay's handles ${facts}`);
            });
        const inch = await b.evaluate(
            `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')[2].getScreenCTM().a`,
        );
        const [canKey, starKey, postKey] = Object.keys(held).sort(
            (a, c) => Number(a.split(' ')[1]) - Number(c.split(' ')[1]),
        );
        for (const key of [canKey, starKey, postKey])
            assert(held[key].sized, `${key}: a group and a use are sized by their options`);
        // Where a handle's box or corner is reached, once a reading reaches it; a corner is shown
        // once a click on its box chooses the object.
        const reach = async (key, part) => {
            if (part === 'corner' && !(held = await handles())[key]?.corner) {
                const box = await reach(key, 'box');
                await b.click(box.x, box.y);
            }
            await b.wait(async () => !!(held = await handles())[key]?.[part]);
            return held[key][part];
        };
        const dragBy = async (from, dx, dy) => {
            await queriesQuiet(b);
            await b.dragBy(from, dx * inch, dy * inch);
        };
        // The can moves left a quarter inch, clear of the star: its x alone changes, one step.
        await dragBy(await reach(canKey, 'box'), -0.25, 0);
        await b.wait(async () => !(await source()).includes(freeCan));
        await ready();
        const movedCan = /\\group\(anchor: free, x: ([^,]+), y: -2mm\)\{\\can\}/.exec(
            await source(),
        );
        assert(movedCan && movedCan[1] !== '50mm', 'the can moves by its x');
        // Its corner, dragged out, writes the group's box and fits the can to it.
        const placedCan = movedCan[0];
        await dragBy(await reach(canKey, 'corner'), 0.125, 0.0625);
        await b.wait(async () => !(await source()).includes(placedCan));
        await ready();
        assert.match(
            await source(),
            /\\group\(anchor: free, x: [^,]+, y: -2mm, width: [^,]+, height: [^,]+, fit: stretch\)\{\\can\}/,
            'the can is sized, stretched to its box',
        );
        // The star's corner, dragged out, writes its width and height and keeps its fit.
        await dragBy(await reach(starKey, 'corner'), 0.125, 0.125);
        await b.wait(async () => !(await source()).includes(freeStar));
        await ready();
        assert.match(
            await source(),
            /\\group\(anchor: free, x: 56mm, y: -3mm, width: (?!6mm)[^,]+, height: (?!6mm)[^,]+, fit: contain\)\{\\image/,
            'the star is sized, its fit kept',
        );
        // The post moves down: its y alone.
        await dragBy(await reach(postKey, 'box'), 0, 0.125);
        await b.wait(async () => !(await source()).includes(freePost));
        await ready();
        const movedPost = /\\post\(anchor: free, x: 50mm, y: (?!6mm)[^)]+\)/.exec(await source());
        assert(movedPost, 'the post moves by its y');
        // Its corner writes its one length, its height following.
        await dragBy(await reach(postKey, 'corner'), 0.0625, 0.0625);
        await b.wait(async () => !(await source()).includes(movedPost[0]));
        await ready();
        assert.match(await source(), /\\post\(anchor: free, x: 50mm, y: [^,]+, width: [^,)]+\)/);
        await undoTo(example);
        console.log(`PASS ${stage}`);

        stage = 'a free object moved into another paragraph anchors there';
        // The can, dragged up out of the quay's last paragraph into an earlier one: its call goes
        // to the start of the line nearest its new top left, its x and y written from there, the
        // star and the post left where they are, one Undo step.
        const cursorBefore = (await state()).cursor;
        await dragBy(await reach(canKey, 'box'), 0, -0.75);
        await b.wait(async () => !(await source()).includes(freeCan));
        await ready();
        const reanchored = await source();
        const canCall = /\\group\(anchor: free, x: [^,]+, y: [^)]+\)\{\\can\}/.exec(reanchored);
        assert(canCall, 'the can is written free');
        assert(
            reanchored.includes(`\n\n${freeStar}${freePost}The harbourmaster`),
            `its line keeps the star and the post: ${reanchored.slice(reanchored.indexOf('\\paginate(quay'))}`,
        );
        assert(
            canCall.index < reanchored.indexOf(freeStar),
            'the can stands in an earlier paragraph',
        );
        assert.equal((await state()).cursor, cursorBefore + 1, 'one step');
        await undoTo(example);
        console.log(`PASS ${stage}`);

        stage = 'Select carries an object in its line to another place in its text';
        // The green cone, the channel story's second object, stands in its line: dragged right
        // along that line, the drop caret shows where it lands, and the release moves its call
        // there as written, the space it leaves doubled going with it, one Undo step.
        const greenCone = '\\cone(alt: "Green cone")';
        assert(example.includes(`cone ${greenCone} to starboard`), 'the cone stands in its line');
        // The harbour's launch writes a green cone the same way.
        const times = (text, part) => text.split(part).length - 1;
        const standing = times(example, `cone ${greenCone} to`);
        // The canvas draws handles over the pages near the view alone: the cone's paint is brought
        // into view first, as a person scrolls to it.
        const inTextHandle = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),d=f.contentDocument;d.querySelector('g[data-object="story 1"]')?.scrollIntoView({block:'center'});const h=d.querySelector('[data-publishing-in-text="story 1"] rect');if(!h)return null;h.scrollIntoView({block:'center'});const o=f.getBoundingClientRect(),r=h.getBoundingClientRect(),x=r.x+r.width/2,y=r.y+r.height/2;return h.parentElement.contains(d.elementFromPoint(x,y))?{x:o.x+x,y:o.y+y}:null})()`,
            );
        let coneAt = null;
        await queriesQuiet(b);
        await b.wait(async () => !!(coneAt = await inTextHandle()));
        const along = { x: coneAt.x + 0.75 * inch, y: coneAt.y };
        // The cone's own paint, on screen: it follows the pointer all through the drag.
        const conePaint = () =>
            b.evaluate(
                `(()=>{const r=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('g[data-object="story 1"]').getBoundingClientRect();return {x:r.x,y:r.y}})()`,
            );
        const coneWas = await conePaint();
        await b.hold(coneAt);
        await b.holdMove({ x: coneAt.x + 0.25 * inch, y: coneAt.y });
        await b.holdMove(along);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-native-edit=drop]')`,
            ),
        );
        const coneHeld = await conePaint();
        assert(
            Math.abs(coneHeld.x - coneWas.x - (along.x - coneAt.x)) < 1 &&
                Math.abs(coneHeld.y - coneWas.y - (along.y - coneAt.y)) < 1,
            `the cone's paint follows the pointer: ${JSON.stringify({ coneWas, coneHeld, coneAt, along })}`,
        );
        await b.release(along);
        await b
            .wait(async () => times(await source(), `cone ${greenCone} to`) === standing - 1)
            .catch(async (error) => {
                // What the editor said and showed when the drop moved nothing.
                const shown = await b.evaluate(
                    `(()=>{const t=(h)=>document.querySelector('[data-test="'+h+'"]');const d=document.querySelector(${jsHook('preview.frame')}).contentDocument;return{notice:t('status.notice')?.textContent??null,caret:!!d.querySelector('[data-native-edit=drop]'),handles:[...d.querySelectorAll('[data-publishing-in-text]')].map((e)=>e.dataset.publishingInText)}})()`,
                );
                const steps = await state();
                throw Error(
                    `${error.message}: ${JSON.stringify({ shown, cursor: steps.cursor, steps: steps.steps, along, coneAt })}`,
                );
            });
        await ready();
        const carried = await source();
        assert.equal(
            times(carried, greenCone),
            times(example, greenCone),
            'the cone is written once',
        );
        assert.equal(carried.length, example.length - 1, 'its call moved whole, one space gone');
        assert(carried.includes('cone to starboard'), 'its old place keeps one space');
        assert.equal(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-native-edit=drop]')`,
            ),
            null,
            'the drop caret goes with the release',
        );
        await undoTo(example);
        console.log(`PASS ${stage}`);

        stage = 'Undo and Redo of an object select it and show it';
        // The can moved; with the star chosen in Layers and the view scrolled to the first page,
        // Ctrl+Z puts the can back, chooses it and scrolls to it, and Ctrl+Y does the same with
        // the move made again. By the object's source, never where it was painted. The last
        // stage's Undo chose its cone and scrolled to it first: the can is reached after that.
        await queriesQuiet(b);
        const canAt = await reach(canKey, 'box');
        await dragBy(canAt, -0.25, 0);
        await b
            .wait(async () => !(await source()).includes(freeCan))
            .catch(async (error) => {
                const notice = await b.evaluate(
                    `document.querySelector(${jsHook('status.notice')})?.textContent??''`,
                );
                const { cursor, steps } = await state();
                throw Error(
                    `${error.message}: ${JSON.stringify({ notice, cursor, steps, canAt, now: (await handles())[canKey] })}`,
                );
            });
        await ready();
        const canMoved = await source();
        await click(hook('left.layers'));
        // The page of the object chosen is the page selected: the one Layers names and lists.
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('layers.page')}).textContent==='page 3'`),
        );
        const rowOf = (key) =>
            `${hook('layers.in-text-select')}[data-object=${JSON.stringify(key)}]`;
        const chosen = (key) =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(rowOf(key))})?.getAttribute('aria-pressed')==='true'`,
            );
        // The can's handle wholly inside the page view, less its scroll bars.
        const canShown = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,h=f.contentDocument.querySelector('[data-publishing-free=${JSON.stringify(canKey)}] rect');if(!h)return false;const r=h.getBoundingClientRect(),v=w.document.documentElement;return r.top>=0&&r.left>=0&&r.bottom<=v.clientHeight&&r.right<=v.clientWidth})()`,
            );
        const awayFromCan = async () => {
            await click(rowOf(starKey));
            await b.wait(() => chosen(starKey));
            // No part of the can in view (a view showing any of it stays where it is): the top,
            // or, where the window is tall enough to show part of it there, just past it.
            await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow;w.scrollTo(0,0);const r=f.contentDocument.querySelector('[data-publishing-free=${JSON.stringify(canKey)}] rect')?.getBoundingClientRect();if(r&&r.bottom>0&&r.top<w.document.documentElement.clientHeight)w.scrollBy(0,r.bottom+1)})()`,
            );
            await b.wait(async () => !(await canShown()));
        };
        for (const [keyName, expected] of [
            ['z', example],
            ['y', canMoved],
        ]) {
            await awayFromCan();
            await b.key(keyName, ['Control']);
            await until(expected);
            await b
                .wait(async () => (await chosen(canKey)) && (await canShown()))
                .catch(async (error) => {
                    const facts = {
                        chosen: await chosen(canKey),
                        shown: await canShown(),
                        // The page view's order of acts and scrolls, where it stands, and the can.
                        view: await b.evaluate(
                            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,h=f.contentDocument.querySelector('[data-publishing-free=${JSON.stringify(canKey)}] rect');return {state:w.litrynView?.state(),y:w.scrollY,height:w.innerHeight,can:h?.getBoundingClientRect().top??null}})()`,
                        ),
                    };
                    throw Error(`${error.message}: Ctrl+${keyName} ${JSON.stringify(facts)}`);
                });
        }
        await undoTo(example);
        console.log(`PASS ${stage}`);

        stage = 'the exported PDF tags an object in its line with alt as a Figure';
        // The PDF proof of the source now, read with its object streams expanded and then removed
        // from the browser's own download folder, so the next export may write the same name.
        const exportPdf = async () => {
            await click(hook('export.open'));
            await click(hook('export.preflight'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.result')}).textContent.includes("All text is placed")`,
                ),
            );
            await click(hook('export.pdf-proof'));
            const whole = pdfCheck(b.downloadDir);
            let pdf = null;
            await b.wait(async () => !!(pdf = await whole()));
            await click(hook('export.close'));
            await fs.rm(pdf.at);
            return pdfText(pdf.bytes);
        };
        // "Red can", "Green cone", "Star", "Beacon" in their lines and "The small mark" in a
        // margin beside its line, each its own Figure with its /Alt in UTF-16BE.
        const utf16 = (text) =>
            `<FEFF${[...text].map((c) => c.charCodeAt(0).toString(16).toUpperCase().padStart(4, '0')).join('')}>`;
        const altFigures = (pdf, alt) =>
            pdf.match(new RegExp(`/S /Figure /P \\d+ 0 R /Alt ${utf16(alt)}`, 'g'))?.length ?? 0;
        const tagged = await exportPdf();
        for (const alt of ['Red can', 'Green cone', 'Star', 'Beacon', 'The small mark']) {
            assert(altFigures(tagged, alt) > 0, `the Figure of ${alt}`);
        }
        // Its description is the source's: edited, the next PDF says it.
        const redCan = 'alt: "Red can"';
        assert(example.includes(redCan));
        await caretAtOffset(b, example.indexOf(redCan) + 'alt: "'.length);
        await b.type('Port ');
        await until(example.replace(redCan, 'alt: "Port Red can"'));
        const edited = await exportPdf();
        // The footnote's can keeps its own "Red can".
        assert(altFigures(tagged, 'Red can') === 2, 'two red cans');
        assert(
            altFigures(edited, 'Port Red can') === 1 && altFigures(edited, 'Red can') === 1,
            'the edited /Alt',
        );
        await undoTo(example);
        console.log(`PASS ${stage}`);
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
