// One keyboard owner (EDITOR_APP "One keyboard owner"): while edits land, the page's input
// field keeps the keyboard. A phone's on-screen keyboard closes whenever its field loses focus or
// is disabled, so typing fast while each edit lands late (its command reply held 500 ms here)
// must move no focus and disable nothing: the field sees no focus, blur or `disabled` change, the
// editor's own document takes no focus, and every character lands in order. In Chrome the page is
// a touch phone's (touch and mobile emulation), and a word is composed as an Android keyboard
// composes it (keydown `Unidentified`/229, the word through composition updates, replaced whole by
// an autocorrection, committed before the space) while the edit before it lands: it stays one
// composition and lands after that edit. Its Backspace (key 229, then `beforeinput`
// `deleteContentBackward`), twice while an edit lands, and its word deletion (`deleteWordBackward`)
// delete as the page's own keys do; in Firefox, Word's Ctrl+Backspace deletes a word.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { pause, withEditorBrowser } from './editor_browser_driver.mjs';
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
Start.
}
`;
const typed = ' quick brown foxes jumped over1';
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = jsHook('preview.frame');
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const text = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${frame})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        if (!b.firefox) {
            await b.call('Emulation.setTouchEmulationEnabled', {
                enabled: true,
                maxTouchPoints: 5,
            });
            await b.call('Emulation.setDeviceMetricsOverride', {
                width: 1280,
                height: 900,
                deviceScaleFactor: 1,
                mobile: true,
            });
        } else await b.viewport(1280, 900);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `!!document.querySelector(${frame})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await ready();
        stage = 'open';
        const file = path.join(b.downloadDir, 'keyboard.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await state()).document === '2');
        await ready();
        await pause(300);

        stage = 'a caret after "Start"';
        // The screen point of each inked glyph of the first page, in reading order.
        const glyphs = await b.evaluate(
            `(()=>{const f=document.querySelector(${frame}),w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[0];const g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink),c=g.map(g=>({x:(g.ink[0]+g.ink[2])/2,y:(g.ink[1]+g.ink[3])/2,line:Math.round(g.matrix[5]*100),right:g.ink[2]})).sort((a,b)=>a.line-b.line||a.x-b.x);const m=svg.getScreenCTM(),r=f.getBoundingClientRect();return c.map(p=>{const q=new w.DOMPoint(p.right,p.y).matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y}})})()`,
        );
        // Just past the "t" of "Start" (glyph 4): the caret goes before the full stop.
        await b.clicks(glyphs[4].x + 1, glyphs[4].y, { count: 1 });
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${frame}).contentWindow.litrynPreview?.observe().nativeSelection`,
            ),
        );
        await pause(200);

        stage = 'watching the keyboard owner';
        // Each focus, blur and `disabled` change of the page's field, and any element of the
        // editor's own document that takes focus; the field itself, to see that it stays.
        const sinkKind = await b.evaluate(
            `(()=>{const w=document.querySelector(${frame}).contentWindow,d=w.document,s=d.activeElement;w.__owner={sink:s,changes:[],compositions:[]};for(const t of ['focus','blur'])s.addEventListener(t,()=>w.__owner.changes.push(t));w.addEventListener('blur',()=>w.__owner.changes.push('window-blur'));new w.MutationObserver(r=>r.forEach(m=>w.__owner.changes.push('attribute '+m.attributeName))).observe(s,{attributes:true,attributeFilter:['disabled']});for(const t of ['compositionstart','compositionend'])(s.editContext??s).addEventListener(t,e=>w.__owner.compositions.push(t+':'+e.data));window.__parentFocus=[];document.addEventListener('focusin',e=>{if(e.target!==document.querySelector(${frame}))window.__parentFocus.push(e.target.outerHTML.slice(0,80))});return s.editContext?'EditContext':s.localName})()`,
        );
        // Every command's reply held 500 ms: each edit lands late, while the next keys arrive.
        await b.evaluate(
            `(()=>{const original=window.fetch.bind(window);window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='command')await new Promise(r=>setTimeout(r,500));return response;};})()`,
        );
        const owner = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${frame}).contentWindow;return{changes:w.__owner.changes,compositions:w.__owner.compositions,same:w.document.activeElement===w.__owner.sink&&w.document.hasFocus(),disabled:!!w.__owner.sink.disabled,parent:window.__parentFocus}})()`,
            );

        // A key as an Android keyboard sends it: named none (Unidentified, 229), its input
        // (`input`) between its press and its release.
        // A deletion is its press's editing command (`deleteBackward`, `deleteWordBackward`):
        // the page sees key 229, then `beforeinput` `deleteContentBackward` or
        // `deleteWordBackward`, as Gboard's Backspace and its swipe sends them.
        const key229 = async (input = async () => {}, commands = []) => {
            const key = (type) =>
                b.call('Input.dispatchKeyEvent', {
                    type,
                    key: 'Unidentified',
                    code: '',
                    windowsVirtualKeyCode: 229,
                    nativeVirtualKeyCode: 229,
                    ...(type === 'rawKeyDown' && commands.length ? { commands } : {}),
                });
            await key('rawKeyDown');
            await input();
            await key('keyUp');
        };
        const insert = (text) => () => b.call('Input.insertText', { text });
        stage = `typing ${typed.length} characters fast`;
        // Firefox: a key pressed and released for each; Chrome: each as an Android keyboard
        // types a character it does not compose (key 229, then its text).
        if (b.firefox) await b.type(typed);
        else for (const character of typed) await key229(insert(character));
        // Midway, the field still holds the keyboard while the edits land.
        const midway = await owner();
        await b.wait(async () => (await text()).includes(`Start${typed}.`));
        await ready();
        const after = await owner();
        console.log(`MEASURES ${browser} ${JSON.stringify({ sinkKind, midway, after })}`);
        for (const seen of [midway, after]) {
            assert.deepEqual(seen.changes, [], 'no focus, blur or disabled change on the field');
            assert.deepEqual(seen.parent, [], "the editor's own document takes no focus");
            assert(seen.same && !seen.disabled, 'the field keeps the keyboard');
        }

        if (!b.firefox) {
            stage = 'a word composed as an Android keyboard composes it, across an edit landing';
            const compose = (word) =>
                key229(() =>
                    b.call('Input.imeSetComposition', {
                        text: word,
                        selectionStart: word.length,
                        selectionEnd: word.length,
                    }),
                );
            // A space typed lands late; the next word is composed meanwhile, misspelt, then
            // replaced whole by the keyboard's correction and committed.
            await key229(insert(' '));
            for (const part of ['w', 'wr', 'wro', 'wrol', 'wrold']) await compose(part);
            await compose('world');
            await key229(insert('world'));
            await b.wait(async () => (await text()).includes(`Start${typed} world.`));
            await ready();
            const composed = await owner();
            console.log(`MEASURES ${browser} composition ${JSON.stringify(composed)}`);
            assert.deepEqual(composed.changes, [], 'no focus, blur or disabled change');
            assert.deepEqual(composed.parent, [], "the editor's own document takes no focus");
            assert.deepEqual(
                composed.compositions.map((c) => c.split(':')[0]),
                ['compositionstart', 'compositionend'],
                'one composition',
            );
            assert.equal(composed.compositions[1], 'compositionend:world', 'corrected whole');

            stage = "an Android keyboard's Backspace, twice fast, then its word deletion";
            // Two Backspaces as Gboard sends them, the second while the first lands late (the
            // continuation takes it), then a word deleted whole once the caret is shown.
            await key229(undefined, ['deleteBackward']);
            await key229(undefined, ['deleteBackward']);
            await b.wait(async () => (await text()).includes(`Start${typed} wor.`));
            await ready();
            await key229(undefined, ['deleteWordBackward']);
            await b.wait(async () => (await text()).includes(`Start${typed} .`));
            await ready();
            const deleted = await owner();
            console.log(`MEASURES ${browser} deletion ${JSON.stringify(deleted)}`);
            assert.deepEqual(deleted.changes, [], 'no focus, blur or disabled change');
            assert.deepEqual(deleted.parent, [], "the editor's own document takes no focus");
            assert(deleted.same && !deleted.disabled, 'the field keeps the keyboard');
        } else {
            stage = "Word's Ctrl+Backspace deletes the word before the caret";
            await b.key('Backspace', ['Control']);
            await b.wait(async () =>
                (await text()).includes(`Start${typed.slice(0, -'over1'.length)}.`),
            );
            await ready();
        }
        console.log(
            `PASS one keyboard owner (${browser}, ${sinkKind}): ${typed.length} characters typed while each edit landed 500 ms late, no focus, blur or disabled change${b.firefox ? '; Ctrl+Backspace deleted a word' : "; a composed word stayed one composition across an edit; an Android keyboard's Backspace and word deletion deleted"}`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
