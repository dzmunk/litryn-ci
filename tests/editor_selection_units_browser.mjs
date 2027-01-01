// Selection by clicks and keys on page text (EDITOR_APP "Selection by unit"): a double
// click selects a word, a triple click a paragraph, a Ctrl+click a sentence; a drag from a double
// click and a Shift+click after one extend by words; Ctrl+Shift+Left/Right extend by words,
// Ctrl+Up and Ctrl+Shift+Down by paragraphs, Shift+End to the line's end and Ctrl+A takes the
// story's text; the keys by paragraphs and to the story's ends stop in its empty paragraphs and
// leave it for no other story. The units are the native cells' (UAX29 words and sentences, the story's
// paragraphs), never browser geometry: a hyphenated word broken across lines is one word, Greek
// text segments as Latin does and a turned group's text selects as upright text does. Each
// selection is proved by typing over it: the source shows exactly the text it replaced.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { NEAR, withEditorBrowser } from './editor_browser_driver.mjs';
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
const lead = 'First sentence here. Second sentence follows it! Third one?';
const source = String.raw`\style(basic,font-family:"Tinos",font-size:12pt,language:"en-us",hyphenate:true)
\document(style:basic)
\story(lead,through:[lead-box]){${lead}

A second paragraph stands below.}
\story(thin,through:[thin-box]){Unquestionably comprehensively}
\story(greek,through:[greek-box]){Καλημέρα κόσμε. Δεύτερη πρόταση εδώ.}
\story(turned,through:[turned-box]){Turned words stand here. More follows.}
\page(one,width:6in,height:3in){
  \frame(lead-box,x:0.5in,y:0.5in,width:5in,height:1.5in)
}
\page(two,width:6in,height:3in){
  \frame(thin-box,x:0.5in,y:0.5in,width:0.9in,height:2in)
}
\page(three,width:6in,height:3in){
  \frame(greek-box,x:0.5in,y:0.5in,width:5in,height:1in)
}
\page(four,width:6in,height:3in){
  \group(x:1in,y:1.5in,rotation:-12deg){\frame(turned-box,x:0in,y:0in,width:4in,height:1in)}
}
`;
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const text = async () => Buffer.from((await state()).source, 'base64').toString();
        // The page shows the current revision, every page of it exact: no completion of pages left
        // pending then brings another publication between a journey's presses.
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&!p.pendingNear(${NEAR})&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        // The screen point of each inked glyph of a page, in reading order: by line, then along
        // it. A turned group's glyphs stand in its own upright space, turned by its transform.
        const glyphs = (page, turned = false) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[${page}];svg.scrollIntoView({block:'center'});const g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===${page}&&g.ink),c0=g.map(g=>({x:(g.ink[0]+g.ink[2])/2,y:(g.ink[1]+g.ink[3])/2,line:Math.round(g.matrix[5]*100)}));const c=c0.sort((a,b)=>a.line-b.line||a.x-b.x);const m=(${turned}?svg.querySelector('g[data-scope][transform]'):svg).getScreenCTM(),r=f.getBoundingClientRect();return c.map(p=>{const q=new w.DOMPoint(p.x,p.y).matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y,line:p.line}})})()`,
            );
        const caret = () =>
            b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
        // Typing over the selection: the source then holds `expected`; Undo restores it.
        const replaced = async (expected) => {
            const before = await text();
            await b.type('#');
            await b.wait(async () => (await text()) !== before);
            const after = await text();
            assert.equal(after, source.replace(expected[0], expected[1]), stage);
            await ready();
            await b.reveal(hook('edit.undo'));
            await b.clickElement(hook('edit.undo'));
            await b.wait(async () => (await text()) === source);
            await ready();
        };
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await ready();
        stage = 'open';
        const file = path.join(b.downloadDir, 'selection-units.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await state()).document === '2');
        await ready();
        const ctrl = process.platform === 'darwin' ? 'Meta' : 'Control';

        // "First"(0-4) "sentence"(5-12) "here."(13-17) "Second"(18-23) "sentence"(24-31).
        let g = await glyphs(0);
        assert(g.length >= lead.replace(/ /g, '').length);
        stage = 'a double click selects a word';
        await b.clicks(g[7].x, g[7].y, { count: 2 });
        await caret();
        await replaced([lead, lead.replace('sentence', '#')]);
        stage = 'a Ctrl+click selects a sentence, with the spaces after it';
        g = await glyphs(0);
        await b.clicks(g[20].x, g[20].y, { modifiers: [ctrl] });
        await caret();
        await replaced([lead, lead.replace('Second sentence follows it! ', '#')]);
        stage = 'a triple click selects a paragraph';
        g = await glyphs(0);
        await b.clicks(g[3].x, g[3].y, { count: 3 });
        await caret();
        await replaced([lead, '#']);
        stage = 'a drag from a double click extends by words';
        g = await glyphs(0);
        await b.clicks(g[7].x, g[7].y, { count: 2, to: g[20] });
        await caret();
        await replaced([lead, lead.replace('sentence here. Second', '#')]);
        stage = 'a Shift+click after a double click extends by words';
        g = await glyphs(0);
        await b.clicks(g[7].x, g[7].y, { count: 2 });
        await caret();
        await b.clicks(g[27].x, g[27].y, { modifiers: ['Shift'] });
        await replaced([lead, lead.replace('sentence here. Second sentence', '#')]);
        stage = 'Ctrl+Up goes to the paragraph start, Ctrl+Shift+Right extends by words';
        g = await glyphs(0);
        await b.clicks(g[7].x, g[7].y);
        await caret();
        await b.key('ArrowUp', [ctrl]);
        await b.key('ArrowRight', [ctrl, 'Shift']);
        await b.key('ArrowRight', [ctrl, 'Shift']);
        await replaced([lead, lead.replace('First sentence', '#')]);
        stage = 'Ctrl+Shift+Down extends to the paragraph end';
        g = await glyphs(0);
        await b.clicks(g[7].x, g[7].y);
        await caret();
        await b.key('ArrowUp', [ctrl]);
        await b.key('ArrowDown', [ctrl, 'Shift']);
        await replaced([lead, '#']);
        stage = 'Shift+End extends to the line end';
        g = await glyphs(0);
        await b.clicks(g[13].x - 3, g[13].y);
        await caret();
        await b.key('End', ['Shift']);
        await replaced([lead, lead.slice(0, lead.indexOf('here.')) + '#']);
        stage = "Ctrl+A selects the story's text";
        g = await glyphs(0);
        await b.clicks(g[7].x, g[7].y);
        await caret();
        await b.key('a', [ctrl]);
        await replaced([`{${lead}\n\nA second paragraph stands below.}`, '{#}']);
        stage = 'keys by paragraphs and to the ends stop in empty paragraphs, and in their story';
        g = await glyphs(0);
        await b.clicks(g[7].x, g[7].y);
        await caret();
        const second = 'A second paragraph stands below.';
        const holds = async (words) => {
            const expected = source.replace(`${lead}\n\n${second}`, words.join('\n\n'));
            await b
                .wait(async () => (await text()) === expected)
                .catch(async () => assert.equal(await text(), expected, stage));
            await ready();
        };
        const keys = async (...list) => {
            for (const [key, ...held] of list) await b.key(key, held);
        };
        await keys(['End', ctrl], ['Enter'], ['Home', ctrl], ['Enter']);
        await holds(['\\blankline', lead, second, '\\blankline']);
        // At the first word: up is the empty paragraph above it, and there is none before that.
        await keys(['ArrowUp', ctrl], ['ArrowUp', ctrl]);
        await b.type('1');
        await holds(['1', lead, second, '\\blankline']);
        // Down goes through every paragraph to the last, an empty one, and stays there.
        for (let n = 0; n < 5; ++n) await b.key('ArrowDown', [ctrl]);
        await b.type('2');
        await holds(['1', lead, second, '2']);
        await keys(['Backspace'], ['Home', ctrl], ['Delete']);
        await holds(['\\blankline', lead, second, '\\blankline']);
        await b.key('End', [ctrl]);
        await b.type('2');
        await holds(['\\blankline', lead, second, '2']);
        await keys(['Backspace'], ['a', ctrl]);
        await b.type('#');
        await holds(['#']);
        for (let n = 0; n < 20 && (await text()) !== source; ++n) {
            await b.key('z', [ctrl]);
            await ready();
        }
        assert.equal(await text(), source, `${stage}: undone`);

        stage = 'a hyphenated word broken across lines is one word';
        g = await glyphs(1);
        assert(new Set(g.map((p) => p.line)).size >= 2, 'the thin frame has several lines');
        assert((await state()).usage.automaticBreaks > 0, 'a word is hyphenated');
        await b.clicks(g[1].x, g[1].y, { count: 2 });
        await caret();
        await replaced(['{Unquestionably comprehensively}', '{# comprehensively}']);

        stage = 'Greek text: a double click selects a word, a Ctrl+click a sentence';
        // "Καλημέρα"(0-7) "κόσμε."(8-13) "Δεύτερη"(14-20).
        g = await glyphs(2);
        await b.clicks(g[2].x, g[2].y, { count: 2 });
        await caret();
        await replaced(['{Καλημέρα κόσμε.', '{# κόσμε.']);
        g = await glyphs(2);
        await b.clicks(g[16].x, g[16].y, { modifiers: [ctrl] });
        await caret();
        await replaced(['Δεύτερη πρόταση εδώ.}', '#}']);

        stage = 'a turned group: a double click, a Ctrl+click and a triple click';
        // "Turned"(0-5) "words"(6-10).
        const turned = 'Turned words stand here. More follows.';
        g = await glyphs(3, true);
        await b.clicks(g[8].x, g[8].y, { count: 2 });
        await caret();
        await replaced([turned, turned.replace('words', '#')]);
        g = await glyphs(3, true);
        await b.clicks(g[2].x, g[2].y, { modifiers: [ctrl] });
        await caret();
        await replaced([turned, '#More follows.']);
        g = await glyphs(3, true);
        await b.clicks(g[2].x, g[2].y, { count: 3 });
        await caret();
        await replaced([`{${turned}}`, '{#}']);
        console.log(
            `PASS selection by unit (${browser}): words, sentences and paragraphs by click, drag, Shift+click and keys, across a hyphen, in Greek and in a turned group`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
