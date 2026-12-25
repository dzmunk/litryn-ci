// A press while what was typed before it still lands (EDITOR_APP "One keyboard owner"), each
// command's reply held 500 ms: the letters land where they were typed, the press goes to the same
// place in the text once they have, though they moved it down a line meanwhile, and what is typed
// next lands there, whenever in the edit it comes (while its command is out, between its
// publication and the next, as the next page shows). Only the last of two presses counts. Letters
// still waiting as the person goes to Source land before what they type there. In Chrome a word
// committed by the keyboard is written before the caret goes elsewhere: by a press on the page, and by one on
// a field of the editor. A drag while what was typed lands shows the page busy at once, and selects
// to where it came up, or held across the publication goes on from there, or, its pointer still, puts
// the caret; Escape gives it up, what was typed after it kept.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { openSourcePane, pause, withEditorBrowser } from './editor_browser_driver.mjs';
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
// The first paragraph is one line, all but full (2in between margins): what is typed at its end
// wraps, and the second paragraph moves.
const first = 'A line that is all but full',
    second = 'second words here';
const source = (
    one,
    two,
) => String.raw`\style(basic,font-family:"Tinos",font-size:14pt,language:"en-us")
\document(style:basic)
\paginate(text,width:2.5in,height:5in,margin:0.25in){
${one}

${two}
}
`;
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
                        `(async()=>{const s=await(await fetch('state')).json(),w=document.querySelector(${frame})?.contentWindow,p=w?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&!window.litrynEditorFrame.continuing(w)&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        // The screen point just past the inked glyph `index` of line `line` of the first page.
        const past = (line, index) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame}),w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[0];const g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink).map(g=>({x:(g.ink[0]+g.ink[2])/2,y:(g.ink[1]+g.ink[3])/2,line:Math.round(g.matrix[5]*100),right:g.ink[2]}));const lines=[...new Set(g.map(p=>p.line))].sort((a,b)=>a-b),at=lines.at(${line}),p=g.filter(p=>p.line===at).sort((a,b)=>a.x-b.x).at(${index});const m=svg.getScreenCTM(),r=f.getBoundingClientRect(),q=new w.DOMPoint(p.right,p.y).matrixTransform(m);return{x:r.x+q.x+1,y:r.y+q.y,lines:lines.length}})()`,
            );
        const press = ({ x, y }) => b.clicks(x, y, { count: 1 });
        const caret = () =>
            b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${frame}).contentWindow.litrynPreview?.observe().nativeSelection`,
                ),
            );
        const settled = async (one, two, why) => {
            try {
                await b.wait(async () => (await text()) === source(one, two));
            } catch (error) {
                const notice = await b.evaluate(
                    `document.querySelector(${jsHook('status.notice')}).textContent`,
                );
                console.error(`${why}: ${JSON.stringify([await text(), notice])}`);
                throw error;
            }
            await ready();
        };
        // The document as it was, the caret at the end of its first paragraph.
        const restart = async () => {
            await b.wait(async () => {
                if ((await text()) === source(first, second)) return true;
                await ready();
                await b.key('z', ['Control']);
                await ready();
                return false;
            });
            await ready();
            await press(await past(0, -1));
            await caret();
            await pause(600);
        };
        await b.viewport(1280, 900);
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
        const file = path.join(b.downloadDir, 'press.litryn');
        await fs.writeFile(file, source(first, second));
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await state()).document === '2');
        await ready();
        await pause(300);
        await b.evaluate(
            `(()=>{const original=window.fetch.bind(window);window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='command')await new Promise(r=>setTimeout(r,500));return response;};})()`,
        );

        // The entire burst can already be on screen when the later presses arrive.
        // Give the new second line and the original second line the same first word
        // so the fixed point is just after "second" on either publication. Observe
        // which text the pointer actually went down on, before the next reply lands.
        const added = ' second';
        for (const wait of [0, 150, 350, 480, 520, 560, 650, 900]) {
            stage = `a press ${wait} ms after typing`;
            await restart();
            const there = await past(1, 5);
            await b.evaluate(
                `(()=>{const w=document.querySelector(${frame}).contentWindow;window.pressedLength=null;w.addEventListener('pointerdown',()=>{window.pressedLength=Number(w.litrynPreview.identity.sourceLength)},{capture:true,once:true});})()`,
            );
            await b.type(added);
            await pause(wait);
            await press(there);
            await b.type('X');
            const length = await b.evaluate('window.pressedLength');
            const wrapped = length === source(first + added, second).length;
            // Firefox sends the leading space as its own key. At the paragraph's end
            // that space is written as \space until the rest of the word lands.
            assert(
                wrapped ||
                    [first, first + '\\space'].some((s) => length === source(s, second).length),
                `${stage}: unexpected source length ${length} at pointerdown`,
            );
            if (wrapped) await settled(first + added + 'X', second, stage);
            else await settled(first + added, second.replace('second', 'secondX'), stage);
            assert((await past(0, 0)).lines > there.lines, 'the second paragraph moved down');
        }

        stage = 'two presses, the last of which counts';
        await restart();
        const [early, late] = [await past(1, 5), await past(1, -1)];
        await b.type(added);
        await press(early);
        await press(late);
        await b.type('X');
        await settled(first + added, `${second}X`, stage);

        // A drag while it waits (EDITOR_APP "A press that meets pending work"): the page is busy
        // at once; released before its turn, the selection reaches the place in the text where
        // it came up; held across the publication, it goes on, then comes up at the line's end.
        const busy = () =>
            b.evaluate(
                `document.querySelector(${frame}).contentWindow.document.documentElement.getAttribute('aria-busy')==='true'`,
            );
        stage = 'a drag released while it waits selects to where it came up';
        await restart();
        let [from, to] = [await past(1, 5), await past(1, -1)];
        await b.type(added);
        await b.hold(from);
        assert(await busy(), 'the page is busy at once');
        await b.release(to, true);
        await b.type('X');
        await settled(first + added, 'secondX', stage);
        assert(!(await busy()), 'busy no longer');
        stage = 'a drag held across the publication goes on, then comes up';
        await restart();
        from = await past(1, 5);
        await b.type(added);
        await b.hold(from);
        await b.holdMove(await past(1, 8));
        await settled(first + added, second, stage);
        // Its turn has come: the first paragraph wrapped, its press went down a line with its text.
        to = await past(2, -1);
        await b.holdMove(to);
        await b.release(to);
        await b.type('X');
        await settled(first + added, 'secondX', stage);

        // Its pointer never moved: the text the publication brought under it is not where it went.
        stage = 'a press held across the publication, its pointer still, puts the caret';
        await restart();
        const still = await past(1, 5);
        await b.type(added);
        await b.hold(still);
        await settled(first + added, second, stage);
        await b.release(still);
        await b.type('X');
        await settled(first + added, second.replace('second', 'secondX'), stage);

        if (!b.firefox) {
            const compose = (word) =>
                b.call('Input.imeSetComposition', {
                    text: word,
                    selectionStart: word.length,
                    selectionEnd: word.length,
                });
            stage = 'a press interrupts preedit without writing it';
            await restart();
            const preedit = await past(1, 5);
            const composing = () =>
                b.evaluate(
                    `document.querySelector(${frame}).contentWindow.litrynPreview.observe().input.hasIntent`,
                );
            await compose('wor');
            assert(await composing());
            assert.equal(await text(), source(first, second));
            await press(preedit);
            assert(!(await composing()));
            // End the platform's cancelled preedit before composing another word.
            await compose('');
            await ready();
            assert.equal(await text(), source(first, second));
            // The keyboard must actually commit the word before leaving the field.
            const commitWord = async () => {
                await compose('wor');
                await b.call('Input.insertText', { text: 'wor' });
            };
            stage = 'a word committed, then a press in the text';
            await restart();
            const there = await past(1, 5);
            await commitWord();
            await press(there);
            await b.type('X');
            await settled(`${first}wor`, second.replace('second', 'secondX'), stage);
            stage = "a word committed, then a press on the document's name";
            await restart();
            await commitWord();
            await b.clickElement(hook('file.name'));
            await settled(`${first}wor`, second, stage);
            assert(
                await b.evaluate(
                    `document.activeElement===document.querySelector(${jsHook('file.name')})`,
                ),
                'the field the person went to keeps the keyboard',
            );
        }

        stage = 'letters still waiting as the person goes to Source and types there';
        await openSourcePane(b);
        await restart();
        await b.type(added);
        await b.clickElement('.cm-content .cm-line:last-child');
        await b.key('End', ['Control']);
        await b.type('% end');
        await b.wait(async () => (await text()) === `${source(first + added, second)}% end`);

        // Last, for the typing it keeps for recovery lets no other begin: Escape gives up a press
        // waiting with what was typed after it, which is kept, never written elsewhere.
        stage = 'Escape gives up a waiting press, and what was typed after it is kept';
        await restart();
        from = await past(1, 5);
        await b.type(added);
        await b.hold(from);
        assert(await busy(), 'the page is busy at once');
        await b.type('X');
        await b.key('Escape');
        await b.release(from);
        assert(!(await busy()), 'given up at once');
        await ready();
        const kept = await text();
        assert(
            kept.includes(`\n\n${second}\n}`) && !kept.includes('X'),
            'nothing written after it',
        );
        assert.match(
            await b.evaluate(`document.querySelector(${jsHook('status.notice')}).textContent`),
            /kept in Problems/,
        );
        console.log(
            `PASS a press while typing lands (${browser}): what was typed before it lands first, what is typed next at the same place in the text, at eight moments of an edit; the last of two presses counts; a drag waiting selects to where it came up, released or held across the publication, and Escape gives it up keeping what was typed after it; letters land before what is typed in Source${b.firefox ? '' : '; interrupted preedit writes nothing and a word committed before a press is written'}`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
