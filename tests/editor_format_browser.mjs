import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, chooseSplit } from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('tests/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await chooseSplit(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        await click('.cm-content');
        await b.key('a', ['Control']);
        const inStory = (text) => storySource('', text);
        await b.type(inStory('Hello world.'));
        const current = async () => {
            await b.wait(() => app.snapshot().preview === 'current');
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("iframe").contentWindow.litrynPreview?.isActive()',
                ),
            );
        };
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
                `(async()=>{const f=document.querySelector('iframe'),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+32)+(${after}?n(at+40):0)!==${position})continue;const x=Number(v.getBigInt64(at+48,true))/4294967296+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296*(${after}?0.8:0.2),y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('No native edge');})()`,
            );
        await b.drag(await edge(6, false), await edge(11, true));
        const revealRevision = app.snapshot().revision;
        await click('[data-command=reveal-source]');
        await b.wait(() =>
            b.evaluate('document.querySelector("#notice").textContent.includes("Exact current")'),
        );
        check(
            (await b.evaluate('window.getSelection().toString()')) === 'world',
            'Go to source selects exact projected bytes',
        );
        await click('[data-command=reveal-document]');
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("iframe").contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false',
            ),
        );
        check(app.snapshot().revision === revealRevision, 'Reveal is query-only');
        await b.wait(() => b.evaluate('!document.querySelector("[data-command=bold]").disabled'));
        await click('[data-command=bold]');
        await b.wait(() => app.snapshot().projection === inStory('Hello \\strong{world}.'));
        await current();
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("iframe").contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false',
            ),
        );
        try {
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("[data-command=bold]").getAttribute("aria-pressed")==="true"&&!document.querySelector("[data-command=bold]").disabled',
                ),
            );
        } catch (e) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    ui: await b.evaluate(
                        `({button:document.querySelector('[data-command=bold]').outerHTML,notice:document.querySelector('#notice').textContent,selected:document.querySelector('iframe').contentWindow.litrynPreview.observe().nativeSelection})`,
                    ),
                }),
            );
            throw e;
        }
        await b.screenshot(
            '/tmp/litryn-editor-bold-' + (b.firefox ? 'firefox' : 'chrome') + '.png',
        );
        await click('[data-command=bold]');
        await b.wait(() => app.snapshot().projection === inStory('Hello world.'));
        await current();
        await b.wait(() => b.evaluate('!document.querySelector("[data-command=italic]").disabled'));
        await click('[data-command=italic]');
        await b.wait(() => app.snapshot().projection === inStory('Hello \\emph{world}.'));
        await current();
        await click('.cm-content');
        await b.key('Home', ['Control']);
        await b.key('ArrowDown');
        for (let i = 0; i < String.raw`Hello \emph{`.length; i++) await b.key('ArrowRight');
        for (let i = 0; i < 'world'.length; i++) await b.key('ArrowRight', ['Shift']);
        await b.wait(() => b.evaluate('!document.querySelector("[data-command=bold]").disabled'));
        const beforeSourceFormat = app.snapshot().cursor;
        await click('[data-command=bold]');
        await b.wait(() => app.snapshot().projection === inStory('Hello \\emph{\\strong{world}}.'));
        await current();
        check(
            app.snapshot().cursor === beforeSourceFormat + 1,
            'source formatting is one shared history command',
        );
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().projection === inStory('Hello \\emph{world}.'));
        await current();
        await click('[data-command=redo]');
        await b.wait(() => app.snapshot().projection === inStory('Hello \\emph{\\strong{world}}.'));
        await current();
        // Strike: the Ctrl/Cmd+Shift+X chord applies it; Firefox must not switch the text direction.
        await click('.cm-content');
        await b.key('Home', ['Control']);
        await b.key('ArrowDown');
        for (let i = 0; i < String.raw`Hello \emph{\strong{`.length; i++) await b.key('ArrowRight');
        for (let i = 0; i < 'world'.length; i++) await b.key('ArrowRight', ['Shift']);
        await b.wait(() => b.evaluate('!document.querySelector("[data-command=strike]").disabled'));
        const direction = () =>
            b.evaluate(
                'getComputedStyle(document.querySelector(".cm-content")).direction+"/"+document.documentElement.dir+"/"+document.querySelector(".cm-content").dir',
            );
        const directionBefore = await direction();
        await b.key('X', ['Control', 'Shift']);
        await b.wait(
            () => app.snapshot().projection === inStory('Hello \\emph{\\strong{\\strike{world}}}.'),
        );
        await current();
        check(
            (await direction()) === directionBefore,
            'Strike shortcut keeps the source text direction',
        );
        check(
            await b.evaluate(
                'document.querySelector("iframe").contentWindow.document.querySelectorAll("path[data-rule]").length===1',
            ),
            'Strike paints one native stroke',
        );
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("[data-command=strike]").getAttribute("aria-pressed")==="true"&&!document.querySelector("[data-command=strike]").disabled',
            ),
        );
        await b.screenshot(
            '/tmp/litryn-editor-strike-' + (b.firefox ? 'firefox' : 'chrome') + '.png',
        );
        await click('[data-command=strike]');
        await b.wait(() => app.snapshot().projection === inStory('Hello \\emph{\\strong{world}}.'));
        await current();
        check(
            await b.evaluate(
                'document.querySelector("iframe").contentWindow.document.querySelectorAll("path[data-rule]").length===0',
            ),
            'Removing Strike removes its stroke',
        );
        // A quote is a block: Bold over a word of it writes its wrapper inside the quote, and a
        // selection in it deletes as in any paragraph.
        await click('.cm-content');
        await b.key('a', ['Control']);
        await b.type(inStory('\\quote{Quoted words.}'));
        await b.wait(() => app.snapshot().projection === inStory('\\quote{Quoted words.}'));
        await current();
        await b.drag(await edge(7, false), await edge(12, true));
        await b.wait(() => b.evaluate('!document.querySelector("[data-command=bold]").disabled'));
        await b.clickElement('[data-command=bold]');
        await b.wait(
            () => app.snapshot().projection === inStory('\\quote{Quoted \\strong{words}.}'),
        );
        await current();
        await b.drag(await edge(0, false), await edge(3, true));
        await b.key('Backspace');
        await b.wait(() => app.snapshot().projection === inStory('\\quote{ted \\strong{words}.}'));
        await current();
        // Bold over a phrase, then Enter inside it: one wrapper spans both paragraphs. Backspace
        // after a space inside it deletes that space, and Backspace at the later paragraph's start
        // joins them back, each exact and undone.
        await click('.cm-content');
        await b.key('a', ['Control']);
        await b.type(inStory('Hej med dig. Hvordan har du det?'));
        await b.wait(
            () => app.snapshot().projection === inStory('Hej med dig. Hvordan har du det?'),
        );
        await current();
        await b.drag(await edge(7, false), await edge(15, true));
        await b.wait(() => b.evaluate('!document.querySelector("[data-command=bold]").disabled'));
        await click('[data-command=bold]');
        const bolded = inStory('Hej med\\strong{ dig. Hv}ordan har du det?');
        await b.wait(() => app.snapshot().projection === bolded);
        await current();
        // A caret at a native cell's edge, clicked where the page stands when clicked.
        const caretAt = async (position, after) => {
            const p = await b.evaluate(
                `(async()=>{const f=document.querySelector('iframe'),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+32)+(${after}?n(at+40):0)!==${position})continue;return{x:Number(v.getBigInt64(at+48,true))/4294967296+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296*(${after}?0.8:0.2),y:Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592};}throw Error('No native edge');})()`,
            );
            await b.clickAt(
                `(()=>{const f=document.querySelector('iframe'),w=f.contentWindow,q=new w.DOMPoint(${p.x},${p.y}).matrixTransform(w.document.querySelector('svg.page').getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y,within:f};})`,
            );
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("iframe").contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===true',
                ),
            );
        };
        const broken = inStory('Hej med\\strong{ dig. H\n\nv}ordan har du det?');
        await caretAt(14, true);
        await b.key('Enter');
        await b.wait(() => app.snapshot().projection === broken);
        await current();
        const steps = app.snapshot().steps;
        await caretAt(13, true);
        await b.key('Backspace');
        await b.wait(
            () =>
                app.snapshot().projection ===
                inStory('Hej med\\strong{ dig.H\n\nv}ordan har du det?'),
        );
        await current();
        check(app.snapshot().steps === steps + 1, 'Backspace in the wrapper is one history step');
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().projection === broken);
        await current();
        await caretAt(14, false);
        await b.key('Backspace');
        await b.wait(() => app.snapshot().projection === bolded);
        await current();
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().projection === broken);
        await current();
        // Typing over a selection across the break makes the two paragraphs one, holding the
        // typed text, in the wrapper; undone.
        await b.drag(await edge(13, false), await edge(15, true));
        await b.type('X');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hej med\\strong{ dig. X}ordan har du det?'),
        );
        await current();
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().projection === broken);
        await current();
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                visualBoldOnOff: true,
                visualItalic: true,
                strikeShortcutOnToolbarOff: true,
                selectionRetained: true,
                wrapperBreakDeletion: true,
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
