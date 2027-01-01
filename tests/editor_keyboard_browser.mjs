// The keyboard map (the command registry's keys, docs/EDITOR_GUIDE.md "Keys"): each bound
// key is pressed as a person does, in Chrome and Firefox, and the journey checks that the editor
// took it (the browser's own action was prevented) and that its command ran (the source, a
// dialog, a panel or a notice changed). Ctrl+/, the palette's key, must reach the page, not
// stay with the browser. A format key over a range in Source is the source's, so it formats while
// the page installs a publication (an Undo's, held on its way). This driver's keys
// go to the page, never to the browsers' own shortcuts, so `taken` proves the editor takes a key
// and prevents its default, not that a browser yields it to the page.
//
//   node tests/editor_keyboard_browser.mjs <worker> <browser>
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, openSourcePane, answerAsks } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { storySource } from './story_fixture.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const source = storySource('', 'Hello world');
const VK = {
    '`': 192,
    '/': 191,
    '=': 187,
    0: 48,
    F6: 117,
    Escape: 27,
    PageUp: 33,
    PageDown: 34,
};
const codeOf = (key) =>
    /^[a-z]$/i.test(key)
        ? `Key${key.toUpperCase()}`
        : /^[0-9]$/.test(key)
          ? `Digit${key}`
          : ({
                '`': 'Backquote',
                '/': 'Slash',
                '=': 'Equal',
            }[key] ?? key);
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        try {
            await b.navigate(app.url);
            await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
            await openSourcePane(b);
            // Every key event the page receives (not the modifiers alone), after the editor's handlers.
            await b.evaluate(
                `(()=>{window.keyProbe=[];window.addEventListener('keydown',(e)=>['Control','Shift','Alt','Meta','AltGraph'].includes(e.key)||window.keyProbe.push({key:e.key,code:e.code,prevented:e.defaultPrevented}));})()`,
            );
            const view = `document.querySelector('.cm-content').cmTile.root.view`;
            const select = (anchor, head = anchor) =>
                b.evaluate(
                    `(()=>{const v=${view};v.dispatch({selection:{anchor:${anchor},head:${head}}});v.focus();})()`,
                );
            const projection = () => app.snapshot().projection;
            // Undo is a command of a settled document: its change rendered, the button live.
            // (Undo live means nothing is busy or pending: an insertion is admitted too.)
            const settled = async () => {
                await b.wait(() => app.snapshot().preview === 'current');
                await b.wait(() =>
                    b.evaluate(`!document.querySelector(${jsHook('menu-bar.undo')}).disabled`),
                );
            };
            const undo = async () => {
                await settled();
                await taken('z', ['Control']);
                await b.wait(() => projection() === source);
            };
            // A chord as the keyboard sends it: Chrome gets the key's code too (the driver's own
            // key() sends none), Firefox gets real key events on its private display.
            const press = async (key, modifiers = [], shifted = key) => {
                const before = await b.evaluate('window.keyProbe.length');
                if (b.firefox) await b.key(key, modifiers);
                else {
                    const params = {
                        key: shifted,
                        code: codeOf(key),
                        modifiers: modifiers.reduce(
                            (n, m) => n + ({ Alt: 1, Control: 2, Meta: 4, Shift: 8 }[m] ?? 0),
                            0,
                        ),
                        windowsVirtualKeyCode: VK[key] ?? key.toUpperCase().charCodeAt(0),
                    };
                    await b.call('Input.dispatchKeyEvent', { type: 'rawKeyDown', ...params });
                    await b.call('Input.dispatchKeyEvent', { type: 'keyUp', ...params });
                }
                await b.wait(() => b.evaluate(`window.keyProbe.length>${before}`));
                return await b.evaluate(`window.keyProbe[${before}]`);
            };
            const taken = async (key, modifiers, shifted) => {
                const seen = await press(key, modifiers, shifted);
                check(
                    seen.prevented,
                    `${modifiers.join('+')}+${key} is the editor's: ${JSON.stringify(seen)}`,
                );
            };
            const open = (selector) =>
                b.evaluate(`document.querySelector(${selector})?.open===true`);
            // The page's updates (update.bin) can be held: answered, not yet given to the page.
            await b.evaluate(
                `(()=>{const f=window.fetch;window.heldUpdates=[];window.holdUpdates=false;window.fetch=async(...a)=>{const r=await f.apply(window,a);if(window.holdUpdates&&String(a[0]).endsWith('/update.bin'))await new Promise((go)=>window.heldUpdates.push(go));return r;};})()`,
            );
            const holding = (on) =>
                b.evaluate(
                    on
                        ? 'window.holdUpdates=true'
                        : '(()=>{window.holdUpdates=false;window.heldUpdates.splice(0).forEach((go)=>go());})()',
                );

            await b.clickElement('.cm-content');
            await b.key('a', ['Control']);
            await b.type(source);
            await b.wait(() => projection() === source);
            await b.wait(() => app.snapshot().preview === 'current');

            // Undo and Redo: Ctrl+Z, then Word's Ctrl+Y and Docs' Ctrl+Shift+Z.
            await select(source.indexOf('world') + 5);
            await b.type('!');
            const typed = source.replace('world', 'world!');
            await b.wait(() => projection() === typed);
            const redo = async (...chord) => {
                await b.wait(() => app.snapshot().preview === 'current');
                await b.wait(() =>
                    b.evaluate(`!document.querySelector(${jsHook('menu-bar.redo')}).disabled`),
                );
                await taken(...chord);
                await b.wait(() => projection() === typed);
            };
            await undo();
            await redo('y', ['Control']);
            await undo();
            await redo('z', ['Control', 'Shift'], 'Z');
            await undo();

            // Formats of a selection in the source pane, each undone again.
            const hello = source.indexOf('Hello');
            const formats = [
                [['b', ['Control']], '\\strong{Hello}'],
                [['i', ['Control']], '\\emph{Hello}'],
                [['u', ['Control']], '\\underline{Hello}'],
                [['5', ['Alt', 'Shift'], '%'], '\\strike{Hello}'],
                [['x', ['Control', 'Shift'], 'X'], '\\strike{Hello}'],
                [['=', ['Control', 'Shift'], '+'], '^{Hello}'],
                [['=', ['Control']], '_{Hello}'],
            ];
            for (const [[key, modifiers, shifted], written] of formats) {
                stage = `${modifiers.join('+')}+${key}`;
                await settled();
                await select(hello, hello + 5);
                await b.wait(() =>
                    b.evaluate(`!document.querySelector(${jsHook('format.strong')}).disabled`),
                );
                await taken(key, modifiers, shifted);
                await b.wait(() => projection().includes(written));
                await undo();
            }
            // Ctrl+= over Hello in Source while the page of an Undo is on its way: the source
            // holds the range whatever the page shows, so the subscript is written at once.
            stage = 'Ctrl+= while the page installs';
            await settled();
            await select(source.indexOf('world') + 5);
            await b.type('!');
            await b.wait(() => projection() === typed);
            await settled();
            await holding(true);
            await taken('z', ['Control']);
            await b.wait(() => projection() === source);
            await b.wait(() => b.evaluate('window.heldUpdates.length>0'));
            await select(hello, hello + 5);
            await taken('=', ['Control']);
            await b.wait(() => projection().includes('_{Hello}'));
            await holding(false);
            await undo();
            for (const [key, name] of [
                ['l', 'start'],
                ['e', 'center'],
                ['r', 'end'],
                ['j', 'justify'],
            ]) {
                stage = 'paragraph alignment ' + name;
                await settled();
                await select(hello + 2);
                await taken(key, ['Control']);
                await b.wait(
                    () =>
                        projection() ===
                        source.replace('Hello world', '\\align(' + name + '){Hello world}'),
                );
                await undo();
            }
            // A browser may reserve digit keys. Exercise the commands with real
            // key events wherever delivered, and every Type item independently.
            const menuAction = async (menu, item) => {
                await b.evaluate(`document.querySelector(${JSON.stringify(menu)}).click()`);
                await b.wait(() =>
                    b.evaluate(
                        `(()=>{const e=document.querySelector(${JSON.stringify(item)});return e&&!e.disabled&&e.getClientRects().length>0})()`,
                    ),
                );
                await b.evaluate(`document.querySelector(${JSON.stringify(item)}).click()`);
            };
            for (const [key, value, item] of [
                ['1', '1.2em', hook('type.single')],
                ['5', '1.8em', hook('type.one-half')],
                ['2', '2.4em', hook('type.double')],
            ]) {
                for (const byKey of [true, false]) {
                    stage = 'line spacing ' + value + (byKey ? ' by key' : ' from Type');
                    await settled();
                    await select(hello + 2);
                    if (byKey) await taken(key, ['Control']);
                    else await menuAction(hook('menu.type'), item);
                    await b.wait(
                        () => projection().includes('leading:') && projection().includes(value),
                    );
                    await undo();
                }
            }
            // Insertions in the source pane: a link over a word, a heading over its whole line, a note
            // at the caret.
            await b.evaluate(answerAsks('https://example.org/'));
            const inserts = [
                [['k', ['Control']], '\\link'],
                [['1', ['Control', 'Alt']], '\\heading', 'Hello world'.length],
                [['2', ['Control', 'Alt']], '\\heading', 'Hello world'.length],
                [['3', ['Control', 'Alt']], '\\heading', 'Hello world'.length],
                [['f', ['Control', 'Alt']], '\\footnote', 0],
                [['d', ['Control', 'Alt']], '\\endnote', 0],
            ];
            for (const [[key, modifiers], written, length = 5] of inserts) {
                stage = `${modifiers.join('+')}+${key}`;
                await settled();
                await select(hello, hello + length);
                await taken(key, modifiers);
                await b.wait(() => projection().includes(written));
                await undo();
            }

            stage = 'find and replace';
            await settled();
            // Find and Replace open the source find bar; Replace also its replace row.
            await taken('f', ['Control']);
            await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('search.panel')})`));
            // The find bar focuses its field once it is drawn: press only after that.
            await b
                .wait(() => b.evaluate(`document.activeElement?.matches(${jsHook('search.text')})`))
                .catch(async (error) => {
                    const at = await b.evaluate('document.activeElement?.outerHTML.slice(0,160)');
                    throw Error(`The find field never took focus (focus: ${at}): ${error.message}`);
                });
            // In a form field, text commands stay the field's; application commands still run.
            const field = await press('b', ['Control']);
            check(!field.prevented, 'Ctrl+B in a field is the field’s');
            await b.key('Escape'); // The find bar takes it; the page never sees it.
            await select(hello);
            await taken('h', ['Control']);
            await b.wait(() => open(jsHook('search.replace-panel')));
            await b.wait(() =>
                b.evaluate(
                    `document.activeElement===document.querySelector(${jsHook('search.replacement')})`,
                ),
            );
            await b.key('Escape'); // The find bar takes it; the page never sees it.

            stage = 'export, new, open, save';
            // Export (Ctrl+P) and Open (Ctrl+O) from the source text. New has no key: Ctrl+Alt+N
            // stays with the page.
            await select(hello);
            await taken('p', ['Control']);
            await b.wait(() => open(jsHook('export.dialog')));
            await b.clickElement(hook('export.close'));
            await select(hello);
            const unbound = await press('n', ['Control', 'Alt']);
            check(!unbound.prevented, 'Ctrl+Alt+N is not taken');
            check(!(await open(jsHook('new.dialog'))), 'Ctrl+Alt+N opens nothing');
            await b.evaluate(
                `document.querySelector(${jsHook('file.open-input')}).addEventListener('click',(e)=>{e.preventDefault();window.openAsked=true;},{once:true})`,
            );
            await select(hello);
            await taken('o', ['Control']);
            await b.wait(() => b.evaluate('window.openAsked===true'));
            // Save: the browser's own Save Page never opens; the save picker is answered here.
            await b.evaluate(
                `window.showSaveFilePicker&&(window.showSaveFilePicker=async()=>{window.saveAsked=true;throw new DOMException('','AbortError');})`,
            );
            await select(hello);
            await taken('s', ['Control']);
            // Chrome asks the save picker; Firefox, which has none, downloads the source.
            await b.wait(() =>
                b.evaluate(
                    `window.saveAsked===true||document.querySelector(${jsHook('status.notice')}).textContent.includes('Downloaded a copy')`,
                ),
            );

            stage = 'workspaces';
            // Ctrl+Shift+3, 2 and 1 show Review, Design and Write, from the text, by the digit
            // key's place: Shift turns 1 into ! on most layouts. Write shows the page alone, so
            // the split view comes back after it.
            for (const [digit, shifted, name] of [
                ['3', '#', 'review'],
                ['2', '@', 'design'],
                ['1', '!', 'write'],
            ]) {
                await select(hello);
                await taken(digit, ['Control', 'Shift'], shifted);
                await b.wait(() =>
                    b.evaluate(`document.body.dataset.workspace===${JSON.stringify(name)}`),
                );
            }
            await b.clickElement(hook('view.workspace-design'));
            await openSourcePane(b);

            stage = 'F6';
            // F6 moves between the source pane and the page. The page gets a selection first
            // (Go to page), so its input holds the keyboard there.
            await settled();
            await select(hello, hello + 5);
            await b.clickElement(hook('selection.reveal-document'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false`,
                ),
            );
            // Show on Page gives the page the keyboard, and in a narrow window, where the open
            // pane hides the page, closes the pane.
            const inSource = () =>
                b.evaluate(`document.querySelector('.cm-editor').contains(document.activeElement)`);
            check(!(await inSource()), 'Show on Page gives the page the keyboard');
            // The page's own keys arrive in its frame: the probe listens there too.
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.addEventListener('keydown',(e)=>['Control','Shift','Alt','Meta','AltGraph'].includes(e.key)||window.keyProbe.push({key:e.key,code:e.code,prevented:e.defaultPrevented}))`,
            );
            await taken('F6', []);
            await b.wait(inSource);
            await taken('F6', []);
            await b.wait(async () => !(await inSource()));
            // With the page focused and no caret on it, its keys still reach the editor.
            await b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;w.document.activeElement?.blur();w.focus();})()`,
            );
            await taken('F6', []);
            await b.wait(inSource);
            await select(hello);

            stage = 'PageDown and PageUp on the one line';
            // On the story's last line PageDown takes the caret to its end and on its first PageUp
            // to its start, Shift extending the selection there: what is typed next lands there.
            // The page caret's place in the text, while it is a caret.
            const caretPlace = () =>
                b.evaluate(
                    `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.selectionState();return s?.nativeSelection?.collapsed?JSON.stringify(s.places[1]):null})()`,
                );
            // Where Show on Page puts the caret for `hello + 2`, as it first did.
            let shown = null;
            const typedAfter = async (keys, text, written) => {
                await settled();
                // In a narrow window Show on Page closed Source; it opens again to show the next.
                await openSourcePane(b);
                await select(hello + 2);
                await b.clickElement(hook('selection.reveal-document'));
                await b.wait(async () => {
                    const at = await caretPlace();
                    return at !== null && (shown === null || at === shown);
                });
                shown ??= await caretPlace();
                for (const [key, modifiers] of keys) await taken(key, modifiers);
                await b.type(text);
                await b.wait(() => projection() === storySource('', written));
                await undo();
            };
            await typedAfter([['PageDown', []]], 'X', 'Hello worldX');
            await typedAfter([['PageUp', []]], 'Y', 'YHello world');
            await typedAfter([['PageDown', ['Shift']]], 'Z', 'HeZ');
            await typedAfter([['PageUp', ['Shift']]], 'W', 'Wllo world');

            stage = 'source pane';
            // Ctrl+` toggles the source pane twice, back to where F6 left it. The keyboard stays
            // on the page, except in a narrow window, where an open pane fills the centre and
            // takes it.
            const paneOpen = () =>
                b.evaluate(
                    `document.querySelector(${jsHook('view.source-pane')}).getAttribute('aria-pressed')==='true'`,
                );
            const narrow = await b.evaluate(`matchMedia('(max-width:900px)').matches`);
            const before = await paneOpen();
            for (const open of [!before, before]) {
                await taken('`', ['Control']);
                await b.wait(async () => (await paneOpen()) === open);
                check(
                    (await inSource()) === (narrow && open),
                    'The source pane toggle leaves the keyboard on what shows',
                );
            }

            stage = 'zoom';
            // The zoom menu steps from the actual canvas scale. A zoom shows
            // the page in a narrow window too.
            const zoomValue = () =>
                b.evaluate(`document.querySelector(${jsHook('view.zoom')}).value`);
            const zoomed = async (item, value) => {
                await menuAction(hook('menu.view'), item);
                await b.wait(async () => (await zoomValue()) === value);
            };
            await taken('0', ['Control', 'Alt']);
            await b.wait(async () => (await zoomValue()) === '1');
            check(!(narrow && (await paneOpen())), 'A zoom shows the page');
            await zoomed(hook('menu.zoom-in'), '1.25');
            await zoomed(hook('menu.zoom-out'), '1');
            await zoomed(hook('menu.zoom-out'), '0.75');
            await taken('0', ['Control']);
            await b.wait(async () => !['0.75', 'fit'].includes(await zoomValue()));
            const fitted = Number(await zoomValue());
            const next = [0.1, 0.25, 0.5, 0.75, 1, 1.25, 1.5, 2, 3, 4, 6, 8].find(
                (scale) => scale > fitted + 1e-6,
            );
            if (next) await zoomed(hook('menu.zoom-in'), String(next));
            await zoomed(hook('menu.actual-size'), '1');

            stage = 'reach the page';
            // Ctrl+/ (the palette) reaches the page.
            const seen = await press('/', ['Control']);
            check(seen.code === codeOf('/') || seen.key === '/', 'Ctrl+/ reaches the page');

            check(!b.errors.length, JSON.stringify(b.errors));
            console.log(
                JSON.stringify({
                    browser,
                    saveAsked: await b.evaluate('window.saveAsked===true'),
                }),
            );
        } catch (error) {
            console.error(
                JSON.stringify({
                    stage,
                    projection: app.snapshot().projection,
                    notice: await b.evaluate(
                        `document.querySelector(${jsHook('status.notice')}).textContent`,
                    ),
                    probe: await b.evaluate('window.keyProbe?.slice(-3)'),
                    strong: await b.evaluate(
                        `document.querySelector(${jsHook('format.strong')}).outerHTML`,
                    ),
                    preview: app.snapshot().preview,
                    // Where the keyboard is and how the workspace is shown.
                    focus: await b.evaluate(
                        `(()=>{const e=document.activeElement;return e?.tagName+'.'+e?.className+'#'+e?.id})()`,
                    ),
                    workspace: await b.evaluate(
                        `JSON.stringify({...document.querySelector(${jsHook('workspace.main')})?.dataset,width:innerWidth})`,
                    ),
                }),
            );
            throw error;
        }
    });
} finally {
    await app.close();
}
