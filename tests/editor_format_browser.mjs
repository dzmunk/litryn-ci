import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    awaitPublication,
} from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';
import { hook, jsHook, jsWhy } from './editor_hooks.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('dependencies/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await openSourcePane(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        await click('.cm-content');
        await b.key('a', ['Control']);
        const inStory = (text) => storySource('', text);
        // A projection that never comes is reported with what Source holds, the notice and the
        // page's selection.
        const projected = async (expected) => {
            try {
                await b.wait(() => app.snapshot().projection === expected);
            } catch (error) {
                const held = await b.evaluate(
                    `[document.querySelector(${jsHook('status.notice')}).textContent,JSON.stringify(document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection)]`,
                );
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(app.snapshot().projection)}; notice and page selection ${JSON.stringify(held)}`,
                );
            }
        };
        await b.type(inStory('Hello world.'));
        // The page of the session's current publication, installed: a key pressed before it is
        // there finds the page the edit replaces, with no caret.
        const current = () => awaitPublication(b);
        await current();
        // CodeMirror paints selections behind the source text. An opaque active-line
        // background hides a same-line selection even though its native range exists.
        const sourceWord = await b.evaluate(
            `(()=>{const line=document.querySelectorAll('.cm-line')[1],node=line.firstChild,r=document.createRange();r.setStart(node,6);r.setEnd(node,11);const b=r.getBoundingClientRect();return{a:{x:b.left+1,y:b.top+b.height/2},b:{x:b.right-1,y:b.top+b.height/2}};})()`,
        );
        await b.drag(sourceWord.a, sourceWord.b);
        await b.wait(() => b.evaluate('window.getSelection().toString()==="world"'));
        const sourceHighlight = await b.evaluate(
            `(()=>{const line=document.querySelector('.cm-activeLine'),rects=[...document.querySelectorAll('.cm-selectionBackground')].map(e=>e.getBoundingClientRect());return{background:getComputedStyle(line).backgroundColor,visible:rects.some(r=>r.width>20&&r.height>5)};})()`,
        );
        check(
            sourceHighlight.visible,
            'Same-line source selection has a visible selection rectangle',
        );
        check(
            sourceHighlight.background.startsWith('rgba(') &&
                Number(sourceHighlight.background.split(',').at(-1).replace(')', '')) < 0.1,
            'Active line does not cover the source selection',
        );
        await b.screenshot(
            '/tmp/litryn-editor-source-selection-' + (b.firefox ? 'firefox' : 'chrome') + '.png',
        );
        const edge = async (position, after) =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+32)+(${after}?n(at+40):0)!==${position})continue;const x=Number(v.getBigInt64(at+48,true))/4294967296+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296*(${after}?0.8:0.2),y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('No native edge');})()`,
            );
        await b.drag(await edge(6, false), await edge(11, true));
        const revealRevision = app.snapshot().revision;
        await click(hook('selection.show-in-source'));
        // Show in Source says nothing: Source's selection, and the keyboard it takes from the
        // page, are the answer. Source still shows "world" selected from before the drag on the
        // page, so the keyboard alone tells that the answer arrived.
        await b.wait(() =>
            b.evaluate(
                `!!document.activeElement?.closest('.cm-editor')&&window.getSelection().toString()==='world'`,
            ),
        );
        check(
            (await b.evaluate('window.getSelection().toString()')) === 'world',
            'Show in Source selects exact projected bytes',
        );
        // Show on Page keeps Source's focus through the press; the page holds the keyboard once
        // the worker's answer is shown. The page's own selection may still be the dragged one,
        // so only the keyboard tells that the answer arrived.
        const pageHasKeyboard = () =>
            b.evaluate(
                `document.activeElement===document.querySelector(${jsHook('preview.frame')})`,
            );
        // Each focus change from here, with the code that made it: what a failure reports.
        await b.evaluate(
            `(()=>{const log=[];window.__litrynFocus=log;window.addEventListener('focusin',(e)=>{const t=e.target;log.push((t.tagName||String(t)).toLowerCase()+(t.id?'#'+t.id:'')+(t.dataset?.test?'['+t.dataset.test+']':'')+' '+String(Error().stack).split('\\n').slice(2,9).join(' < '))},true)})()`,
        );
        await click(hook('selection.reveal-document'));
        try {
            await b.wait(pageHasKeyboard);
        } catch {
            throw Error('Show on Page gives the page the keyboard');
        }
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false`,
            ),
        );
        check(app.snapshot().revision === revealRevision, 'Reveal is query-only');
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('format.strong')}).disabled`),
        );
        // Source never takes the keyboard back: its focus would make its range the selection.
        if (!(await pageHasKeyboard()))
            throw Error(
                `Show on Page leaves the page holding the keyboard: focus went to ${JSON.stringify(await b.evaluate('window.__litrynFocus'))}`,
            );
        await click(hook('format.strong'));
        await projected(inStory('Hello \\strong{world}.'));
        await current();
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false`,
            ),
        );
        try {
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('format.strong')}).getAttribute("aria-pressed")==="true"&&!document.querySelector(${jsHook('format.strong')}).disabled`,
                ),
            );
        } catch (e) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    ui: await b.evaluate(
                        `({button:document.querySelector(${jsHook('format.strong')}).outerHTML,notice:document.querySelector(${jsHook('status.notice')}).textContent,selected:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection})`,
                    ),
                }),
            );
            throw e;
        }
        await b.screenshot(
            '/tmp/litryn-editor-bold-' + (b.firefox ? 'firefox' : 'chrome') + '.png',
        );
        // Strong taken off again, its page coming as a new page frame while the session reads:
        // the read the new page asks for its states waits for the session, and the toolbar shows
        // Strong off once it is free, never the states of the page it replaced.
        const frameHook = jsHook('preview.frame');
        await b.evaluate(
            `(()=>{window.litrynFullPublication=true;window.replacedFrame=document.querySelector(${frameHook});window.releaseHeldRead=null;const reads=['publishing-state','story-settings','text-objects','outline','paragraph-settings'];if(!window.heldReadFetch){window.heldReadFetch=window.fetch;window.fetch=async(...args)=>{const route=String(args[0]);const response=await window.heldReadFetch(...args);if(window.holdRead&&reads.includes(route)){window.holdRead=false;window.heldRoute=route;await new Promise((resolve)=>window.releaseHeldRead=resolve);}return response;};}window.holdRead=true;})()`,
        );
        await click(hook('format.strong'));
        await projected(inStory('Hello world.'));
        try {
            await b.wait(() =>
                b.evaluate(
                    `!!window.releaseHeldRead&&document.querySelector(${frameHook})!==window.replacedFrame&&!!document.querySelector(${frameHook}).contentWindow.litrynPreview`,
                ),
            );
        } catch (error) {
            throw Error(
                `${error.message}: no new page frame during a held read ${JSON.stringify(await b.evaluate('({held:window.heldRoute??null,holding:window.holdRead,replaced:document.querySelector(' + frameHook + ')!==window.replacedFrame})'))}`,
            );
        }
        await b.evaluate('(window.litrynFullPublication=false,window.releaseHeldRead())');
        await current();
        try {
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('format.strong')}).getAttribute("aria-pressed")==="false"&&!document.querySelector(${jsHook('format.strong')}).disabled`,
                ),
            );
        } catch (error) {
            throw Error(
                `${error.message}: Strong after a new page frame during a read ${JSON.stringify(await b.evaluate(`({held:window.heldRoute,button:document.querySelector(${jsHook('format.strong')}).outerHTML,selected:document.querySelector(${frameHook}).contentWindow.litrynPreview?.observe().nativeSelection})`))}`,
            );
        }
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('format.emphasis')}).disabled`),
        );
        await click(hook('format.emphasis'));
        await projected(inStory('Hello \\emph{world}.'));
        await current();
        await click('.cm-content');
        await b.key('Home', ['Control']);
        await b.key('ArrowDown');
        for (let i = 0; i < String.raw`Hello \emph{`.length; i++) await b.key('ArrowRight');
        for (let i = 0; i < 'world'.length; i++) await b.key('ArrowRight', ['Shift']);
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('format.strong')}).disabled`),
        );
        const beforeSourceFormat = app.snapshot().cursor;
        await click(hook('format.strong'));
        await projected(inStory('Hello \\strong{\\emph{world}}.'));
        await current();
        check(
            app.snapshot().cursor === beforeSourceFormat + 1,
            'source formatting is one shared history command',
        );
        await click(hook('edit.undo'));
        await projected(inStory('Hello \\emph{world}.'));
        await current();
        await click(hook('edit.redo'));
        await projected(inStory('Hello \\strong{\\emph{world}}.'));
        await current();
        // Strike: the Ctrl/Cmd+Shift+X chord applies it; Firefox must not switch the text direction.
        await click('.cm-content');
        await b.key('Home', ['Control']);
        await b.key('ArrowDown');
        for (let i = 0; i < String.raw`Hello \strong{\emph{`.length; i++) await b.key('ArrowRight');
        for (let i = 0; i < 'world'.length; i++) await b.key('ArrowRight', ['Shift']);
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('format.strike')}).disabled`),
        );
        const direction = () =>
            b.evaluate(
                'getComputedStyle(document.querySelector(".cm-content")).direction+"/"+document.documentElement.dir+"/"+document.querySelector(".cm-content").dir',
            );
        const directionBefore = await direction();
        await b.key('X', ['Control', 'Shift']);
        await b.wait(
            () => app.snapshot().projection === inStory('Hello \\strike{\\strong{\\emph{world}}}.'),
        );
        await current();
        check(
            (await direction()) === directionBefore,
            'Strike shortcut keeps the source text direction',
        );
        check(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.document.querySelectorAll("path[data-rule]").length===1`,
            ),
            'Strike paints one native stroke',
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('format.strike')}).getAttribute("aria-pressed")==="true"&&!document.querySelector(${jsHook('format.strike')}).disabled`,
            ),
        );
        await b.screenshot(
            '/tmp/litryn-editor-strike-' + (b.firefox ? 'firefox' : 'chrome') + '.png',
        );
        await click(hook('format.strike'));
        await projected(inStory('Hello \\strong{\\emph{world}}.'));
        await current();
        check(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.document.querySelectorAll("path[data-rule]").length===0`,
            ),
            'Removing Strike removes its stroke',
        );
        // Underline: Word's Ctrl+U over a selection on the page writes `\underline`, one Undo
        // step, its line one native rule; the pressed button takes it off again.
        await b.drag(await edge(6, false), await edge(11, true));
        await b.wait(() =>
            b.evaluate(
                `document.activeElement===document.querySelector(${jsHook('preview.frame')})&&!document.querySelector(${jsHook('format.underline')}).disabled`,
            ),
        );
        const underlineSteps = app.snapshot().steps;
        await b.key('u', ['Control']);
        await b.wait(
            () =>
                app.snapshot().projection ===
                inStory('Hello \\strong{\\emph{\\underline{world}}}.'),
        );
        await current();
        check(app.snapshot().steps === underlineSteps + 1, 'Underline is one history step');
        check(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.document.querySelectorAll("path[data-rule]").length===1`,
            ),
            'Underline paints one native line',
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('format.underline')}).getAttribute("aria-pressed")==="true"&&!document.querySelector(${jsHook('format.underline')}).disabled`,
            ),
        );
        await click(hook('format.underline'));
        await projected(inStory('Hello \\strong{\\emph{world}}.'));
        await current();
        check(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.document.querySelectorAll("path[data-rule]").length===0`,
            ),
            'Removing Underline removes its line',
        );
        // A quote is a block: Bold over a word of it writes its wrapper inside the quote, and a
        // selection in it deletes as in any paragraph.
        await click('.cm-content');
        await b.key('a', ['Control']);
        await b.type(inStory('\\quote{Quoted words.}'));
        await projected(inStory('\\quote{Quoted words.}'));
        await current();
        await b.drag(await edge(7, false), await edge(12, true));
        await b
            .wait(() => b.evaluate(`!document.querySelector(${jsHook('format.strong')}).disabled`))
            .catch(async (error) => {
                const held = await b.evaluate(
                    `[${jsWhy(`document.querySelector(${jsHook('format.strong')})`)},document.querySelector(${jsHook('status.notice')}).textContent,String(document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection)]`,
                );
                throw Error(`${error.message}: Bold stood disabled: ${JSON.stringify(held)}`);
            });
        await b.clickElement(hook('format.strong'));
        await b.wait(
            () => app.snapshot().projection === inStory('\\quote{Quoted \\strong{words}.}'),
        );
        await current();
        await b.drag(await edge(0, false), await edge(3, true));
        await b.key('Backspace');
        await projected(inStory('\\quote{ted \\strong{words}.}'));
        await current();
        // Bold over a phrase, then Enter inside it: the wrapper closes before the blank line and
        // opens again after it (LANGUAGE §12). Backspace after a space inside it deletes that
        // space, and Backspace at the later paragraph's start joins the paragraphs and the two
        // wrappers back into one, each exact and undone.
        await click('.cm-content');
        await b.key('a', ['Control']);
        await b.type(inStory('Hej med dig. Hvordan har du det?'));
        await b.wait(
            () => app.snapshot().projection === inStory('Hej med dig. Hvordan har du det?'),
        );
        await current();
        await b.drag(await edge(7, false), await edge(15, true));
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('format.strong')}).disabled`),
        );
        await click(hook('format.strong'));
        const bolded = inStory('Hej med\\strong{ dig. Hv}ordan har du det?');
        await projected(bolded);
        await current();
        // A caret at a native cell's edge, clicked where the page stands when clicked.
        const caretAt = async (position, after) => {
            const p = await b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+32)+(${after}?n(at+40):0)!==${position})continue;return{x:Number(v.getBigInt64(at+48,true))/4294967296+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296*(${after}?0.8:0.2),y:Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592};}throw Error('No native edge');})()`,
            );
            await b.clickAt(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,q=new w.DOMPoint(${p.x},${p.y}).matrixTransform(w.document.querySelector('svg.page').getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y,within:f};})`,
            );
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===true`,
                ),
            );
        };
        const broken = inStory('Hej med\\strong{ dig. H}\n\n\\strong{v}ordan har du det?');
        await caretAt(14, true);
        await b.key('Enter');
        await projected(broken);
        await current();
        const steps = app.snapshot().steps;
        await caretAt(13, true);
        await b.key('Backspace');
        await b.wait(
            () =>
                app.snapshot().projection ===
                inStory('Hej med\\strong{ dig.H}\n\n\\strong{v}ordan har du det?'),
        );
        await current();
        check(app.snapshot().steps === steps + 1, 'Backspace in the wrapper is one history step');
        await click(hook('edit.undo'));
        await projected(broken);
        await current();
        await caretAt(14, false);
        await b.key('Backspace');
        await projected(bolded);
        await current();
        await click(hook('edit.undo'));
        await projected(broken);
        await current();
        // Backspace on a wrapper's last character takes the wrapper away; the caret keeps its
        // style, so a letter typed at once is written in it again, one step with the word typed
        // after it. A caret moved away and back drops the style: the letter is plain.
        const emptied = inStory('Hej med\\strong{ dig. H}\n\nordan har du det?');
        for (const moved of [false, true]) {
            await caretAt(15, true);
            await b.key('Backspace');
            await projected(emptied);
            await current();
            if (moved) {
                await b.key('ArrowRight');
                await b.key('ArrowLeft');
            }
            await b.type('Wh');
            const typed = moved
                ? inStory('Hej med\\strong{ dig. H}\n\nWhordan har du det?')
                : inStory('Hej med\\strong{ dig. H}\n\n\\strong{Wh}ordan har du det?');
            await projected(typed);
            await current();
            await click(hook('edit.undo'));
            await projected(emptied);
            await current();
            await click(hook('edit.undo'));
            await projected(broken);
            await current();
        }
        // Typing over a selection across the break makes the two paragraphs one, holding the
        // typed text, in one wrapper; undone.
        await b.drag(await edge(13, false), await edge(15, true));
        await b.type('X');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hej med\\strong{ dig. X}ordan har du det?'),
        );
        await current();
        await click(hook('edit.undo'));
        await projected(broken);
        await current();
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                visualBoldOnOff: true,
                visualItalic: true,
                strikeShortcutOnToolbarOff: true,
                underlineKeyOnPageToolbarOff: true,
                selectionRetained: true,
                wrapperBreakDeletion: true,
                keptStyleTyping: true,
                typingAcrossWrapperBreak: true,
                source: app.snapshot().projection,
                revision: app.snapshot().revision,
                history: app.snapshot().steps,
            }),
        );
    });
} finally {
    await app.close();
}
