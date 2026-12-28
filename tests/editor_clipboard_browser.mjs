// Real platform clipboard gestures use native selection extraction and one
// current-authority Cut transaction, literal multiline paste and exact Undo; a line break
// pasted before a comment line leaves the caret at the text after it.
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser, check, openSourcePane } from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
const [
    worker = 'build-native-edit/litryn_editor_worker',
    browser = 'google-chrome',
    route = 'native',
] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
              inspectionAssets:
                  process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector, { y: 12 });
        };
        const edge = async (position, after) =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if((n(at+80)&2)||n(at+32)+(${after}?n(at+40):0)!==${position})continue;const left=q(at+48),right=q(at+64),svg=w.document.querySelectorAll('svg.page')[n(at+8)],p=new w.DOMPoint(left+(right-left)*(${after}?.8:.2),(q(at+56)+q(at+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('Missing native clipboard edge');})()`,
            );
        const inStory = (text) => storySource('', text);
        let stage = 'startup';
        try {
            await b.viewport(1440, 900);
            await b.navigate(app.url);
            await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
            await openSourcePane(b);
            await ready();
            await b.evaluate(
                `(()=>{const button=document.createElement('button');button.id='clipboard-fixture';button.textContent='Seed test clipboard';button.style='position:fixed;top:0;left:0;z-index:99';button.onclick=()=>navigator.clipboard.writeText(${JSON.stringify(storySource('', 'Hello\nworld.'))}).then(()=>window.clipboardSeeded=true);document.body.append(button);})()`,
            );
            await click('#clipboard-fixture');
            await b.wait(() => b.evaluate('window.clipboardSeeded===true'));
            await b.evaluate('document.querySelector("#clipboard-fixture").remove()');
            const before = await state();
            stage = 'empty-copy';
            const next = await edge(0, false);
            await b.click(next.x, next.y);
            await b.key('c', ['Control']);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('status.notice')}).textContent.includes("Select text to copy or cut")`,
                ),
            );
            check(
                (await state()).revision === before.revision,
                'Empty copy refusal never edits source',
            );
            stage = 'source-paste';
            await click('.cm-content');
            await b.key('a', ['Control']);
            await b.key('v', ['Control']);
            await b.wait(async () => (await state()).projection === inStory('Hello\nworld.'));
            await ready();
            check(
                (await state()).steps === before.steps + 1,
                'Multiline source paste is one native history command',
            );
            stage = 'copy-fixture';
            await click('.cm-content');
            await b.key('a', ['Control']);
            await b.type(inStory('CaféBeta'));
            await b.wait(async () => (await state()).projection === inStory('CaféBeta'));
            await ready();
            await b.drag(await edge(0, false), await edge(5, true));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false`,
                ),
            );
            const selected = await state();
            stage = 'copy';
            await b.key('c', ['Control']);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('status.notice')}).textContent==="Copied to the clipboard."`,
                ),
            );
            const copied = await state();
            check(
                copied.source === selected.source &&
                    copied.cursor === selected.cursor &&
                    copied.highWater === selected.highWater,
                'Copy has no source/history effect',
            );
            stage = 'cut';
            await b.key('x', ['Control']);
            await b.wait(async () => (await state()).projection === inStory('Beta'));
            await ready();
            const cut = await state();
            check(cut.cursor === selected.cursor + 1, 'Cut is exactly one journal transaction');
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection`,
                ),
            );
            stage = 'undo';
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === selected.source);
            await ready();
            check(
                (await state()).cursor === selected.cursor,
                'Undo restores exact source and shared history position',
            );
            stage = 'verify-clipboard';
            // Replace the story's one text line, the exact selection Ctrl+A made of a whole file.
            await click('.cm-content');
            await b.key('Home', ['Control']);
            await b.key('ArrowDown');
            await b.key('End', ['Shift']);
            await b.key('v', ['Control']);
            await b.wait(async () => (await state()).projection === inStory('Café'));
            await ready();
            check(
                (await state()).cursor === selected.cursor + 1,
                'Actual system clipboard pastes exact native Unicode selection in one command',
            );
            stage = 'blank-publication-open';
            const blankFile = path.resolve('examples/publishing-blank.litryn'),
                blankSource = await fs.readFile(blankFile, 'utf8');
            await b.evaluate('window.confirm=()=>true');
            await b.files(hook('file.open-input'), [blankFile]);
            await b.wait(async () => (await state()).projection === blankSource);
            check((await state()).trusted === false, 'Publication Open never restores trust');
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            const blankPoint = await edge(0, false);
            await b.click(blankPoint.x, blankPoint.y);
            await b.type('Café');
            const typedBlank = blankSource.replace(String.raw`\blankline`, 'Café');
            await b.wait(async () => (await state()).projection === typedBlank);
            await ready();
            stage = 'multiline-seed';
            await b.evaluate(
                `(()=>{const button=document.createElement('button');button.id='clipboard-fixture';button.textContent='Seed multiline clipboard';button.style='position:fixed;top:0;left:0;z-index:99';window.clipboardSeeded=false;button.onclick=()=>navigator.clipboard.writeText(${JSON.stringify('é\r\n\n\\strong{x}\v\v')}).then(()=>window.clipboardSeeded=true);document.body.append(button);})()`,
            );
            await click('#clipboard-fixture');
            await b.wait(() => b.evaluate('window.clipboardSeeded===true'));
            await b.evaluate('document.querySelector("#clipboard-fixture").remove()');
            stage = 'multiline-paste';
            const end = await edge(5, true);
            await b.click(end.x, end.y);
            const plain = await state();
            await b.key('v', ['Control']);
            const pastedBody = 'Caféé\n\n' + String.raw`\\strong\{x\}\newline\newline`,
                expected = blankSource.replace(String.raw`\blankline`, pastedBody);
            await b.wait(async () => (await state()).projection === expected);
            await ready();
            const pasted = await state();
            check(
                pasted.cursor === plain.cursor + 1 &&
                    BigInt(pasted.revision) === BigInt(plain.revision) + 1n,
                'Multiline literal paste commits exactly once',
            );
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection?.collapsed===true`,
                ),
            );
            stage = 'terminal-native-caret';
            // A letter after the bare line break brings the `()` that ends its name.
            await b.type('Z');
            await b.wait(
                async () =>
                    (await state()).projection ===
                    blankSource.replace(String.raw`\blankline`, pastedBody + '()Z'),
            );
            await ready();
            check(
                (await state()).cursor === pasted.cursor + 1,
                'Real typing at terminal empty hard line has one current source owner',
            );
            stage = 'undo-typing';
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === pasted.source);
            await ready();
            stage = 'undo-paste';
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === plain.source);
            await ready();
            check(
                (await state()).cursor === plain.cursor,
                'Undo restores exact pre-paste source and history',
            );
            // A line break pasted before comment lines in a paragraph: the comment stays on its
            // own lines, and the caret stands at the text after them, where the next letter
            // lands (EDITING "Comment lines in text").
            stage = 'line-break-before-comment';
            const commented = inStory('Hello\n-- c\nworld.');
            await click('.cm-content');
            await b.key('a', ['Control']);
            await b.type(commented);
            await b.wait(async () => (await state()).projection === commented);
            await ready();
            await b.evaluate(
                `(()=>{const button=document.createElement('button');button.id='clipboard-fixture';button.textContent='Seed a line break';button.style='position:fixed;top:0;left:0;z-index:99';window.clipboardSeeded=false;button.onclick=()=>navigator.clipboard.writeText('\\v').then(()=>window.clipboardSeeded=true);document.body.append(button);})()`,
            );
            await click('#clipboard-fixture');
            await b.wait(() => b.evaluate('window.clipboardSeeded===true'));
            await b.evaluate('document.querySelector("#clipboard-fixture").remove()');
            const hello = await edge(5, true);
            await b.click(hello.x, hello.y);
            await b.key('v', ['Control']);
            const broken = inStory(
                String.raw`Hello` + '\n-- c\n' + String.raw`\newline\space()world.`,
            );
            await b.wait(async () => (await state()).projection === broken);
            await ready();
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection?.collapsed===true`,
                ),
            );
            await b.type('Z');
            await b.wait(async () => (await state()).projection.includes('Z'));
            await ready();
            const typedAfter = (await state()).projection;
            check(
                typedAfter.indexOf('Z') > typedAfter.indexOf('\n-- c\n') &&
                    typedAfter.indexOf('Z') < typedAfter.indexOf('world.') &&
                    typedAfter.includes('Hello\n-- c\n'),
                `The letter after the line break lands after the comment line: ${JSON.stringify(typedAfter)}`,
            );
            check(!b.errors.length, JSON.stringify(b.errors));
            console.log(
                JSON.stringify({
                    browser: b.version,
                    route,
                    liveStoryMultilineLiteral: true,
                    terminalCaretTyped: true,
                    lineEndingsNormalized: true,
                    emptyCopyRefused: true,
                    copyExact: true,
                    cutOneTransaction: true,
                    undoExact: true,
                    sourcePaste: true,
                }),
            );
        } catch (error) {
            console.error(String(error));
            console.error(
                JSON.stringify({
                    stage,
                    state: await state().catch((error) => ({ error: String(error) })),
                    ui: await b
                        .evaluate(
                            `({notice:document.querySelector(${jsHook('status.notice')})?.textContent,diagnostics:document.querySelector(${jsHook('problems.diagnostics')})?.textContent,selection:document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview?.observe()})`,
                        )
                        .catch((error) => ({ error: String(error) })),
                }),
            );
            throw error;
        }
    });
} finally {
    await app.close();
}
