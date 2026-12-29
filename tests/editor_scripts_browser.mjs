// Prose scripts in the running editor, through visible UI and real input only (LANGUAGE §12).
// A story typed in Source has an H2O and an m2. The 2 of H2O selected in Source, Ctrl/Cmd+= makes
// it a subscript; the last 2 selected, Type → Superscript makes it a superscript, each in one
// Undo step. Type → Subscript on that superscript's text takes its place, and chosen again leaves
// neither; Undo of both. A 4 typed on the page just after the subscript's 2 joins the subscript.
// Type → Superscript on the superscript's text removes it, and Undo brings it back. Every step
// checks the exact source bytes. A word selected on the page takes Type → Superscript too. Then a
// Lua command call shows as a Needs trust block before trust, whose button keeps its place while the
// page and its rulers come, runs once trusted, asks again after a Lua edit, and runs again after Undo.
// argv: worker, browser.
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    closeSourcePane,
    awaitPublication,
} from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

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
let stage = 'startup';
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
        const current = async () => {
            await b.wait(() => app.snapshot().preview === 'current');
            await awaitPublication(b);
        };
        const until = async (expected) => {
            try {
                await b.wait(() => app.snapshot().projection === expected);
            } catch (error) {
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(app.snapshot().projection)}`,
                );
            }
            await current();
        };
        // Select `length` characters of the story's line from byte `from`, by keyboard in Source.
        const selectInSource = async (from, length) => {
            await click('.cm-content');
            await b.key('Home', ['Control']);
            await b.key('ArrowDown');
            for (let i = 0; i < from; i++) await b.key('ArrowRight');
            for (let i = 0; i < length; i++) await b.key('ArrowRight', ['Shift']);
        };
        const menu = async (command) => {
            await click(hook('menu.edit'));
            await click(
                { superscript: hook('menu.superscript'), subscript: hook('menu.subscript') }[
                    command
                ],
            );
        };
        // A native caret edge on the page: the display position's cluster, before or after it.
        const edge = async (position, after) =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+32)+(${after}?n(at+40):0)!==${position})continue;const x=Number(v.getBigInt64(at+48,true))/4294967296+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296*(${after}?0.8:0.2),y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('No native edge');})()`,
            );
        const inStory = (text) => storySource('', text);

        stage = 'a story with H2O and m2 typed in Source';
        await click('.cm-content');
        await b.key('a', ['Control']);
        await b.type(inStory('Water is H2O and m2.'));
        await until(inStory('Water is H2O and m2.'));
        console.log(`PASS ${stage}`);

        stage = 'Ctrl/Cmd+= makes the 2 of H2O a subscript, one Undo step';
        let cursor = app.snapshot().cursor;
        await selectInSource('Water is H'.length, 1);
        await b.key('=', ['Control']);
        await until(inStory('Water is H_{2}O and m2.'));
        check(app.snapshot().cursor === cursor + 1, 'one history step');
        console.log(`PASS ${stage}`);

        stage = 'Type → Superscript makes the last 2 a superscript';
        cursor = app.snapshot().cursor;
        await selectInSource('Water is H_{2}O and m'.length, 1);
        await menu('superscript');
        await until(inStory('Water is H_{2}O and m^{2}.'));
        check(app.snapshot().cursor === cursor + 1, 'one history step');
        console.log(`PASS ${stage}`);

        stage = "Type → Subscript takes the superscript's place, off leaves neither; Undo of both";
        cursor = app.snapshot().cursor;
        await selectInSource('Water is H_{2}O and m^{'.length, 1);
        await menu('subscript');
        await until(inStory('Water is H_{2}O and m_{2}.'));
        check(app.snapshot().cursor === cursor + 1, 'one history step');
        // The 2 is still selected.
        await menu('subscript');
        await until(inStory('Water is H_{2}O and m2.'));
        check(app.snapshot().cursor === cursor + 2, 'one history step each');
        check(!app.snapshot().problems.length, JSON.stringify(app.snapshot().problems));
        for (const before of ['m_{2}.', 'm^{2}.']) {
            await click(hook('edit.undo'));
            await until(inStory('Water is H_{2}O and ' + before));
        }
        console.log(`PASS ${stage}`);

        stage = 'a 4 typed on the page after the subscript 2 joins the subscript';
        // Display text "Water is H2O and m2.": the subscript 2 is 10 to 11.
        const after = await edge(11, true);
        await b.click(after.x, after.y);
        await b.type('4');
        await until(inStory('Water is H_{24}O and m^{2}.'));
        console.log(`PASS ${stage}`);

        stage = 'Type → Superscript removes the superscript; Undo restores it';
        await selectInSource('Water is H_{24}O and m^{'.length, 1);
        await menu('superscript');
        await until(inStory('Water is H_{24}O and m2.'));
        await click(hook('edit.undo'));
        await until(inStory('Water is H_{24}O and m^{2}.'));
        stage = 'a word selected on the page, Type → Superscript';
        // Display text "Water is H24O and m2.": Water is 0 to 5.
        await b.drag(await edge(0, false), await edge(5, true));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false`,
            ),
        );
        await menu('superscript');
        await until(inStory('^{Water} is H_{24}O and m^{2}.'));
        await click(hook('edit.undo'));
        await until(inStory('Water is H_{24}O and m^{2}.'));
        console.log(`PASS ${stage}`);

        // Trust follows the Lua bytes (LANGUAGE §9): before trust each Lua call is a block
        // marked Needs trust holding its source and Export is disabled; a Lua edit asks again,
        // and Undo returns the trusted bytes and their page.
        stage = 'a Lua command call renders as a Needs trust block before trust';
        const painted = (text) =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().paragraphs?.some((p)=>p.includes(${JSON.stringify(text)}))`,
            );
        const lua = (word) =>
            `\\command(stamp){ return doc.text('${word}') }\n` + inStory('Before \\stamp after.');
        await click('.cm-content');
        await b.key('a', ['Control']);
        await b.type(lua('Stamped'));
        await until(lua('Stamped'));
        check(!app.snapshot().authorized, 'untrusted');
        await b.wait(() => painted('Needs trust'));
        check(await painted('\\stamp'), "the call's source is shown");
        check(!(await painted('Stamped')), 'nothing ran');
        check(
            await b.evaluate(
                `!document.querySelector(${jsHook('preview.stale')}).hidden && !document.querySelector(${jsHook('scripts.trust')}).hidden && document.querySelector(${jsHook('preview.retry')}).hidden && document.querySelector(${jsHook('export.controls')}).disabled`,
            ),
            'Trust offered beside the page, no retry, export disabled',
        );
        const notice = await b.evaluate(
            `(()=>{const text=document.querySelector(${jsHook('preview.stale-text')}),range=document.createRange();range.selectNodeContents(text);const word=range.getClientRects()[0];return{first:document.elementFromPoint(word.left+2,word.top+word.height/2)===text,turns:getComputedStyle(document.querySelector(${jsHook('scripts.trust')}),'::after').content!=='none'}})()`,
        );
        check(notice.first, "the notice's first letters stand clear of the rulers");
        check(!notice.turns, 'its button is not at work');
        console.log(`PASS ${stage}`);

        stage = 'Trust stays where it is as Source closes in a narrow window and the rulers follow';
        await b.viewport(800, 900);
        await b.evaluate(
            `(()=>{const trust=document.querySelector(${jsHook('scripts.trust')}),tops=window.trustTops=[];const look=()=>{const box=trust.getBoundingClientRect();if(box.width)tops.push(box.top);if(tops.length<40)requestAnimationFrame(look)};look()})()`,
        );
        check(!(await b.evaluate('window.trustTops.length')), 'Source alone is shown');
        await closeSourcePane(b);
        await b.wait(() => b.evaluate('window.trustTops.length===40'));
        const tops = await b.evaluate('[...new Set(window.trustTops)]');
        check(tops.length === 1, `it moved: ${tops}`);
        await b.viewport(1440, 900);
        await openSourcePane(b);
        console.log(`PASS ${stage}`);

        stage = 'Trust and run this document runs the call';
        await click(hook('scripts.trust'));
        await b.wait(() => app.snapshot().authorized);
        await current();
        await b.wait(() => painted('Stamped'));
        check(!(await painted('Needs trust')), 'no stand-in once trusted');
        console.log(`PASS ${stage}`);

        stage = 'an edit of the Lua body asks again; Undo runs the trusted bytes';
        await click('.cm-content');
        await b.key('Home', ['Control']);
        for (let i = 0; i < "\\command(stamp){ return doc.text('Stampe".length; i++)
            await b.key('ArrowRight');
        await b.key('ArrowRight', ['Shift']);
        await b.type('r');
        await until(lua('Stamper'));
        await b.wait(() => !app.snapshot().authorized);
        await b.wait(() => painted('Needs trust'));
        check(!(await painted('Stamper')), 'the edited Lua has not run');
        check(
            await b.evaluate(`!document.querySelector(${jsHook('scripts.trust')}).hidden`),
            'Trust offered again',
        );
        await click(hook('edit.undo'));
        await until(lua('Stamped'));
        await b.wait(() => app.snapshot().authorized);
        await b.wait(() => painted('Stamped'));
        check(!(await painted('Needs trust')), 'the trusted bytes run again');
        console.log(`PASS ${stage}`);
        check(!b.errors.length, JSON.stringify(b.errors));
        await b.screenshot(
            '/tmp/litryn-editor-scripts-' + (b.firefox ? 'firefox' : 'chrome') + '.png',
        );
        console.log(
            'PASS prose scripts: subscript and superscript made and removed from the keyboard and ' +
                "the Type menu, one in the other's place, typed into on the page",
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
