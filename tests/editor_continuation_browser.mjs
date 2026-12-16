import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    awaitPublication,
} from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { installExchangeHold } from './editor_exchange_hold.mjs';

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
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await openSourcePane(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(":disabled");})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const inStory = (text) => storySource('', text);
        const starter = app.snapshot().projection;
        await click('.cm-content');
        await b.key('a', ['Control']);
        await b.type(inStory('Hello world.'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.') &&
                app.snapshot().preview === 'current',
        );
        await awaitPublication(b);
        check(
            await b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview,layers=w.document.querySelectorAll("#document svg.page foreignObject[data-glyphs] canvas"),first=p&&w.litrynPreviewInstallation.diagnostic(p.publication,0,0);return layers.length>0&&!!first&&/^g[0-9]+$/.test(first.outline)&&first.fields.length===15;})()`,
            ),
            'right pane paints actual native outlines',
        );
        const steps = app.snapshot().cursor;
        for (let i = steps; i > 0; i--) {
            // Undo is disabled while the previous step's publication is composed.
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('edit.undo')}).disabled`),
            );
            await click(hook('edit.undo'));
            // Typed one character per step, intermediate sources need not compose.
            await b.wait(() => app.snapshot().cursor === i - 1);
        }
        await b.wait(() => app.snapshot().preview === 'current');
        check(app.snapshot().projection === starter, 'Undo restores the exact starter');
        for (let i = 0; i < steps; i++) {
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('edit.redo')}).disabled`),
            );
            await click(hook('edit.redo'));
            await b.wait(() => app.snapshot().cursor === i + 1);
        }
        await b.wait(() => app.snapshot().preview === 'current');
        check(
            app.snapshot().projection === inStory('Hello world.'),
            'Redo restores exact typed source',
        );
        await awaitPublication(b);
        await b.evaluate(
            `(()=>{const button=document.createElement('button');button.id='continuation-clipboard-fixture';button.textContent='Set test clipboard';button.style='position:fixed;top:0;left:0;z-index:99';window.clipboardSeeded=false;button.onclick=()=>navigator.clipboard.writeText('river').then(()=>window.clipboardSeeded=true);document.body.append(button);})()`,
        );
        await click('#continuation-clipboard-fixture');
        await b.wait(() => b.evaluate('window.clipboardSeeded'));
        await b.evaluate('document.querySelector("#continuation-clipboard-fixture").remove()');
        const rootPoint = await b.evaluate(
            `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),at=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;if(!n(120))throw Error('No direct root cells');const x=Number(v.getBigInt64(at+48,true))/4294967296+(Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296)*0.2,y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};})()`,
        );
        await b.click(rootPoint.x, rootPoint.y);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection`,
            ),
        );
        await b.evaluate(
            `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;w.__events=[];for(const t of ['focus','keydown','beforeinput','input'])w.addEventListener(t,e=>w.__events.push({t,trusted:e.isTrusted,type:e.inputType,data:e.data,key:e.key,cancelable:e.cancelable,composing:e.isComposing,hasFocus:w.document.hasFocus(),focus:w.document.activeElement?.outerHTML.slice(0,120)}),true);})()`,
        );
        // Delay actual mutation/render replies, and the render a typed command's exchange carries
        // after its reply; never synthesize a positive input.
        await b.evaluate(`(${installExchangeHold.toString()})()`);
        await b.evaluate(
            `(()=>{window.__exchangeHold=()=>new Promise(resolve=>setTimeout(resolve,350));const original=window.fetch.bind(window);window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='command'||String(args[0])==='render')await new Promise(resolve=>setTimeout(resolve,350));return response;};})()`,
        );
        await b.type('X');
        for (const letter of 'abcdef') await b.type(letter);
        try {
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('XabcdefHello world.') &&
                    app.snapshot().preview === 'current',
            );
        } catch (e) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    browser: await b.evaluate(
                        `({continuation:window.__continuationEvents,notice:document.querySelector(${jsHook('status.notice')}).textContent,focus:document.activeElement.outerHTML.slice(0,140),events:document.querySelector(${jsHook('preview.frame')}).contentWindow.__events,status:document.querySelector('footer')?.textContent,observe:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe()})`,
                    ),
                }),
            );
            throw e;
        }
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection`,
            ),
        );
        await b.type('Y');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('XabcdefYHello world.') &&
                app.snapshot().preview === 'current',
        );
        // The caret steps away and back, so P opens an Undo step of its own instead of continuing
        // the typed word's (EDITOR_APP "Typing and Undo"). The server's state leads the page's,
        // whose replies are delayed: the arrows wait for the page to hold Y's revision and its
        // relocated caret, or the page refuses them while Y's edit lands.
        await b.wait(() =>
            b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&!!p.observe().nativeSelection})()`,
            ),
        );
        await b.key('ArrowLeft');
        await b.key('ArrowRight');
        const beforePaste = app.snapshot();
        await b.type('P');
        // While P's edit lands the page's field keeps the keyboard; the continuation holds input.
        await b.wait(() =>
            b.evaluate(
                `window.litrynEditorFrame.continuing(document.querySelector(${jsHook('preview.frame')}).contentWindow)`,
            ),
        );
        await b.evaluate(
            `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,sink=d.activeElement;window.pendingPaste=null;sink.addEventListener('paste',event=>{window.pendingPaste={trusted:event.isTrusted,text:event.clipboardData?.getData('text/plain'),active:d.activeElement===sink&&sink.id==='litryn-input',editContext:!!sink.editContext};},{once:true});})()`,
        );
        await b.key('v', ['Control']);
        check(
            await b.evaluate(
                'pendingPaste?.trusted&&pendingPaste?.active&&pendingPaste?.text==="river"',
            ),
            'a real trusted paste reaches the page field while the continuation holds input',
        );
        try {
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('XabcdefYPriverHello world.') &&
                    app.snapshot().preview === 'current',
            );
        } catch (error) {
            console.error(
                JSON.stringify({
                    case: 'pending-native-paste',
                    source: app.snapshot().projection,
                    before: beforePaste,
                    after: app.snapshot(),
                    ui: await b.evaluate(
                        `({paste:pendingPaste,notice:document.querySelector(${jsHook('status.notice')}).textContent})`,
                    ),
                }),
            );
            throw error;
        }
        check(
            app.snapshot().cursor === beforePaste.cursor + 2,
            `pending paste remains its own one-step literal transaction (history ${beforePaste.cursor} to ${app.snapshot().cursor})`,
        );
        for (let cursor = app.snapshot().cursor; cursor > beforePaste.cursor; cursor--) {
            await click(hook('edit.undo'));
            await b.wait(
                () => app.snapshot().cursor === cursor - 1 && app.snapshot().preview === 'current',
            );
        }
        check(
            app.snapshot().source === beforePaste.source,
            'Undo pending paste and initial edit restores exact source',
        );
        console.log(
            JSON.stringify({
                pendingPaste: true,
                exactUndo: true,
                gesture: await b.evaluate('pendingPaste'),
            }),
        );
        await b.wait(() =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)};})()`,
            ),
        );
        // Just past the story's eighth character, wherever it stands now.
        const resumePoint = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+32)!==8||(n(at+80)&2))continue;const svg=w.document.querySelectorAll('svg.page')[n(at+8)],p=new w.DOMPoint(q(at+48)+(q(at+64)-q(at+48))*.2,(q(at+56)+q(at+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('Missing restored native location');})()`,
            );
        const resumedPoint = await resumePoint();
        await b.click(resumedPoint.x, resumedPoint.y);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection`,
            ),
        );
        await b.type('Q');
        await b.wait(() => app.snapshot().projection === inStory('XabcdefYQHello world.'));
        for (const letter of 'rst') await b.type(letter);
        // Going to Source moves no caret of the page's: what still waits lands there.
        await click('.cm-content');
        await b.wait(() => app.snapshot().projection === inStory('XabcdefYQrstHello world.'));
        await b.wait(() => app.snapshot().preview === 'current');
        await b.wait(() =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)};})()`,
            ),
        );
        check(
            await b.evaluate('!!document.activeElement.closest(".cm-editor")'),
            'the letters landing leave the keyboard in Source',
        );
        const again = await resumePoint();
        await b.click(again.x, again.y);
        await b.type('u');
        await b.wait(() => app.snapshot().projection === inStory('XabcdefYuQrstHello world.'));
        for (const letter of 'vwx') await b.type(letter);
        // Escape gives up what still waits.
        await b.key('Escape');
        await b.wait(() => app.snapshot().preview === 'current');
        await b.wait(() =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)};})()`,
            ),
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('status.notice')}).textContent.includes("could not be placed")`,
            ),
        );
        check(
            app.snapshot().projection === inStory('XabcdefYuQrstHello world.'),
            'Interrupted continuation does not redirect queued text',
        );
        await click(hook('problems.toggle'));
        // What could not be placed is there to read and copy, until it is dismissed (below).
        const kept = () =>
            b.evaluate(
                `(()=>{const at=(name)=>document.querySelector('[data-test="problems.'+name+'"]');return{shown:at('unsent').getClientRects().length>0,text:at('unsent-text').value,keys:!at('unsent-keys').hidden}})()`,
            );
        check(
            JSON.stringify(await kept()) ===
                JSON.stringify({ shown: true, text: 'vwx', keys: false }),
            'Problems shows the interrupted text',
        );
        await click(hook('problems.recovery-bundle'));
        await b.wait(async () => {
            try {
                const fs = await import('node:fs/promises');
                const name = (await fs.readdir(b.downloadDir)).find((name) =>
                    name.endsWith('.json'),
                );
                return (
                    !!name &&
                    !!JSON.parse(await fs.readFile(path.join(b.downloadDir, name), 'utf8'))
                        .acknowledgedSource
                );
            } catch {
                return false;
            }
        });
        const fs = await import('node:fs/promises');
        const recoveryFiles = await fs.readdir(b.downloadDir);
        const recovery = JSON.parse(
            await fs.readFile(
                path.join(
                    b.downloadDir,
                    recoveryFiles.find((name) => name.endsWith('.json')),
                ),
                'utf8',
            ),
        );
        check(
            Buffer.from(recovery.acknowledgedSource.bytes, 'base64').toString() ===
                app.snapshot().projection,
            'Recovery keeps exact acknowledged source',
        );
        check(
            recovery.unsentVisualText === 'vwx',
            'Recovery retains each interrupted literal exactly once',
        );
        await click(hook('problems.unsent-dismiss'));
        await b.wait(async () => !(await kept()).shown);
        check(
            await b.evaluate(`document.querySelector(${jsHook('status.notice')}).hidden`),
            'Dismissed typing is not mentioned again',
        );
        await b.screenshot(
            `/tmp/litryn-editor-continuation-${b.firefox ? 'firefox' : 'chrome'}.png`,
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                source: app.snapshot().projection,
                revision: app.snapshot().revision,
                history: app.snapshot().steps,
                sourceUndoRedo: true,
                nativeOutlines: true,
            }),
        );
    });
} finally {
    await app.close();
}
