// The text toolbar from a blank document, with no Source (EDITOR_GUIDE "Settings before any
// text"): what is chosen before anything is typed is what the next words have. The size is set
// before the first word and on a fresh line; every other setting the toolbar has (font, weight,
// leading, colour, alignment, spaces, tracking, capitals, hyphenation, heading, quote, lists) is
// made on a fresh line, typed after and undone; several stand on the one block, with Strong turned
// on before them. A line left with nothing typed gives its settings back, their Undo steps gone, and
// the press that leaves it is still the first of a double click.
// The size field takes a decimal comma, gives the paragraph's own size away when cleared, and says
// why a value is refused, showing the one in force again. A value typed there and left by a press in
// another paragraph, on the page or in Source, is written on the paragraph it was shown for, before
// what is typed next. What is typed in Source straight after a setting, a format or an insert given
// there goes at the place it leaves. After a shape drawn first, a press beside it and typing at
// once go in the text, which takes a size at its caret, the same one changed with all of it
// selected.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { chooseFromMenu, holdReads, withEditorBrowser } from './editor_browser_driver.mjs';
import { fieldControl, hook, hookKey, jsHook, jsWhy } from './editor_hooks.mjs';
import { storySource } from './story_fixture.mjs';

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
const inStory = (text) => storySource('', text);
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const bytes = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=${frame}?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        const said = () => b.evaluate('window.litrynSaid.splice(0)');
        const until = async (expected) => {
            try {
                await b.wait(async () => (await bytes()) === expected);
            } catch (error) {
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}; the notice says ${JSON.stringify(await said())}`,
                );
            }
            await ready();
        };
        const pageAt = (x, y) =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y}})()`,
            );
        // Where the page's inked glyphs stand on the screen, in reading order.
        const glyphs = () =>
            b.evaluate(
                `(()=>{const f=${frame},w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[0],g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink).map(g=>({ink:g.ink,line:Math.round(g.matrix[5]*100)})).sort((a,b)=>a.line-b.line||a.ink[0]-b.ink[0]),m=svg.getScreenCTM(),r=f.getBoundingClientRect();return g.map(({ink})=>{const q=new w.DOMPoint((ink[0]+ink[2])/2,(ink[1]+ink[3])/2).matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y}})})()`,
            );
        const caret = () =>
            b.evaluate(
                `(()=>{const s=${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection;return s?{collapsed:s.collapsed,anchor:s.anchor,focus:s.focus}:null})()`,
            );
        const size = fieldControl('toolbar.size');
        const pageHasKeyboard = () => b.wait(() => b.evaluate(`document.activeElement===${frame}`));
        const enabled = (selector) =>
            b
                .wait(() =>
                    b.evaluate(
                        `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')})()`,
                    ),
                )
                .catch(async (error) => {
                    throw Error(
                        `${error.message}: ${selector} stays disabled (${await b.evaluate(jsWhy(`document.querySelector(${JSON.stringify(selector)})`))}), the caret ${JSON.stringify(await caret())}, the notices ${JSON.stringify(await said())}`,
                    );
                });
        /** Types `value` in a number field of the toolbar, in place of what it shows, and leaves
         * it with Enter; '' clears it. */
        const enter = async (field, value) => {
            await enabled(field);
            await b.clickElement(field);
            await b.key('a', ['Control']);
            if (value) await b.type(value);
            else await b.key('Delete');
            await b.key('Enter');
        };
        /** What a number field shows: its own value, or the one in force, muted. */
        const shows = async (field, value) => {
            const read = `(()=>{const e=document.querySelector(${JSON.stringify(field)});return e.disabled?null:[e.value,e.placeholder]})()`;
            await b
                .wait(async () => {
                    const now = await b.evaluate(read);
                    return !!now && (now[0] || now[1]) === value;
                })
                .catch(async (error) => {
                    throw Error(
                        `${error.message}: ${field} shows ${JSON.stringify(await b.evaluate(read))}, not ${value}`,
                    );
                });
        };
        const press = async (selector) => {
            await enabled(selector);
            await b.clickElement(selector);
        };
        const undo = (times) =>
            (async () => {
                for (let i = 0; i < times; i++) await b.key('z', ['Control']);
            })();

        await b.viewport(2400, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('insert.link')})`,
                );
            } catch {
                return false;
            }
        });
        const blank = inStory('');
        await b.wait(async () => (await bytes()) === blank);
        await ready();
        // Every notice shown, for a check or a failure to name.
        await b.evaluate(
            `(()=>{window.litrynSaid=[];const n=document.querySelector(${jsHook('status.notice')});new MutationObserver(()=>{const t=n.textContent;if(t&&window.litrynSaid.at(-1)!==t)window.litrynSaid.push(t)}).observe(n,{subtree:true,childList:true,characterData:true,attributes:true})})()`,
        );
        const inPage = async (x, y) => {
            const at = await pageAt(x, y);
            await b.click(at.x, at.y);
        };

        stage = 'the size set before the first word';
        await inPage(2, 1.1);
        await pageHasKeyboard();
        await enter(size, '18');
        await b.type('Big words');
        await until(inStory('\\block(font-size: 18pt){Big words}'));
        await shows(size, '18');
        stage = 'Undo takes the words, one step each, then the size';
        await undo(3);
        await until(blank);

        stage = 'the size set on a fresh line';
        await b.type('One');
        await b.key('Enter');
        const fresh = inStory('One\n\n\\blankline');
        await until(fresh);
        const set = (written) => inStory(`One\n\n${written}`);
        const line = (options, text = '') => set(`\\block(${options}){${text}}`);
        await enter(size, '18');
        await until(line('font-size: 18pt'));
        await b.type('Two');
        await until(line('font-size: 18pt', 'Two'));
        await undo(2);
        await until(fresh);

        const family = await b.evaluate(
            `document.querySelector(${jsHook('toolbar.font')}).choices.map(c=>c.value).find(f=>f!=='Tinos')`,
        );
        assert(family, 'the font list offers a family besides Tinos');
        // Each setting: how it is made, and what stands on the line with `text` typed.
        const block = (options) => (text) => `\\block(${options}){${text}}`;
        const centred = (text) => `\\align(center){${text}}`;
        const choose = (list, value) => () => chooseFromMenu(b, list, value);
        const settings = [
            ['font', choose(hook('toolbar.font'), family), block(`font-family: "${family}"`)],
            ['weight', choose(hook('toolbar.weight'), '700'), block('font-weight: 700')],
            ['leading', () => enter(fieldControl('toolbar.leading'), '20'), block('leading: 20pt')],
            [
                'colour',
                async () => {
                    await press(`${hook('toolbar.colour')} button`);
                    await press(`${hook('toolbar.colour')} [data-value="blue"]`);
                },
                block('color: blue'),
            ],
            ['alignment', () => press(hookKey('toolbar.align', 'center')), centred],
            [
                'space before',
                () => enter(fieldControl('toolbar.space-before'), '6'),
                block('space-before: 6pt'),
            ],
            [
                'space after',
                () => enter(fieldControl('toolbar.space-after'), '9'),
                block('space-after: 9pt'),
            ],
            [
                'tracking',
                () => enter(fieldControl('toolbar.tracking'), '0.05'),
                block('tracking: 0.05em'),
            ],
            ['capitals', choose(hook('toolbar.caps'), 'small'), block('caps: small')],
            ['hyphenation', () => press(hook('toolbar.hyphenate')), block('hyphenate: false')],
            [
                'heading',
                choose(hook('toolbar.style'), 'kind:insert.heading-2'),
                (text) => `\\heading(level: 2){${text}}`,
            ],
            [
                'quote',
                choose(hook('toolbar.style'), 'kind:insert.quote'),
                (text) => `\\quote{${text}}`,
            ],
            ['list', () => press(hook('toolbar.list')), (text) => `\\list{\n  \\item{${text}}\n}`],
            [
                'numbered list',
                () => press(hook('toolbar.numbered-list')),
                (text) => `\\list(kind: numbered){\n  \\item{${text}}\n}`,
            ],
        ];
        for (const [name, make, written] of settings) {
            stage = `${name} set on a fresh line, typed after, undone`;
            await make();
            await until(set(written('')));
            await pageHasKeyboard();
            await b.type('Two');
            await until(set(written('Two')));
            await undo(2);
            await until(fresh);
        }

        stage = 'Strong, then a size and an alignment, on one block';
        await b.key('b', ['Control']);
        await enter(size, '18');
        await press(hookKey('toolbar.align', 'center'));
        await b.type('Two');
        await until(line('font-size: 18pt, align: center', '\\strong{Two}'));
        await undo(3);
        await until(fresh);
        await shows(size, '12');

        stage = 'a line left with nothing typed gives its settings back, their Undo steps gone';
        await enter(size, '18');
        await until(line('font-size: 18pt'));
        await b.key('ArrowUp');
        await until(fresh);
        await b.key('End');
        await b.type('s');
        await until(inStory('Ones\n\n\\blankline'));
        await undo(1);
        await until(fresh);

        // The second press comes a hand's time after the first by its own clock, however long the
        // machine took: on the page pressed first, its next one on its way, and on that next one.
        stage = 'the double click whose first press gives them back takes the word it is on';
        await b.evaluate(
            `(()=>{let first=0;${frame}.contentWindow.addEventListener('pointerdown',(e)=>{if(first)Object.defineProperty(e,'timeStamp',{value:first+150});first=first?0:e.timeStamp},{capture:true})})()`,
        );
        for (const early of [true, false]) {
            await b.key('ArrowDown');
            await enter(size, '18');
            await until(line('font-size: 18pt'));
            const word = (await glyphs())[1],
                next = early && (await holdReads(b, 'render'));
            await b.clicks(word.x, word.y, { count: 1 });
            if (early) await b.wait(next.held);
            else await until(fresh);
            await b.clicks(word.x, word.y, { count: 1 });
            if (early) await next.release();
            await b.type('Two');
            await until(inStory('Two\n\n\\blankline'));
            await undo(1);
            await until(fresh);
        }

        stage = 'a decimal comma in the size field';
        await b.key('ArrowDown');
        await b.type('Two');
        await b.key('Home', ['Shift']);
        await enter(size, '10,5');
        const sized = set('\\format(font-size: 10.5pt){Two}');
        await until(sized);
        await shows(size, '10.5');
        for (const [entry, why] of [
            ['0', /size/i],
            ['large', /size|length/i],
        ]) {
            stage = `${entry} is refused, said, and gives way to the size in force`;
            await said();
            await enter(size, entry);
            await b.wait(() => b.evaluate('window.litrynSaid.length>0'));
            assert.match((await said()).join(' '), why, stage);
            await shows(size, '10.5');
            assert.equal(await bytes(), sized, stage);
            await pageHasKeyboard();
        }
        stage = 'words larger than the page stay chosen, and the field takes their next size';
        await enter(size, '1000');
        await until(set('\\format(font-size: 1000pt){Two}'));
        await shows(size, '1000');
        await enter(size, '10.5');
        await until(sized);
        await shows(size, '10.5');
        stage = 'the size field cleared takes the words’ own size away';
        await enter(size, '');
        await until(set('Two'));
        await shows(size, '12');

        const inPanel = `${hookKey('paragraph.field', 'font-size')} input`;
        for (const [place, field, command] of [
            ['the toolbar', size, 'format'],
            ['Properties', inPanel, 'block'],
        ]) {
            stage = `a size typed in ${place} and left by a press in another paragraph is for what it was shown for`;
            await b.key('End');
            if (command === 'format') await b.key('Home', ['Shift']);
            await shows(field, '12');
            await b.clickElement(field);
            await b.key('a', ['Control']);
            await b.type('24');
            const [first] = await glyphs();
            await b.click(first.x - 3, first.y);
            await b.type('X');
            await until(inStory(`XOne\n\n\\${command}(font-size: 24pt){Two}`));
            await undo(2);
            await until(set('Two'));
            await b.key('ArrowDown');
        }
        stage =
            'a size typed in the toolbar for the text typed next goes with the caret it was for';
        await b.key('End');
        await b.clickElement(size);
        await b.key('a', ['Control']);
        await b.type('24');
        const [one] = await glyphs();
        await b.click(one.x - 3, one.y);
        await b.type('X');
        await until(inStory('XOne\n\nTwo'));
        await undo(1);
        await until(set('Two'));

        const sourceLine = (text) =>
            b.evaluate(
                `(()=>{const l=[...document.querySelectorAll('.cm-line')].find((l)=>l.textContent===${JSON.stringify(text)});if(!l)return null;const r=document.createRange();r.selectNodeContents(l);const q=r.getBoundingClientRect();return{x:q.right+20,y:q.y+q.height/2}})()`,
            );
        const pressSource = async (text) => {
            await b.wait(async () => !!(await sourceLine(text)));
            const at = await sourceLine(text);
            await b.click(at.x, at.y);
        };
        await b.clickElement(hook('view.source-pane'));
        for (const typed of ['at once', 'once the size is written']) {
            stage = `a size typed in the toolbar and left by a press in Source, ${typed} typed on there`;
            await pressSource('Two');
            await shows(size, '12');
            await b.clickElement(size);
            await b.key('a', ['Control']);
            await b.type('24');
            await pressSource('One');
            if (typed !== 'at once') await until(set('\\block(font-size: 24pt){Two}'));
            await b.type('X');
            await until(inStory('OneX\n\n\\block(font-size: 24pt){Two}'));
            await undo(2);
            await until(set('Two'));
        }
        // Where the replies come by fetch each command's is held a while.
        await b.evaluate(
            `(()=>{const original=window.fetch.bind(window);window.__held=0;window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='command')await new Promise(r=>setTimeout(r,window.__held));return response;}})()`,
        );
        const inSource = (from, to) =>
            b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,at=v.state.doc.toString().indexOf('Two');v.dispatch({selection:{anchor:at+${from},head:at+${to}}});v.focus()})()`,
            );
        for (const [given, selected, give, written] of [
            ['Centre', [1, 1], () => b.key('e', ['Control']), '\\align(center){TXwo}'],
            ['Strong', [0, 3], () => b.key('b', ['Control']), '\\strong{X}'],
            ['a size', [1, 1], () => enter(size, '24'), '\\block(font-size: 24pt){TXwo}'],
            [
                'a page break',
                [1, 1],
                () => b.key('Enter', ['Control']),
                'T\n\n\\break(page)\n\nXwo',
            ],
        ]) {
            stage = `${given} given in Source and typed on at once, at the place it leaves`;
            await inSource(...selected);
            await b.evaluate('window.__held=200');
            await give();
            await b.type('XY');
            await b.key('Backspace');
            await until(set(written));
            await b.evaluate('window.__held=0');
            for (let i = 0; i < 5 && (await bytes()) !== set('Two'); i++) {
                await undo(1);
                await ready();
            }
            await until(set('Two'));
        }
        await b.clickElement(hook('view.source-pane'));

        stage = 'a shape drawn in a blank document, then a press beside it and typing at once';
        await b.evaluate('window.confirm=()=>true');
        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.new'));
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('new.dialog')})?.open`));
        await b.clickElement(hook('new.create'));
        await b.wait(async () => (await bytes()) === blank);
        await ready();
        await b.clickElement(hook('tool.ellipse'));
        await b.wait(() =>
            b.evaluate(`!!${frame}.contentDocument?.querySelector('[data-publishing-draw]')`),
        );
        const from = await pageAt(2, 2);
        const to = await pageAt(4, 3.5);
        await b.drag(from, to);
        await b.wait(async () => (await bytes()).includes('\\ellipse(anchor: free, x: 25.5mm'));
        await ready();
        const drawn = await bytes();
        const beside = (text) => drawn.replace(/\n\}/, `\n${text}\n}`);
        await inPage(2, 1.1);
        await b.type('Words beside');
        await until(beside('Words beside'));
        stage = 'a size at the caret, then on all the text selected, beside the shape';
        await enter(size, '18');
        await b.type(' it');
        await until(beside('Words beside\\format(font-size: 18pt){ it}'));
        await b.key('a', ['Control']);
        await enter(size, '20');
        await until(beside('\\format(font-size: 20pt){Words beside it}'));
        assert(!b.errors.length, JSON.stringify(b.errors));
    });
    console.log(JSON.stringify({ test: 'editor_text_settings_browser', route, ok: true }));
} catch (error) {
    throw Error(`${stage}: ${error.message}`, { cause: error });
} finally {
    await app.close();
}
