// Ordinary trusted gestures. No desktop IME or synthetic input authority.
import assert from 'node:assert/strict';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    awaitPublication,
    chooseValue,
    compositionReady,
    openAdvanced,
    openComposition,
    queriesQuiet,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, jsFieldControl, jsHook, jsRefusal } from './editor_hooks.mjs';
import { installExchangeHold } from './editor_exchange_hold.mjs';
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
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve('dependencies/fonts/tinos/Tinos-' + f + '.ttf'),
              ),
          });
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        const state = () => b.evaluate("(async()=> (await fetch('state')).json())()");
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () => awaitPublication(b);
        const click = async (selector) => {
            if (!selector.endsWith('>summary')) await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // The page points are read on: the first, until a designed page is added to draw on.
        let drawPage = 0;
        const point = (x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[${drawPage}],p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y};})()`,
            );
        const pageClick = async (x, y) => {
            await queriesQuiet(b);
            const p = await point(x, y);
            await b.click(p.x, p.y);
        };
        const selected = () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState()`,
            );
        const focused = () =>
            b.evaluate(
                `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument;return d.hasFocus()&&d.activeElement?.getAttribute('aria-label')==='Committed native text input';})()`,
            );
        await ready();
        const starter = await source();
        const inStory = (text) => storySource('', text);
        assert.equal(starter, inStory(''));
        // The text deleted, its braces stand together.
        const emptied = '\\paginate(text){}\n';
        const openedMenus = () =>
            b.evaluate(
                `document.querySelectorAll(${jsHook('menu.file', '[aria-expanded=true]')}+','+${jsHook('menu.edit', '[aria-expanded=true]')}+','+${jsHook('menu.view', '[aria-expanded=true]')}).length`,
            );
        await click(hook('menu.file'));
        assert.equal(await openedMenus(), 1);
        await click(hook('file.name'));
        assert.equal(await openedMenus(), 0);
        await click(hook('menu.file'));
        await click(hook('menu.view'));
        assert.equal(await openedMenus(), 1);
        await b.key('Escape');
        assert.equal(await openedMenus(), 0);
        await click(hook('menu.file'));

        // What stands open over the page closes as the person turns to the page: a menu the mouse
        // opened, the text keeping the keyboard, with Escape; a menu, a list, a colour well and
        // the page's own menu with a press on the page, wherever it falls.
        const closesOverPage = async () => {
            const over = () =>
                b.evaluate(
                    `[...document.querySelectorAll('[role=menu],[role=dialog]')].filter((e)=>e.checkVisibility()).map((e)=>e.getAttribute('aria-label')).join()`,
                );
            await click(hook('menu.file'));
            assert.equal(await over(), 'File');
            assert(await focused(), 'the text keeps the keyboard');
            await b.key('Escape');
            assert.equal(await over(), '', 'Escape closes a menu the mouse opened');
            assert(await focused(), 'and the text still has it');
            for (const control of [
                hook('toolbar.font'),
                hook('toolbar.insert'),
                hook('toolbar.colour'),
            ]) {
                await click(control);
                assert.notEqual(await over(), '', `${control} opens`);
                await pageClick(4, 3);
                assert.equal(await over(), '', `a press on the page closes ${control}`);
            }
            const p = await point(4, 3);
            await b.rightClick(p.x, p.y);
            await b.wait(async () => (await over()) === 'Text');
            await pageClick(2, 3);
            assert.equal(await over(), '', "a press on the page closes the page's menu");
        };

        // Blank paper should place a native caret, including well below an empty line.
        await pageClick(4, 3);
        assert.equal(await openedMenus(), 0, 'iframe clicks dismiss app menus');
        assert(await focused());
        await b.wait(async () => (await selected()).nativeSelection);
        const beforeEmpty = await state();
        await b.type('Z');
        await b.wait(async () => (await source()) === inStory('Z'));
        await ready();
        await closesOverPage();
        await b.key('Backspace');
        await b.wait(async () => (await source()) === emptied);
        await ready();
        await b.evaluate(
            `(()=>{(${installExchangeHold.toString()})();window.__exchangeUpdate=()=>'drop';const original=window.fetch;let held=false;window.releaseEmpty=null;window.emptyTrace=[];window.fetch=async(...args)=>{const r=await original(...args);if(String(args[0])==='command'){const q=JSON.parse(args[1].body);const s=r.headers.get('Content-Type')==='application/json'?await r.clone().json():{exchange:true};window.emptyTrace.push({action:q.action,text:q.text,status:s.status,committed:s.committed,revision:s.revision});if(!held){held=true;await new Promise(resolve=>window.releaseEmpty=resolve);}}return r;};window.restoreEmpty=()=>{window.__exchangeUpdate=null;window.fetch=original;};return true;})()`,
        );
        // A no-op at the empty paragraph must drain later deletions and typing,
        // and return focus without adding an undo entry or retaining a dead sink.
        await b.key('Backspace');
        await b.wait(() => b.evaluate('!!window.releaseEmpty'));
        for (const key of ['Backspace', 'Backspace', 'Delete']) await b.key(key);
        await b.type('A');
        await b.evaluate('(()=>{window.releaseEmpty();window.restoreEmpty();return true;})()');
        try {
            await b.wait(async () => (await source()) === inStory('A'));
        } catch (error) {
            console.error(
                JSON.stringify({
                    source: await source(),
                    ui: await b.evaluate(
                        `({trace:window.emptyTrace,notice:document.querySelector(${jsHook('status.notice')}).textContent,focus:document.activeElement?.outerHTML.slice(0,160),diagnostics:JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent),selection:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe()})`,
                    ),
                }),
            );
            throw error;
        }
        await ready();
        await b.wait(focused);
        await b.key('Backspace');
        await b.wait(async () => (await source()) === emptied);
        await ready();
        assert.equal((await state()).cursor, beforeEmpty.cursor + 4);
        await b.key('Delete');
        await b.wait(focused);
        assert.equal(await source(), emptied);
        await b.evaluate(
            `(()=>{window.propertyTitles=[];window.propertyObserver=new MutationObserver(()=>window.propertyTitles.push(document.querySelector(${jsHook('properties.title')}).textContent));window.propertyObserver.observe(document.querySelector(${jsHook('properties.title')}),{childList:true,subtree:true,characterData:true});return true;})()`,
        );
        const sentence = 'Hej med dig! Hvordan går det. Hej med alle dine ord?';
        // Separate transactions expose trailing-space continuation, unlike one paste.
        for (const letter of sentence) {
            const revision = (await state()).revision;
            await b.type(letter);
            await b.wait(async () => (await state()).revision !== revision);
            await ready();
            assert(await focused(), 'native input focus follows each relocated caret');
        }
        assert.equal(await source(), inStory(sentence));
        assert(
            !(await b.evaluate('window.propertyTitles')).includes('Page'),
            'text inspector remains stable through typing',
        );
        // Far right/below the paragraph chooses its last native stop.
        await pageClick(5, 3);
        await b.type('!');
        await b.wait(async () => (await source()).includes(sentence + '!'));
        await ready();
        // A letter typed over itself changes nothing and leaves the caret after it, for a letter
        // typed at once and for one typed later.
        for (const later of [false, true]) {
            await b.key('ArrowLeft', ['Shift']);
            await b.type('!');
            if (later) await b.wait(async () => (await selected()).nativeSelection?.collapsed);
            await b.type('b');
            await b.wait(async () => (await source()) === inStory(sentence + '!b'));
            await ready();
            await b.key('Backspace');
            await b.wait(async () => (await source()) === inStory(sentence + '!'));
            await ready();
        }
        // Separate rapid input events must also simplify spaces while an actual
        // publication is delayed and continuation owns the queued keystrokes.
        await b.evaluate(
            `(()=>{(${installExchangeHold.toString()})();window.__exchangeUpdate=()=>'drop';const original=window.fetch;let held=false;window.releaseTyping=null;window.typingFetches=[];window.fetch=async(...args)=>{const route=String(args[0]).split('/').slice(-3).join('/'),body=(()=>{try{const b=JSON.parse(args[1]?.body);return{kind:b.kind,text:b.text,revision:b.revision,complete:b.complete}}catch{return null}})();window.typingFetches.push({route,body,ms:Math.round(performance.now())});const r=await original(...args);window.typingFetches.push({route,status:r.status,ms:Math.round(performance.now())});if(!held&&String(args[0]).endsWith('/update.bin')){held=true;await new Promise(resolve=>window.releaseTyping=resolve);}return r;};window.restoreTyping=()=>{window.__exchangeUpdate=null;window.fetch=original;};return true;})()`,
        );
        await b.type(' ');
        // The space is a source change with a publication of its own (at a paragraph's end too),
        // whose update the page asks for: what was asked meanwhile is said if it never is.
        await b
            .wait(() => b.evaluate('!!window.releaseTyping'))
            .catch(async (error) => {
                const seen = await b.evaluate(
                    `JSON.stringify({fetches:window.typingFetches,queue:JSON.parse(document.querySelector(${jsHook('problems.diagnostics')})?.textContent||'{}').queue??null,preview:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().input??null})`,
                );
                const now = await state();
                throw Error(
                    `no update asked after the space: ${seen} revision ${now.revision} preview ${now.preview} source ${JSON.stringify(await source())}`,
                    { cause: error },
                );
            });
        for (const letter of sentence) await b.type(letter);
        await b.evaluate('(()=>{window.releaseTyping();window.restoreTyping();return true;})()');
        await b.wait(async () => (await source()) === inStory(sentence + '! ' + sentence));
        await ready();
        // A generated page holds only its text: add a designed page, after the text's, to draw on.
        // It takes the document's A4, so it writes no size.
        await click(hook('pages.add'));
        await b
            .wait(async () => /\n\\page(?=\n|$)/.test(await source()))
            .catch(async (error) => {
                const said = await b.evaluate(jsRefusal);
                throw Error(`no page added: ${JSON.stringify(said)}`, { cause: error });
            });
        await ready();
        drawPage = 1;
        await click(`${hook('pages.list')} li:nth-child(2) ${hook('pages.select')}`);
        await ready();
        await click(hook('tool.frame'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-draw]')`,
            ),
        );
        await point(2.5, 4.5);
        // Aim at ruler marks. WebDriver in Firefox sends the nearest screen pixel.
        const mark = (x, y) => point(x / 25.4, y / 25.4);
        const frameFrom = await mark(25.5, 101.5);
        await queriesQuiet(b);
        await b.drag(frameFrom, await mark(101.5, 127));
        await b
            .wait(async () =>
                /\\frame\(\s*frame1,\s*x: 25\.5mm, y: 101\.5mm, width: 76mm, height: 25\.5mm/.test(
                    await source(),
                ),
            )
            .catch(async (error) => {
                throw Error('Frame drawn from two ruler marks: ' + (await source()), {
                    cause: error,
                });
            });
        await ready();
        await b.wait(async () => (await selected()).story === 'story1');
        // Leave the empty frame, then click deep inside it in text mode.
        await pageClick(1, 0.8);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const g=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-guide="frame1"]');return g?.getBoundingClientRect().width>0&&g.getAttribute('pointer-events')==='none'&&g.querySelector('rect').getAttribute('stroke')!=='none';})()`,
            ),
        );
        if (process.env.LITRYN_AUTHORING_SCREENSHOTS)
            await b.screenshot(
                path.join(
                    process.env.LITRYN_AUTHORING_SCREENSHOTS,
                    `empty-frame-${route}-${browser}.png`,
                ),
            );
        await pageClick(3, 4.8);
        assert.equal((await selected()).story, 'story1');
        assert(await focused());
        await b.type('Back in the empty frame');
        await b.wait(async () => (await source()).includes('Back in the empty frame'));
        await ready();
        // Selection mode exposes a keyboard path back into text.
        await click(hook('tool.select'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-frame]')`,
            ),
        );
        await pageClick(3, 4.8);
        // Arrow keys belong to the focused handle; a key before its focus moves nothing.
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.activeElement?.dataset.publishingFrame==='frame1'`,
            ),
        );
        const beforeMove = await source();
        await b.evaluate(
            `(()=>{(${installExchangeHold.toString()})();window.__exchangeUpdate=()=>'drop';const original=window.fetch;let held=false;window.releaseMove=null;window.fetch=async(...args)=>{const r=await original(...args);if(!held&&String(args[0]).endsWith('/update.bin')){held=true;await new Promise(resolve=>window.releaseMove=resolve);}return r;};window.restoreMove=()=>{window.__exchangeUpdate=null;window.fetch=original;};return true;})()`,
        );
        await b.key('ArrowRight');
        await b.wait(() => b.evaluate('!!window.releaseMove'));
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('properties.title')}).textContent`),
            'Text frame',
        );
        assert(
            await b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-frame]')`,
            ),
            'inert handles remain painted during object publication',
        );
        await b.evaluate('(()=>{window.releaseMove();window.restoreMove();return true;})()');
        await ready();
        assert.notEqual(await source(), beforeMove);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.activeElement?.dataset.publishingFrame==='frame1'`,
            ),
        );
        // Enter goes into the frame's text, once a publication on its way has reached the page.
        await b.key('Enter');
        await b.wait(async () => (await selected()).story === 'story1');
        assert(await focused());
        // Hold a real publication while focus moves to an inspector/header control.
        // Releasing it must not steal input focus, or turn its restored caret on.
        await b.evaluate(
            `(()=>{(${installExchangeHold.toString()})();window.__exchangeUpdate=()=>'drop';const original=window.fetch;let held=false;window.releasePublication=null;window.fetch=async(...args)=>{const r=await original(...args);if(!held&&String(args[0]).endsWith('/update.bin')){held=true;await new Promise(resolve=>window.releasePublication=resolve);}return r;};window.restoreFetch=()=>{window.__exchangeUpdate=null;window.fetch=original;};return true;})()`,
        );
        await b.type('X');
        await b.wait(() => b.evaluate('!!window.releasePublication'));
        // A toolbar focus must not leave a blinking caret advertising text focus.
        await click(hook('file.name'));
        assert(
            await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),c=f.contentDocument.querySelector('[data-native-edit=caret]');return !c||f.contentWindow.getComputedStyle(c).visibility==='hidden';})()`,
            ),
            'retired caret stops advertising focus before the replacement arrives',
        );
        await b.evaluate(
            '(()=>{window.releasePublication();window.restoreFetch();return true;})()',
        );
        await ready();
        assert.equal(
            await b.evaluate(`document.activeElement.matches(${jsHook('file.name')})`),
            true,
        );
        await b.wait(() =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),c=f.contentDocument.querySelector('[data-native-edit=caret]');return !c||f.contentWindow.getComputedStyle(c).visibility==='hidden';})()`,
            ),
        );
        await click(hook('tool.rectangle'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-draw]')`,
            ),
        );
        // Each point may scroll the canvas: settle on the middle, then read both ends.
        await point(2, 6.5);
        const dragFrom = await point(1, 6);
        await queriesQuiet(b);
        await b.drag(dragFrom, await point(3, 7));
        // A drawn rectangle has no id and no paint written (LANGUAGE §3, §5). One never drawn says what
        // the editor said instead.
        await b
            .wait(async () => /\\rectangle\(\n    x: /.test(await source()))
            .catch(async (error) => {
                const said = await b.evaluate(
                    `JSON.stringify({notice:document.querySelector(${jsHook('status.notice')})?.textContent,queue:JSON.parse(document.querySelector(${jsHook('problems.diagnostics')})?.textContent||'{}').queue??null})`,
                );
                throw Error(
                    `no rectangle drawn: ${said} source ${JSON.stringify(await source())}`,
                    {
                        cause: error,
                    },
                );
            });
        await ready();
        await openAdvanced(b);
        await pageClick(2, 6.5);
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('properties.title')}).textContent`),
            'Rectangle',
        );
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('properties.advanced')}).open`),
            false,
        );
        assert.equal(
            await b.evaluate(
                `document.querySelector(${jsHook('properties.text')}).getBoundingClientRect().height`,
            ),
            0,
        );
        assert.equal(
            await b.evaluate(
                `document.querySelector(${jsHook('composer.form')}).getBoundingClientRect().height`,
            ),
            0,
        );
        assert(
            await b.evaluate(
                `document.querySelector(${jsHook('properties.graphic')}).getBoundingClientRect().height>0`,
            ),
        );
        // Drawn with neither a fill nor a stroke, it shows no fill, and black at 1pt as the outline
        // in force. A fill chosen is written and takes that outline away; None, the first in Colour's
        // list, takes the fill out of the source and brings the outline back, and so does Undo.
        const paints = () =>
            b.evaluate(
                `(()=>{const f=(e)=>({value:e.value,muted:e.value?'':e.placeholder});return {fill:f(document.querySelector(${jsFieldControl('graphic.fill')})),stroke:f(document.querySelector(${jsFieldControl('graphic.stroke-paint')})),width:f(document.querySelector(${jsFieldControl('graphic.line-width')}))}})()`,
            );
        const shows = (expected) =>
            b
                .wait(async () => JSON.stringify(await paints()) === JSON.stringify(expected))
                .catch(async (error) => {
                    throw Error(`the shape's paints: ${JSON.stringify(await paints())}`, {
                        cause: error,
                    });
                });
        const asDrawn = {
            fill: { value: 'none', muted: '' },
            stroke: { value: '', muted: 'black' },
            width: { value: '', muted: '1' },
        };
        await shows(asDrawn);
        const unfilled = await source();
        const steps = (await state()).steps;
        await click(fieldControl('graphic.fill'));
        await b.key('a', ['Control']);
        await b.type('white');
        await b.key('Enter');
        await b.wait(async () => /\\rectangle\([^)]*fill: white/.test(await source()));
        await ready();
        assert.equal((await state()).steps, steps + 1, 'one Undo step');
        const filled = {
            fill: { value: 'white', muted: '' },
            stroke: { value: 'none', muted: '' },
            width: { value: '', muted: '1' },
        };
        await shows(filled);
        const white = await source();
        await click(hook('graphic.fill') + ' .kit-paint-field__list button');
        await b.key('Enter');
        await b.wait(async () => (await source()) === unfilled);
        await ready();
        assert.equal((await state()).steps, steps + 2, 'None is one more Undo step');
        await shows(asDrawn);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === white);
        await ready();
        await shows(filled);
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === unfilled);
        await ready();
        await shows(asDrawn);
        if (process.env.LITRYN_AUTHORING_SCREENSHOTS)
            await b.screenshot(
                path.join(
                    process.env.LITRYN_AUTHORING_SCREENSHOTS,
                    `interaction-${route}-${browser}.png`,
                ),
            );
        await openComposition(b);
        const alignment = fieldControl('typography.alignment');
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${JSON.stringify(alignment)}).disabled`),
        );
        // A choice commits when chosen: the section has no Apply button.
        assert.equal(
            await b.evaluate(
                `document.querySelector(${jsHook('composition.form', ' button[type=submit]')})`,
            ),
            null,
        );
        await compositionReady(b, alignment);
        await chooseValue(b, alignment, '1');
        await b.wait(async () => /align:\s*justify/.test(await source()));
        await ready();

        const beforePreference = await source();
        assert.match(beforePreference, /\n\\page\{\n  \\frame\(\n    frame1,\n/);
        assert.match(
            beforePreference,
            /\\rectangle\(\n    x: [^,]+, y: [^,]+, width: [^,]+, height: \S+\n  \)/,
        );
        await click(hook('view.declarations-compact'));
        await click(hook('file.name'));
        assert.equal(await source(), beforePreference, 'format preference never rewrites source');
        await click(hook('tool.rectangle'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-draw]')`,
            ),
        );
        await queriesQuiet(b);
        await b.drag(await mark(89, 152.5), await mark(127, 178));
        await b.wait(async () => /\\rectangle\(x:89mm,/.test(await source()));
        await ready();
        const compactSource = await source();
        assert(
            compactSource.includes('  \\rectangle(x:89mm,y:152.5mm,width:38mm,height:25.5mm)\n}'),
        );
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === beforePreference);
        await ready();
        await click(hook('edit.redo'));
        await b.wait(async () => (await source()) === compactSource);
        await ready();
        await click(hook('view.declarations-readable'));
        assert.equal(await source(), compactSource);
        console.log(
            'PASS readable sequential typing, stable text inspector, nearest native caret, empty frame reentry and focus paint',
        );
    });
} finally {
    await app.close();
}
