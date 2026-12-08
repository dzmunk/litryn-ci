// Anchored objects in the running editor, through visible UI and real input only (LANGUAGE §5).
// The Anchored objects example opens from the gallery; clicking Figure 1 on the page shows the
// Structure form with its Anchor (Above, Top and Bottom of column; the placements not yet built
// listed and disabled) and its Align. Apply Align: End writes `align: end` on the figure, one Undo
// step, and the painted figure moves to the column's end; Undo restores the exact source and its
// place. Apply Anchor: Top writes `anchor:top`, one Undo step, and the painted figure moves up to
// the column's top, above the heading; Undo restores it. The green post, a margin note anchored
// outside, stands in the right margin; Anchor: Inside margin moves it to the left one, one Undo
// step. The amber flag, a margin note written after text of its paragraph, stands beside the line
// holding it: words typed before it carry it down a line, and a click just after it and Backspace
// remove its whole command, one Undo step. On the second page, in two columns,
// Span: All columns on Figure 4 writes `span:all`, one Undo step, and centres it across both
// columns. A click just after the
// red can set in its line and Backspace remove its whole \group command, one Undo step. The can's
// group writes no size: widening its artwork's rectangle in Source widens it. Image in text writes
// `\image("resources/star.png")` at the Source caret, painted in its line. Enter just before the
// green cone, an artwork's use in its line, splits its paragraph there, one Undo step. Enter typed
// before the heading moves every object down with its text. The amber cone's input, renamed in
// Source, repaints it. Every step checks the exact source bytes.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { clickExample, withEditorBrowser } from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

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
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.inputReady?.(p.publication)!==false&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                ),
            );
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
                    // A disabled control says why on its title.
                    const why = await b.evaluate(`${control}?.title ?? 'absent'`);
                    throw Error(`${error.message}: ${selector} ${JSON.stringify(why)}`);
                });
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
        // A click in the page placed a collapsed native caret (diagnosed when it did not).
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
                            `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,p=w.litrynPreview,s=await(await fetch('state')).json();return{notice:document.querySelector(${jsHook('status.notice')}).textContent,refusal:document.querySelector(${jsHook('canvas.error')})?.textContent,inputReady:p?.inputReady?.(p.publication),active:document.activeElement?.id||document.activeElement?.tagName,frameActive:w.document.activeElement?.tagName,busy:document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy'),preview:s.preview,revision:s.revision,artifact:s.artifact?.publication,identity:p&&{active:p.isActive(),revision:p.identity.revision,publication:p.identity.publication},selection:p?.selectionState()??null}})()`,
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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'clicking Figure 1 shows its Anchor and Align';
        // The figure is measured again for each try: a click that lands while the page's paint
        // is still settling (it moved after it was measured) selects nothing (Chrome).
        let centred;
        for (let attempt = 0; ; attempt++) {
            await b.wait(async () => !!(await painted()));
            centred = await painted();
            await b.click(centred.x, centred.y);
            try {
                await b.wait(
                    () =>
                        b.evaluate(
                            `!document.querySelector(${jsHook('structure.figure-form')}).hidden`,
                        ),
                    80,
                );
                break;
            } catch (error) {
                if (attempt === 3) throw error;
            }
        }
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('figure.anchor')}).value`),
            'above',
        );
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('figure.align')}).value`),
            'center',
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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'Align: End moves the figure to the column end, one Undo step';
        const step = (await state()).cursor;
        await choose(hook('figure.align'), 'end');
        await click(hook('figure.apply'));
        const ended = example.replace(figure, '\\figure(can,align:end){');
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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = "Anchor: Top moves the figure to the column's top, one Undo step";
        // A5 with an 18 mm margin: the column's top is 18/210 of the page down.
        const columnTop = 18 / 210;
        assert(centred.top > columnTop + 0.05, 'Figure 1 starts below the heading');
        const again = await painted();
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
        const topped = example.replace(figure, '\\figure(can,anchor:top){');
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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'Anchor: Inside margin moves the green post to the left margin, one Undo step';
        // The post: the figure painted in its green. A5 with 18 mm margins, 148 mm wide.
        const post = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')});for(const e of f.contentDocument.querySelectorAll('[data-figure] path,[data-figure] ellipse,[data-figure] rect')){if(getComputedStyle(e).fill!=='rgb(40, 120, 70)')continue;e.scrollIntoView({block:'nearest'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=e.closest('svg.page').getBoundingClientRect();return{left:(r.left-s.left)/s.width,right:(r.right-s.left)/s.width,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}}return null})()`,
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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'a margin note opening a list item: Anchor: Inside margin moves it, one Undo step';
        // The pier light, `\\figure(pier, anchor: outside)` on lines of its own first in the
        // pilot's first step (LANGUAGE "Where blocks stand"), painted in its blue on page 2.
        const pier = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')});for(const e of f.contentDocument.querySelectorAll('[data-figure] path,[data-figure] rect')){if(getComputedStyle(e).fill!=='rgb(30, 90, 160)')continue;e.scrollIntoView({block:'center'});const o=f.getBoundingClientRect(),r=e.getBoundingClientRect(),s=e.closest('svg.page').getBoundingClientRect();return{left:(r.left-s.left)/s.width,right:(r.right-s.left)/s.width,x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2}}return null})()`,
            );
        // Scrolled to the middle of the view and still there, so the click lands on it.
        let lightNote = null;
        await b.wait(async () => {
            const was = lightNote;
            lightNote = await pier();
            return !!was && !!lightNote && was.x === lightNote.x && was.y === lightNote.y;
        });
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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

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
        await b.click(inColumn.x, inColumn.y);
        await b.wait(
            async () =>
                (await b.evaluate(
                    `!document.querySelector(${jsHook('structure.figure-form')}).hidden`,
                )) &&
                (await b.evaluate(`document.querySelector(${jsHook('figure.span')}).value`)) === '',
        );
        const spanned = (await state()).cursor;
        await choose(hook('figure.span'), 'all');
        await click(hook('figure.apply'));
        const allSource = example.replace('\\figure(chart){', '\\figure(chart,span:all){');
        assert.notEqual(allSource, example);
        await until(allSource);
        assert.equal((await state()).cursor, spanned + 1, 'one history step');
        await b.wait(async () => Math.abs((await chart()).left - 53.7 / 148) < 0.01);
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => Math.abs((await chart()).left - inColumn.left) < 0.001);
        console.log(`PASS ${stage}`);
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'Backspace after an object in its line removes its whole command';
        const can = '\\group(alt: "Red can"){\\can} ';
        assert(example.includes(can));
        // The can: the smallest shape painted in its rust, scrolled into view (the steps before
        // left the second page in view). A click in its right half puts the caret after it, its
        // cell's nearer edge.
        const after = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.getBoundingClientRect();let found=null,width=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){const c=getComputedStyle(e).fill;if(c!=='rgb(180, 80, 40)')continue;const r=e.getBoundingClientRect();if(r.width>0&&(!found||r.width<width)){found=e;width=r.width}}if(!found)return null;found.scrollIntoView({block:'center'});const best=found.getBoundingClientRect();return{x:o.x+best.right-best.width/4,y:o.y+best.top+best.height/2,width:best.width}})()`,
        );
        assert(after, 'the red can is painted');
        await b.click(after.x, after.y);
        await caretPlaced();
        const before = (await state()).cursor;
        await b.key('Backspace');
        await until(example.replace(can, ''));
        assert.equal((await state()).cursor, before + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'an artwork edited in Source resizes the group showing it at its natural size';
        // The can's group writes no size: it is its artwork's. Widening its rectangle from 3mm to
        // 6mm widens what the page paints in its rust by the can's width again (the can is the
        // narrowest such shape), with nothing edited in the paragraph.
        const rust = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')});let width=0,total=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){if(getComputedStyle(e).fill!=='rgb(180, 80, 40)')continue;const r=e.getBoundingClientRect();if(r.width>0){total+=r.width;if(!width||r.width<width)width=r.width}}return{width,total}})()`,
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
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => Math.abs((await rust()).total - narrow.total) < 0.5);
        console.log(`PASS ${stage}`);
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'Image in text writes the named image at the Source caret, painted in its line';
        const images = () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page svg[data-image], svg.page image').length`,
            );
        const shown = await images();
        const at = example.indexOf('to starboard') + 'to starboard'.length;
        await caretAtOffset(b, at);
        await click(hook('menu.edit'));
        await click(hook('menu.inline-image'));
        await until(example.slice(0, at) + '\\image("resources/star.png")' + example.slice(at));
        await b.wait(async () => (await images()) > shown);
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'Artwork figure writes a figure showing the first artwork, painted, one Undo step';
        // Its picture is the use written directly, at the buoy's natural size; the page paints one
        // more figure.
        const figures = () =>
            b.evaluate(
                `new Set([...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-figure]')].map((e)=>e.getAttribute('data-figure'))).size`,
            );
        const counted = await figures();
        const end =
            example.indexOf('the deeper water runs along the wall.') +
            'the deeper water runs along the wall.'.length;
        await caretAtOffset(b, end);
        await b.evaluate(`window.prompt=()=>'fig-buoy'`);
        const history = (await state()).cursor;
        await click(hook('menu.artwork-figure'));
        await until(
            example.slice(0, end) +
                '\n\n\\figure(fig-buoy){\\buoy(alt: "")\n\\caption{Caption}}\n' +
                example.slice(end),
        );
        assert.equal((await state()).cursor, history + 1, 'one history step');
        await b.wait(async () => (await figures()) > counted);
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => (await figures()) === counted);
        console.log(`PASS ${stage}`);
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'Backspace after an artwork use in its line removes the whole use';
        const cone = '\\cone(alt: "Green cone") ';
        assert(example.includes(cone));
        // The cone: the smallest shape painted in its green (the post is larger), scrolled into
        // view; a click in its right half puts the caret after it.
        const coneAfter = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.getBoundingClientRect();let found=null,width=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){const c=getComputedStyle(e).fill;if(c!=='rgb(40, 120, 70)')continue;const r=e.getBoundingClientRect();if(r.width>0&&(!found||r.width<width)){found=e;width=r.width}}if(!found)return null;found.scrollIntoView({block:'center'});const best=found.getBoundingClientRect();return{x:o.x+best.right-best.width/4,y:o.y+best.top+best.height/2}})()`,
        );
        assert(coneAfter, 'the green cone is painted');
        await b.click(coneAfter.x, coneAfter.y);
        await caretPlaced();
        const coneStep = (await state()).cursor;
        await b.key('Backspace');
        await until(example.replace(cone, ''));
        assert.equal((await state()).cursor, coneStep + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'Enter just before an artwork use in its line splits its paragraph there';
        // A click in the cone's left quarter puts the caret before it; Enter there is the text's
        // before it, the space before the cone absorbed into the break.
        const coneBefore = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=f.getBoundingClientRect();let found=null,width=0;for(const e of f.contentDocument.querySelectorAll('svg.page path,svg.page rect')){const c=getComputedStyle(e).fill;if(c!=='rgb(40, 120, 70)')continue;const r=e.getBoundingClientRect();if(r.width>0&&(!found||r.width<width)){found=e;width=r.width}}if(!found)return null;found.scrollIntoView({block:'center'});const best=found.getBoundingClientRect();return{x:o.x+best.left+best.width/4,y:o.y+best.top+best.height/2}})()`,
        );
        assert(coneBefore, 'the green cone is painted');
        await b.click(coneBefore.x, coneBefore.y);
        await caretPlaced();
        const split = (await state()).cursor;
        await b.key('Enter');
        await until(example.replace('cone ' + cone, 'cone\n\n' + cone));
        assert.equal((await state()).cursor, split + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'Insert artwork in text writes the first artwork at the Source caret, painted';
        const sand = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path,svg.page rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length`,
            );
        const sanded = await sand();
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + 'pre-insert' + ' ' + d);
        }
        const word = example.indexOf('starboard');
        await caretAtOffset(b, word);
        const inserted = (await state()).cursor;
        await click(hook('menu.inline-artwork'));
        await until(example.slice(0, word) + '\\buoy{}' + example.slice(word));
        assert.equal((await state()).cursor, inserted + 1, 'one history step');
        await b.wait(async () => (await sand()) > sanded);
        await click(hook('edit.undo'));
        await until(example);
        console.log(`PASS ${stage}`);
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage =
            'Insert shape in text writes a drawn shape at the Source caret, painted in its line';
        // The example's perch is the one ink shape in text; the inserted square is black.
        const black = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page path,svg.page rect')].filter((e)=>getComputedStyle(e).fill==='rgb(0, 0, 0)').length`,
            );
        const blacked = await black();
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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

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
        const headed = await second('rgb(0, 0, 0)');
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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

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
        const firstPage = await pageGlyphs(0);
        const secondPage = await pageGlyphs(1);
        await caretAtOffset(b, example.indexOf(label) + '{Page'.length);
        await b.type('r');
        await until(example.replace(label, '{Pager \\page-number}'));
        await b.wait(async () => (await pageGlyphs(1)) === secondPage + 1);
        assert.equal(await pageGlyphs(0), firstPage, 'the first page keeps its glyphs');
        await click(hook('edit.undo'));
        await until(example);
        await b.wait(async () => (await pageGlyphs(1)) === secondPage);
        console.log(`PASS ${stage}`);
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'an object style named by a use in text is checked at its name';
        // The cone given `style: plate`, a name no style has: a problem at the name, in the
        // problem list, the cone standing as its bytes; Undo restores the publication.
        const alt = '\\cone(alt: "Green cone"';
        assert(example.includes(alt));
        await caretAtOffset(b, example.indexOf(alt) + alt.length);
        await b.type(', style: plate');
        await b.wait(async () => (await source()) === example.replace(alt, alt + ', style: plate'));
        await b.wait(() =>
            b.evaluate(
                `/^Problems \\(1\\)/.test(document.querySelector(${jsHook('problems.toggle')}).textContent)&&document.querySelector(${jsHook('problems.list')}).textContent.includes('No style has this name')`,
            ),
        );
        await undoTo(example);
        console.log(`PASS ${stage}`);
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }

        stage = 'the exported PDF tags an object in its line with alt as a Figure';
        // The PDF proof of the source now, read and then removed from the browser's own download
        // folder, so the next export may write the same name.
        const exportPdf = async () => {
            await click(hook('export.open'));
            await click(hook('export.preflight'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.result')}).textContent.includes("0 blocking stories")`,
                ),
            );
            await click(hook('export.pdf-proof'));
            let pdf = null;
            await b.wait(async () => {
                for (const name of await fs.readdir(b.downloadDir)) {
                    if (!name.endsWith('.pdf')) continue;
                    const bytes = await fs.readFile(path.join(b.downloadDir, name));
                    if (bytes.subarray(-6).toString().includes('%%EOF')) {
                        pdf = name;
                        return true;
                    }
                }
                return false;
            });
            await click(hook('export.close'));
            const bytes = (await fs.readFile(path.join(b.downloadDir, pdf))).toString('latin1');
            await fs.rm(path.join(b.downloadDir, pdf));
            return bytes;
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
        {
            const d = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return JSON.stringify({rev:s.revision,pub:s.artifact?.publication,ppub:p?.identity?.publication,pending:p?.pendingPages?.(),pages:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>[...g.querySelectorAll('path,rect')].filter((e)=>getComputedStyle(e).fill==='rgb(238, 228, 205)').length),figs:[...f.contentDocument.querySelectorAll('svg.page')].map((g)=>g.querySelectorAll('[data-figure]').length)});})()`,
            );
            console.log('DIAG ' + stage.slice(0, 30) + ' ' + d);
        }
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
