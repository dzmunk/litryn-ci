// Undo and Redo always leave a caret (EDITING "Undo and Redo"), in a justified paragraph with
// protrusion, glyph scaling, word spacing, a non-breaking space and a footnote, beside a scene
// break's `\space(em)` atoms and after a quote's `\newline`. A deletion and a letter typed on the
// page, each undone and redone: Undo puts the page's caret where it stood before the edit, Redo
// where the edit left it, the caret visible and the keyboard on the page, for Ctrl+Z on the page
// and for Edit › Undo pressed while the page held the caret; the source pane's selection takes the
// same place without the keyboard. So does Ctrl+Z pressed again while the page of the step before
// is on its way. Undo and Redo pressed one straight after another go in the order pressed, however
// long the first is in being answered, on the page and in the source pane. Pressed in the source
// pane, Undo keeps the keyboard there with the restored place selected, what is typed before its
// answer comes going on from that place, and the page's caret moves there too: F6 to the page and a
// letter typed lands at that place. Enter before a text's first command, at a list item's end and
// at a paragraph's end, undone: the caret stands where Enter was pressed. A selection typed over
// comes back with Undo, on the page and, its moving end first, in the source pane. What is typed,
// undone and set on the page and in the source pane before any of it is answered leaves the document
// it leaves when each thing is waited for.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { openSourcePane, pageDrawn, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { pageCaret, samePlace } from './editor_page_caret.mjs';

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
// The settings of a justified book page, as LuaLaTeX with microtype sets one.
const source = String.raw`\document(width: 6in, height: 9in, margin: 0.75in, font-size: 12pt,
  leading: 14.4pt, language: "en-US", align: justify, first-indent: 18pt,
  word-spacing: (min: 67%, max: 150%), glyph-scaling: (min: 98%, max: 102%), protrusion: true,
  orphans: 2, widows: 2)
\style(scene-break, align: center, first-indent: 0pt, space-before: 6pt, space-after: 6pt)
\style(for: \quote, start-indent: 30pt, end-indent: 30pt, first-indent: 0pt)
\paginate(story){“You will want the fourth box,” said Mrs.\nobreak{ }Halvorsen, who had kept the key for thirty-one years and the catalogue for nearly as long. “Everyone wants the fourth box. To be honest, I have never understood why.” She lifted its lid with two fingers, as though it might still be warm, and set it on the long table under the window.\footnote{The catalogue lists her only as “E.\nobreak{ }Marsh, typist.”}

\block(scene-break){*\space(em)*\space(em)*}

\quote{Do not throw these out,\newline“They prove it very carefully.”}
}
`;
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const bytes = async () => Buffer.from((await state()).source, 'base64').toString();
        // A current publication can still be carrying a press or a caret key. Its
        // previous caret may already be visible and focused while that move waits.
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),w=document.querySelector(${jsHook('preview.frame')})?.contentWindow,p=w?.litrynPreview;return s.preview==='current'&&p?.isActive()&&!window.litrynEditorFrame.continuing(w)&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        const until = async (expected) => {
            try {
                await b.wait(async () => (await bytes()) === expected);
            } catch (error) {
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await bytes())}`,
                );
            }
            await ready();
        };
        const view = `document.querySelector('.cm-content').cmTile.root.view`;
        // The page's caret: where it stands on its page, whether it is inside the frame's
        // viewport, and whether the page holds the keyboard; and the source pane's selection.
        // `drawn`: read in the page's own next frame, by when a caret placed before is revealed
        // (EDITOR_APP "Adoption and presentation").
        const caret = (drawn = false) =>
            b.evaluate(
                `(async()=>{${drawn ? `await ${pageDrawn};` : ''}const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=f.contentDocument,c=d.querySelector('[data-native-edit=caret]'),v=${view},m=v.state.selection.main;if(!c||!w.litrynPreview.observe().nativeSelection)return{shown:false,source:[m.from,m.to],sourceFocused:v.hasFocus};const r=c.getBoundingClientRect();return{shown:true,line:${pageCaret}(w).line,visible:r.height>0&&r.top>=-0.5&&r.bottom<=f.clientHeight+0.5&&r.left>=-0.5&&r.right<=f.clientWidth+0.5,onPage:document.activeElement===f&&d.hasFocus()&&d.activeElement?.getAttribute('aria-label')==='Committed native text input',source:[m.from,m.to],sourceFocused:v.hasFocus};})()`,
            );
        // A caret placed by the edit or the history step that just landed.
        const placed = async () => {
            await ready();
            await b.wait(async () => (await caret()).shown);
            return caret(true);
        };
        const same = (a, c, what) =>
            assert(
                a.shown && c.shown && samePlace(a.line, c.line),
                `${stage}: ${what}: ${JSON.stringify({ have: a, want: c })}`,
            );
        const onPage = (c, what) => {
            assert(c.visible, `${stage}: ${what}: the caret is in view: ${JSON.stringify(c)}`);
            assert(
                c.onPage && !c.sourceFocused,
                `${stage}: ${what}: the page keeps the keyboard: ${JSON.stringify(c)}`,
            );
        };
        // The page's text lines (glyphs with ink by baseline, top to bottom, the footnote's last),
        // and a click just inside a glyph's left edge: the caret before it.
        const placeBefore = (pick) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===0&&g.ink),ys=[...new Set(g.map(g=>Math.round(g.matrix[5]*100)))].sort((a,b)=>a-b),lines=ys.map(y=>g.filter(g=>Math.round(g.matrix[5]*100)===y).sort((a,b)=>a.ink[0]-b.ink[0])),l=(${pick})(lines),svg=w.document.querySelectorAll('svg.page')[0],q=svg.createSVGPoint();q.x=l.ink[0]+(l.ink[2]-l.ink[0])*0.2;q.y=(l.ink[1]+l.ink[3])/2;const s=q.matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+s.x,y:r.y+s.y}})()`,
            );
        const clickBefore = async (pick) => {
            const p = await placeBefore(pick);
            await b.click(p.x, p.y);
            await ready();
            await b.wait(async () => (await caret()).onPage);
            return caret(true);
        };
        const undoKey = () => b.key('z', ['Control']);
        const redoKey = () => b.key('y', ['Control']);
        const pressed = async (selector) => {
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${JSON.stringify(selector)}).disabled`),
            );
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        const undoMenu = () => pressed(hook('edit.undo'));
        const redoMenu = () => pressed(hook('edit.redo'));

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `!!document.querySelector(".cm-content")&&!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await ready();
        const file = path.join(b.downloadDir, 'history-caret.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until(source);
        await openSourcePane(b);
        await ready();

        // An edit at a place on the page, undone and redone with `undo` and `redo`: Undo puts the
        // caret back where it stood, Redo where the edit left it; the page keeps the keyboard and
        // the source pane selects the same place. Then a letter typed after Undo lands there.
        const roundTrip = async (name, pick, edit, undo, redo) => {
            stage = name;
            const before = await clickBefore(pick);
            await edit();
            await b.wait(async () => (await bytes()) !== source);
            const edited = await bytes();
            const after = await placed();
            onPage(after, 'the edit');
            await undo();
            await until(source);
            const undone = await placed();
            same(undone, before, 'Undo puts the caret where it stood before the edit');
            onPage(undone, 'Undo');
            await redo();
            await until(edited);
            const redone = await placed();
            same(redone, after, 'Redo puts the caret where the edit left it');
            onPage(redone, 'Redo');
            await undo();
            await until(source);
            const back = await placed();
            same(back, before, 'Undo again');
            onPage(back, 'Undo again');
            // The source pane took the same place, without the keyboard: a letter typed on the
            // page lands at its selection.
            const at = back.source[1];
            await b.type('#');
            await until(source.slice(0, at) + '#' + source.slice(at));
            await undoKey();
            await until(source);
            await ready();
        };
        const deletion = () => b.key('Backspace');
        const typing = () => b.type('Q');
        // The justified paragraph's second line, a word's middle.
        const paragraph = '(l)=>l[1][Math.floor(l[1].length/2)]';
        // The scene break: the line of three stars, its middle one, after a `\space(em)`.
        const sceneBreak = '(l)=>l.find(l=>l.length===3)[1]';
        // The quote's second line, its first glyph, after the `\newline`.
        const afterNewline = '(l)=>l[l.findIndex(l=>l.length===3)+2][0]';
        for (const [name, pick] of [
            ['the justified paragraph', paragraph],
            ['a scene break', sceneBreak],
            ['after a forced line break', afterNewline],
        ]) {
            await roundTrip(
                `${name}: deletion, Ctrl+Z and Ctrl+Y`,
                pick,
                deletion,
                undoKey,
                redoKey,
            );
            await roundTrip(`${name}: typing, Ctrl+Z and Ctrl+Y`, pick, typing, undoKey, redoKey);
        }
        await roundTrip(
            'the justified paragraph: deletion, Edit › Undo and Redo',
            paragraph,
            deletion,
            undoMenu,
            redoMenu,
        );
        await roundTrip(
            'the justified paragraph: typing, Edit › Undo and Redo',
            paragraph,
            typing,
            undoMenu,
            redoMenu,
        );

        stage = 'Ctrl+Z pressed again before the first one shows its page';
        for (let round = 1; round <= 4; round++) {
            await clickBefore(paragraph);
            await deletion();
            await b.wait(async () => (await bytes()) !== source);
            await ready();
            const once = await bytes();
            await typing();
            await b.wait(async () => (await bytes()) !== once);
            await ready();
            await undoKey();
            await undoKey();
            await until(source);
            onPage(await placed(), `round ${round}`);
        }

        // Undo and Redo pressed one straight after another go in the order pressed, on the page and
        // in the source pane, however long the first is in being answered: each round holds the
        // answers a little longer.
        await b.evaluate(
            `(()=>{const original=window.fetch.bind(window);window.__answersHeld=0;window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='command')await new Promise(r=>setTimeout(r,window.__answersHeld));return response;};})()`,
        );
        const answersHeld = (ms) => b.evaluate(`window.__answersHeld=${ms}`);
        const inSourceAt = (at) =>
            b.evaluate(
                `(()=>{const v=${view};v.dispatch({selection:{anchor:${at}}});v.focus();})()`,
            );
        const at = source.indexOf('thirty-one') + 'thirty'.length;
        for (const [pane, start, keeps] of [
            ['the page', () => clickBefore(paragraph), (c) => c.onPage && !c.sourceFocused],
            ['the source pane', () => inSourceAt(at), (c) => c.sourceFocused && !c.onPage],
        ]) {
            for (let round = 1; round <= 7; round++) {
                stage = `quick presses in ${pane}, round ${round}`;
                await start();
                await deletion();
                await b.wait(async () => (await bytes()) !== source);
                await ready();
                const once = await bytes();
                await typing();
                await b.wait(async () => (await bytes()) !== once);
                await ready();
                const both = await bytes();
                await answersHeld(36 + 4 * round);
                for (const key of [undoKey, redoKey, undoKey]) await key();
                await until(once);
                for (const key of [undoKey, redoKey, redoKey]) await key();
                await until(both);
                for (const key of [undoKey, undoKey, redoKey, undoKey]) await key();
                await until(source);
                await answersHeld(0);
                const after = await placed();
                assert(keeps(after), `${stage}: the keyboard stays: ${JSON.stringify(after)}`);
            }
        }

        stage = 'Undo pressed in the source pane';
        await inSourceAt(at);
        await b.type('W');
        const typed = source.slice(0, at) + 'W' + source.slice(at);
        await until(typed);
        await undoKey();
        await until(source);
        const inSource = await placed();
        assert(
            inSource.sourceFocused &&
                !inSource.onPage &&
                inSource.source[0] === at &&
                inSource.source[1] === at,
            `${stage}: the source pane keeps the keyboard, the restored place selected: ${JSON.stringify(inSource)}`,
        );
        // A selection made backward in the source pane and typed over comes back as it was.
        await b.evaluate(
            `(()=>{const v=${view};v.dispatch({selection:{anchor:${at},head:${at - 6}}});v.focus();})()`,
        );
        await b.type('W');
        await until(source.slice(0, at - 6) + 'W' + source.slice(at));
        await undoKey();
        await until(source);
        const ranged = await b.evaluate(
            `(()=>{const m=${view}.state.selection.main;return [m.anchor,m.head]})()`,
        );
        assert.deepEqual(ranged, [at, at - 6], `${stage}: the selection typed over comes back`);

        // What is typed there behind an Undo not answered yet goes on from the place it restores,
        // over the selection that had been typed over; so it does behind an Undo that itself waits
        // for the letter before it.
        const typedBehind = async (name, expected) => {
            stage = `typed in the source pane behind ${name}`;
            await undoKey();
            await b.type('xy');
            await b.key('Backspace');
            await b.type('z');
            await until(expected);
            await answersHeld(0);
            assert((await caret()).sourceFocused, `${stage}: it keeps the keyboard`);
            for (let k = 0; k < 4 && (await bytes()) !== source; ++k) {
                await undoKey();
                await ready();
            }
            await until(source);
        };
        await b.type('W');
        await until(source.slice(0, at - 6) + 'W' + source.slice(at));
        await answersHeld(250);
        await typedBehind('an Undo', source.slice(0, at - 6) + 'xz' + source.slice(at));
        await inSourceAt(at);
        await answersHeld(100);
        await b.type('W');
        await typedBehind('an Undo that waits', source.slice(0, at) + 'xz' + source.slice(at));

        // Where the source holds a letter typed on the page.
        await clickBefore(paragraph);
        await typing();
        await b.wait(async () => (await bytes()) !== source);
        const lettered = await bytes(),
            there = [...source].findIndex((c, k) => c !== lettered[k]);
        await undoKey();
        await until(source);
        // The quote's second line on the screen, and the start of the paragraph before the quote.
        let quote, stars;
        // A press before a word in the source pane, or the word chosen there, as the pointer's own.
        const atWord = (chosen = false, word = 'Everyone') =>
            b.evaluate(
                `(()=>{const v=${view},at=v.state.doc.toString().indexOf('${word}');v.dispatch({selection:{anchor:at,head:at+${chosen ? word.length : 0}},userEvent:'select.pointer'});v.focus();})()`,
            );
        // What is done on the page and in the source pane before the first of it is answered is done
        // in the order given, each thing where its text then is: the same document and the same
        // place in Source as when each is waited for.
        const edit = (run) => ({ run, edits: true }),
            move = (run) => ({ run });
        for (const [name, acts] of [
            [
                'a letter in the source pane, then the word after it made bold there',
                [
                    move(() => atWord()),
                    edit(() => b.type('b')),
                    move(() => atWord(true)),
                    edit(() => b.key('b', ['Control'])),
                ],
            ],
            [
                'a letter on the page and one in the source pane at its very place',
                [edit(typing), move(() => inSourceAt(there)), edit(() => b.type('b'))],
            ],
            [
                'letters and an Undo on the page, then a letter in the source pane',
                [
                    edit(typing),
                    edit(typing),
                    edit(undoKey),
                    move(() => atWord()),
                    edit(() => b.type('b')),
                ],
            ],
            [
                'a paragraph centred on the page, then a letter in the source pane where that is written',
                [
                    edit(() => b.key('e', ['Control'])),
                    move(() => inSourceAt(source.indexOf('“You will'))),
                    edit(() => b.type('b')),
                ],
            ],
            [
                'letters and an Undo on the page, then a word made bold and typed over in the source pane',
                [
                    edit(typing),
                    edit(undoKey),
                    edit(typing),
                    move(() => atWord(true)),
                    edit(() => b.key('b', ['Control'])),
                    edit(() => b.type('b')),
                ],
            ],
            [
                'a letter on the page, a word made bold in the source pane, then a press and a letter on the page',
                [
                    edit(typing),
                    move(() => atWord(true)),
                    edit(() => b.key('b', ['Control'])),
                    move(() => b.click(quote.x, quote.y)),
                    edit(() => b.type('W')),
                ],
            ],
            [
                'a word made bold in the source pane, then a press at the next paragraph’s start and a letter on the page',
                [
                    move(() => atWord(true)),
                    edit(() => b.key('b', ['Control'])),
                    move(() => b.click(stars.x, stars.y)),
                    edit(() => b.type('W')),
                ],
            ],
            [
                'a word made bold and a letter elsewhere in the source pane, then a press and a letter on the page',
                [
                    move(() => atWord(true)),
                    edit(() => b.key('b', ['Control'])),
                    move(() => atWord(false, 'thirty')),
                    edit(() => b.type('b')),
                    move(() => b.click(stars.x, stars.y)),
                    edit(() => b.type('W')),
                ],
            ],
            [
                'a letter in the source pane, then a press in another paragraph and a letter on the page',
                [
                    move(() => atWord()),
                    edit(() => b.type('b')),
                    move(() => b.click(quote.x, quote.y)),
                    edit(() => b.type('W')),
                ],
            ],
        ]) {
            const left = [];
            for (const wait of [true, false]) {
                stage = `${name}, ${wait ? 'each waited for' : 'at once'}`;
                await clickBefore(paragraph);
                quote = await placeBefore(afterNewline);
                stars = await placeBefore('(l)=>l.find(l=>l.length===3)[0]');
                await answersHeld(wait ? 0 : 250);
                for (const { run, edits } of acts) {
                    const before = wait && (await bytes());
                    await run();
                    if (wait && edits) await b.wait(async () => (await bytes()) !== before);
                    if (wait) await ready();
                }
                if (left.length) await until(left[0].text);
                await ready();
                left.push({ text: await bytes(), place: (await caret()).source });
                await answersHeld(0);
                for (let k = 0; k < 8 && (await bytes()) !== source; ++k) {
                    await undoKey();
                    await ready();
                }
                await until(source);
            }
            assert.deepEqual(left[1], left[0], name);
        }

        stage = 'Undo pressed in the source pane';
        await inSourceAt(at);
        await b.type('W');
        await until(typed);
        await undoKey();
        await until(source);
        // The page's caret moved there too: F6 gives the page the keyboard, and a letter typed
        // lands where the typing undone began.
        await b.key('F6');
        await b.wait(async () => (await caret()).onPage);
        assert((await caret(true)).visible, `${stage}: the page's caret is in view`);
        await b.type('#');
        await until(source.slice(0, at) + '#' + source.slice(at));

        // Enter before a text's first command, whose header has no caret place, and at the end of
        // a list's item, past whose brace there is none: Undo leaves the caret in that text, and a
        // letter typed lands there.
        const commands = String.raw`\document(margin: 0.75in)
\paginate(story){\strong{S}teps here.

\list{\item{One}
\item{Two}}

Plain words end here.

The last ones.}
`;
        const commandsFile = path.join(b.downloadDir, 'history-commands.litryn');
        await fs.writeFile(commandsFile, commands);
        await b.files(hook('file.open-input'), [commandsFile]);
        await until(commands);
        for (const [name, pick, keys, typed] of [
            ['Enter before the first command', '(l)=>l[0][0]', [], ['\\strong{S}', '\\strong{#S}']],
            [
                'Enter at an item’s end',
                '(l)=>l[1].at(-1)',
                ['End'],
                ['\\item{One}', '\\item{One#}'],
            ],
            [
                'Enter at the last item’s end',
                '(l)=>l[2].at(-1)',
                ['End'],
                ['\\item{Two}', '\\item{Two#}'],
            ],
            [
                'Enter at a paragraph’s end',
                '(l)=>l[3].at(-1)',
                ['End'],
                ['end here.', 'end here.#'],
            ],
        ]) {
            stage = name;
            await clickBefore(pick);
            for (const key of keys) await b.key(key);
            await ready();
            const before = await caret();
            await b.key('Enter');
            await b.wait(async () => (await bytes()) !== commands);
            onPage(await placed(), 'Enter');
            await undoKey();
            await until(commands);
            const undone = await placed();
            same(undone, before, 'Undo puts the caret where it stood before Enter');
            onPage(undone, 'Undo');
            await b.type('#');
            await until(commands.replace(...typed));
            await undoKey();
            await until(commands);
        }
        stage = 'a page selection typed over';
        const range = () =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection;return s&&[String(s.anchor),String(s.focus)]})()`,
            );
        for (const key of ['ArrowRight', 'ArrowLeft']) {
            await clickBefore('(l)=>l[3][6]');
            await ready();
            // Each press moves the selection's focus before the next, so all three have landed.
            for (let i = 0, at = JSON.stringify(await range()); i < 3; i++) {
                await b.key(key, ['Shift']);
                await b.wait(async () => JSON.stringify(await range()) !== at);
                at = JSON.stringify(await range());
            }
            const before = await range();
            await b.type('Q');
            await b.wait(async () => (await bytes()) !== commands);
            await ready();
            await undoKey();
            await until(commands);
            await b.wait(async () => {
                const r = await range();
                return r && r[0] !== r[1];
            });
            assert.deepEqual(await range(), before, `${stage}, ${key}: Undo selects it again`);
        }
        console.log(
            `PASS Undo returns the page's caret or selection to where it was before the edit and Redo to after it, in view, the keyboard where the press was (${route}, ${browser})`,
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
