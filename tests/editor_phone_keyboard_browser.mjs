// A phone's keyboard (EDITOR_APP "The field's text"): it composes a word, ends it with a space,
// corrects it, and deletes with Backspace, in whatever order its events come, and typing goes on
// after each. In Chrome the page is a touch phone's and every key is an Android keyboard's (keydown
// `Unidentified`/229, then its text or composition): a word committed with its space in one key,
// the page's frame map arriving while it is composed; a space key pressed inside a composition, the
// word then sent again whole (Samsung Keyboard's order); an autocorrection on space; a space with
// no composition; Backspace once and three times after a space; a correction of the word before the
// caret through the field (the keyboard composing it again); a deletion the keyboard makes in the
// field itself; and a tap that empties the field. The field holds exactly the text typed at the
// caret since it was placed, so the keyboard's idea of the text before the caret is the page's. In
// Firefox, a word, a space and Backspace once and three times with keys, typing going on after
// each.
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

        // What the source's text line reads, the field's text, and the adapter's state.
        const line = async () => (await text()).split('\n')[3];
        const field = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${frame}).contentWindow,s=w.document.activeElement;return{text:s.editContext?s.editContext.text:null,input:w.litrynPreview.observe().input}})()`,
            );
        const shows = async (expected, held) => {
            await b
                .wait(async () => (await line()) === expected)
                .catch(async (error) => {
                    const now = await line().catch((e) => String(e));
                    const seen = await field().catch((e) => String(e));
                    throw Error(
                        `${stage}: the line reads ${JSON.stringify(now)}, expected ${JSON.stringify(expected)}; the field ${JSON.stringify(seen)}`,
                        { cause: error },
                    );
                });
            await ready();
            const seen = await field();
            if (held !== undefined && seen.text !== null)
                assert.equal(seen.text, held, `the field holds what was typed (${stage})`);
            assert.notEqual(seen.input.state, 'COMPOSING', `no composition left open (${stage})`);
        };
        if (b.firefox) {
            stage = 'a word and a space, then Backspace once and three times';
            await b.type(' Hello ');
            await shows('Start Hello .');
            await b.key('Backspace');
            await shows('Start Hello.');
            for (let i = 0; i < 3; ++i) await b.key('Backspace');
            await shows('Start He.');
            await b.type('llo world');
            await shows('Start Hello world.');
        } else {
            // A key as an Android keyboard sends it: named none (Unidentified, 229), then its
            // text, its composition, or its editing command (`deleteBackward`: Gboard's
            // Backspace).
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
            const insert =
                (...texts) =>
                async () => {
                    for (const t of texts) await b.call('Input.insertText', { text: t });
                };
            // The composition's text, replacing the field's text from `from` to `to` when given
            // (a keyboard composing again a word before the caret).
            const compose = (t, from, to) =>
                key229(() =>
                    b.call('Input.imeSetComposition', {
                        text: t,
                        selectionStart: t.length,
                        selectionEnd: t.length,
                        ...(from === undefined
                            ? {}
                            : { replacementStart: from, replacementEnd: to }),
                    }),
                );
            const spell = async (word) => {
                for (let i = 1; i <= word.length; ++i) await compose(word.slice(0, i));
            };
            const backspace = () => key229(undefined, ['deleteBackward']);

            stage = 'a space with no composition';
            await key229(insert(' '));
            await shows('Start .', ' ');

            stage = 'a word committed with its space in one key';
            await spell('Hel');
            // The page's frame map, which follows the page's graph read after the page shows,
            // arriving while a word is composed: the composition goes on at the same caret.
            await b.evaluate(
                `(()=>{const p=document.querySelector(${frame}).contentWindow.litrynPreview;p.setFrameMap(p.publication,[],()=>{})})()`,
            );
            await compose('Hell');
            await compose('Hello');
            await key229(insert('Hello', ' '));
            await shows('Start Hello .', ' Hello ');

            stage = 'a space key inside a composition, the word then sent again whole';
            await spell('big');
            await b.call('Input.dispatchKeyEvent', {
                type: 'keyDown',
                key: ' ',
                code: 'Space',
                text: ' ',
                windowsVirtualKeyCode: 32,
            });
            await b.call('Input.dispatchKeyEvent', {
                type: 'keyUp',
                key: ' ',
                code: 'Space',
                windowsVirtualKeyCode: 32,
            });
            await key229(insert('big'));
            await shows('Start Hello big .', ' Hello big ');

            stage = 'an autocorrection on space';
            await spell('teh');
            await key229(insert('the', ' '));
            await shows('Start Hello big the .', ' Hello big the ');

            stage = 'Backspace once after a space, then three times';
            await backspace();
            await shows('Start Hello big the.', ' Hello big the');
            for (let i = 0; i < 3; ++i) await backspace();
            await shows('Start Hello big .', ' Hello big ');

            stage = 'the word before the caret corrected through the field';
            await compose('big', 7, 10);
            await compose('bag', 7, 10);
            await key229(insert('bag'));
            await shows('Start Hello bag .', ' Hello bag ');

            stage = 'a deletion the keyboard makes in the field';
            await compose('g ', 9, 11);
            await compose('', 9, 11);
            await key229(insert(''));
            await shows('Start Hello ba.', ' Hello ba');

            stage = 'typing goes on';
            await key229(insert('d'));
            await shows('Start Hello bad.', ' Hello bad');
            await key229(insert(' '));
            await spell('day');
            await key229(insert('day', ' '));
            await shows('Start Hello bad day .', ' Hello bad day ');

            stage = 'a tap empties the field';
            // Just past the "S": the field holds nothing typed there yet.
            await b.clicks(glyphs[0].x + 1, glyphs[0].y, { count: 1 });
            await b.wait(async () => (await field()).text === '');
            await key229(insert('x'));
            await shows('Sxtart Hello bad day .', 'x');
        }
        console.log(
            `PASS a phone's keyboard (${browser}): ${b.firefox ? 'a word, a space and Backspace once and three times with keys' : 'space after, inside and with no composition, an autocorrection, Backspace once and three times, a correction and a deletion through the field, and a tap emptying it'}; typing went on after each`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
