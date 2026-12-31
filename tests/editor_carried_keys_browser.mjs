// Caret keys carried (EDITOR_APP "One keyboard owner"): arrows, by word with Ctrl, Home and End,
// with and without Shift, pressed fast between typed text and deletions while each edit lands
// late (its command reply held 500 ms here), act in order at the caret each edit's page places,
// as they would have had every page been there: no key is dropped and none is refused. Ctrl+Backspace
// and a letter pressed while the editor reads the settings at the caret wait for that and then act.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { awaitPublication, pause, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
});
const source = String.raw`\style(basic,font-family:"Tinos",font-size:14pt,language:"en-us")
\document(style:basic)
\paginate(text,width:8in,height:5in){
Start here.
}
`;
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = jsHook('preview.frame');
        const story = () =>
            /\\paginate\(text[^)]*\)\{\n([^\n]*)\n\}/.exec(app.snapshot().projection)?.[1];
        await b.viewport(1280, 900);
        await b.navigate(app.url);
        await b.wait(() =>
            b.evaluate(`!!document.querySelector(${frame})?.contentWindow?.litrynPreview`),
        );
        await awaitPublication(b);
        stage = 'open';
        const file = path.join(b.downloadDir, 'carried.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(() => story() === 'Start here.');
        await awaitPublication(b);

        stage = 'a caret before the full stop';
        // The screen point just past the right ink of each glyph of the first page, in reading
        // order: past the "e" of "here" (glyph 8) the caret stands before the full stop.
        const glyphs = await b.evaluate(
            `(()=>{const f=document.querySelector(${frame}),w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[0];const g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink),c=g.map(g=>({y:(g.ink[1]+g.ink[3])/2,line:Math.round(g.matrix[5]*100),x:g.ink[0],right:g.ink[2]})).sort((a,b)=>a.line-b.line||a.x-b.x);const m=svg.getScreenCTM(),r=f.getBoundingClientRect();return c.map(p=>{const q=new w.DOMPoint(p.right,p.y).matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y}})})()`,
        );
        await b.clicks(glyphs[8].x + 1, glyphs[8].y, { count: 1 });
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${frame}).contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===true`,
            ),
        );
        await pause(200);

        stage = 'keys pressed fast while each edit lands late';
        // Every command's reply held 500 ms, and each notice the editor shows recorded.
        await b.evaluate(
            `(()=>{const original=window.fetch.bind(window);window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='command')await new Promise(r=>setTimeout(r,500));return response;};const n=document.querySelector(${jsHook('status.notice')});window.__notices=[];new MutationObserver(()=>{if(n.textContent)window.__notices.push(n.textContent)}).observe(n,{childList:true,characterData:true,subtree:true});})()`,
        );
        await b.type('ab'); // Start hereab|.
        await b.key('ArrowLeft', ['Control']); // Start |hereab.
        await b.type('X'); // Start X|hereab.
        await b.key('End'); // Start Xhereab.|
        await b.type('Y'); // Start Xhereab.Y|
        await b.key('Home'); // |Start Xhereab.Y
        await b.key('ArrowRight', ['Shift']);
        await b.key('ArrowRight', ['Shift']); // [St]art Xhereab.Y
        await b.type('Q'); // Q|art Xhereab.Y
        await b.key('ArrowRight'); // Qa|rt Xhereab.Y
        await b.key('Backspace'); // Q|rt Xhereab.Y
        await b.type('Z'); // QZ|rt Xhereab.Y
        const expected = 'QZrt Xhereab.Y';
        try {
            await b.wait(() => story() === expected);
        } catch (error) {
            throw Error(
                `${error.message}: expected ${expected}, have ${story()}; notices ${JSON.stringify(await b.evaluate('window.__notices'))}`,
            );
        }
        await awaitPublication(b);

        stage = 'a word deleted while the editor reads the settings at the caret';
        await b.key('ArrowRight'); // QZr|t Xhereab.Y
        await pause(1000);
        await b.evaluate(
            `(()=>{const original=window.fetch.bind(window);window.__readings=0;window.__reading=true;window.fetch=async(...args)=>{const response=await original(...args);if(['format-state','composition-state','paragraph-settings'].includes(String(args[0])))while(window.__reading){window.__readings++;await new Promise(r=>setTimeout(r,20));}return response;};})()`,
        );
        await b.key('ArrowRight'); // QZrt| Xhereab.Y
        await b.wait(() => b.evaluate('window.__readings>0'));
        // The space left at the paragraph's start is written \space(), and stays so before what
        // is typed there (EDITING "Literal spaces").
        await b.key('Backspace', ['Control']); // |\space()Xhereab.Y
        await b.type('We'); // We|\space()Xhereab.Y
        await pause(200);
        assert.equal(story(), expected, 'nothing lands while the reading is held');
        await b.evaluate('window.__reading=false');
        try {
            await b.wait(() => story() === 'We\\space()Xhereab.Y');
        } catch (error) {
            throw Error(
                `${error.message}: have ${story()}; notices ${JSON.stringify(await b.evaluate('window.__notices'))}`,
            );
        }
        await awaitPublication(b);
        const notices = await b.evaluate('window.__notices');
        assert.deepEqual(notices, [], 'no key refused, nothing said');
        const caret = await b.evaluate(
            `JSON.stringify(document.querySelector(${frame}).contentWindow.litrynPreview.observe().nativeSelection)`,
        );
        assert(JSON.parse(caret)?.collapsed, `the caret stands after the last key: ${caret}`);
        console.log(
            `PASS carried caret keys (${browser}): Ctrl+Left, End, Home, Shift+Right twice, Right, typed text and Backspace pressed while each edit landed 500 ms late acted in order, and Ctrl+Backspace and letters pressed during a reading after it, none refused`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
