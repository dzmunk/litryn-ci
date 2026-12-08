import { openSourcePane } from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
// Actual OS IME, production two-pane app. Evidence is bounded fixture-only data.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withFirefoxIme, pause } from './ime_platform_driver.mjs';
import { withChromeIme } from './ime_platform_chrome_driver.mjs';
import { jsHook } from './editor_hooks.mjs';
const chrome = process.argv.includes('--chrome');
const evidence =
    process.argv.find((a) => a.endsWith('.json')) ||
    `/tmp/litryn-editor-ime-${chrome ? 'chrome' : 'firefox'}.json`;
const app = await launchEditor({
    worker: 'build-native-edit/litryn_editor_worker',
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: Array(4).fill(path.resolve('tests/fonts/droid-japanese/DroidSansJapanese.ttf')),
});
const result = { status: 'UNRUN', histories: [] };
try {
    await (chrome ? withChromeIme : withFirefoxIme)(async (b) => {
        result.platform = b.platform;
        const wait = async (predicate) => {
            for (let i = 0; i < 400; i++) {
                if (await predicate()) return;
                await pause(25);
            }
            throw Error('Application IME did not converge');
        };
        const key = async (value, control = false) => {
            if (chrome) {
                await b.call('Input.dispatchKeyEvent', {
                    type: 'keyDown',
                    key: value,
                    modifiers: control ? 2 : 0,
                    windowsVirtualKeyCode: { a: 65, Home: 36, ArrowRight: 39 }[value],
                });
                await b.call('Input.dispatchKeyEvent', {
                    type: 'keyUp',
                    key: value,
                    modifiers: control ? 2 : 0,
                });
            } else {
                const v = { Home: '\uE011', ArrowRight: '\uE014' }[value] || value;
                await b.call('input.performActions', {
                    context: b.context,
                    actions: [
                        {
                            type: 'key',
                            id: 'keyboard',
                            actions: [
                                ...(control ? [{ type: 'keyDown', value: '\uE009' }] : []),
                                { type: 'keyDown', value: v },
                                { type: 'keyUp', value: v },
                                ...(control ? [{ type: 'keyUp', value: '\uE009' }] : []),
                            ],
                        },
                    ],
                });
            }
        };
        const click = async (selector) => {
            const p = await b.evaluate(
                `(()=>{const source=${JSON.stringify(selector)}==='.cm-content',r=document.querySelector(source?'.cm-scroller':${JSON.stringify(selector)}).getBoundingClientRect();return{x:source?r.x+80:r.x+r.width/2,y:source?r.y+40:r.y+r.height/2};})()`,
            );
            await b.click(p);
        };
        const ready = async () => {
            await wait(() => app.snapshot().preview === 'current');
            await wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.isActive()`,
                ),
            );
        };
        await b.navigate(app.url);
        await openSourcePane(b);
        await wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        b.focus();
        await click('.cm-content');
        await key('a', true);
        await b.type('ああ');
        await ready();
        await key('Home', true);
        await key('ArrowRight');
        const trace = async (visual) =>
            b.evaluate(
                `(()=>{window.imeTrace=[];const d=${visual ? `document.querySelector(${jsHook('preview.frame')}).contentDocument` : 'document'};const s=d.querySelector(${JSON.stringify(visual ? '[aria-label="Committed native text input"]' : '.cm-content')});const record=e=>{if(imeTrace.length<128)imeTrace.push({type:e.type,trusted:e.isTrusted,data:e.data??null,text:e.text??null,inputType:e.inputType??null,composing:e.isComposing??null,formats:e.getTextFormats?.().length??null});};for(const t of ['compositionstart','compositionupdate','compositionend','beforeinput','input'])s.addEventListener(t,record,true);if(s.editContext)for(const t of ['compositionstart','compositionend','textupdate','textformatupdate'])s.editContext.addEventListener(t,record);return {editContext:!!s.editContext,focused:s.ownerDocument.activeElement===s};})()`,
            );
        const exercise = async (kind, expected, cancel = false) => {
            result.current = kind;
            result.surface = await trace(kind.startsWith('visual'));
            const before = app.snapshot();
            const originalSelection = kind.startsWith('visual')
                ? await b.evaluate(
                      `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection`,
                  )
                : null;
            await b.keys('anthy', 'n', 'i', 'h', 'o', 'n', 'space');
            let events = await b.evaluate('imeTrace');
            result.preeditEvents = events;
            assert(
                events.some((e) => e.type === 'compositionstart' && e.trusted),
                'trusted composition start',
            );
            assert.equal(app.snapshot().revision, before.revision, 'preedit source unchanged');
            assert.equal(app.snapshot().cursor, before.cursor, 'preedit history unchanged');
            for (const field of ['publication', 'generation', 'attempt'])
                assert.equal(
                    app.snapshot()[field],
                    before[field],
                    'preedit performs no native publication work',
                );
            await b.keys('anthy', ...(cancel ? ['Escape', 'Escape'] : ['Return']));
            result.failureEvents = await b.evaluate('imeTrace');
            if (cancel) {
                await pause(150);
                assert.equal(app.snapshot().revision, before.revision);
                assert.equal(app.snapshot().cursor, before.cursor);
                if (originalSelection)
                    assert.deepEqual(
                        await b.evaluate(
                            `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection`,
                        ),
                        originalSelection,
                        'Cancelled composition preserves original exact range',
                    );
            } else {
                await wait(
                    () =>
                        app.snapshot().projection === expected &&
                        app.snapshot().preview === 'current',
                );
                assert.equal(BigInt(app.snapshot().revision), BigInt(before.revision) + 1n);
                assert.equal(app.snapshot().cursor, before.cursor + 1);
                await ready();
            }
            events = await b.evaluate('imeTrace');
            result.histories.push({
                kind,
                before: { revision: before.revision, cursor: before.cursor },
                after: { revision: app.snapshot().revision, cursor: app.snapshot().cursor },
                source: app.snapshot().projection,
                events,
            });
            b.engine(b.originalEngine);
        };
        await exercise('source-commit', 'あ日本あ');
        await b.type('本');
        await wait(
            () =>
                app.snapshot().projection === 'あ日本本あ' && app.snapshot().preview === 'current',
        );
        await exercise('source-cancel', '', true);
        await b.type('本');
        await wait(
            () =>
                app.snapshot().projection === 'あ日本本本あ' &&
                app.snapshot().preview === 'current',
        );
        const page =
            String.raw`\style(basic,font-family:"Tinos",font-size:12pt)
\document(style:basic)
\paginate(main,width:3in,height:1in,margin:(top:0.25in,right:0.25in,bottom:0.5in)){}` +
            '\n\nああ\n\nああ\n\n';
        await click('.cm-content');
        await key('a', true);
        await b.type(page + 'ああ');
        await wait(() => app.snapshot().projection === page + 'ああ');
        await ready();
        const point = await b.evaluate(
            `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),a=w.litrynFlatPacket(d.native),v=new DataView(a.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at)!==2)continue;const pg=n(at+8);if(pg===0)throw Error('Need later page');const x=Number(v.getBigInt64(at+48,true))/2**32+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/2**32*.8,y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/2**33;const svg=w.document.querySelector('section[data-page="'+pg+'"] svg');svg.scrollIntoView({block:'center'});const p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('No third root target');})()`,
        );
        await b.click(point);
        await exercise('visual-commit', page + 'あ日本あ');
        await b.type('本');
        await wait(
            () =>
                app.snapshot().projection === page + 'あ日本本あ' &&
                app.snapshot().preview === 'current',
        );
        await ready();
        await exercise('visual-cancel', '', true);
        await b.type('本');
        await wait(
            () =>
                app.snapshot().projection === page + 'あ日本本本あ' &&
                app.snapshot().preview === 'current',
        );
        await ready();
        const header = page.slice(0, page.indexOf('\n\n') + 2);
        const crossSource = header + 'ああ\n\nああ\n\nああ';
        const endpoint = async (target) =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),a=w.litrynFlatPacket(d.native),v=new DataView(a.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at)!==${target})continue;const pg=n(at+8),x=Number(v.getBigInt64(at+48,true))/2**32+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/2**32*.8,y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/2**33,svg=w.document.querySelector('section[data-page="'+pg+'"] svg');svg.scrollIntoView({block:'center'});const p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('Missing root endpoint');})()`,
            );
        for (const mode of ['cross', 'reverse', 'cancel-cross']) {
            await click('.cm-content');
            await key('a', true);
            await b.type(crossSource);
            await wait(() => app.snapshot().projection === crossSource);
            await ready();
            await b.click(await endpoint(mode === 'reverse' ? 2 : 0));
            await b.click(await endpoint(mode === 'reverse' ? 0 : 2), true);
            await wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection?.collapsed===false`,
                ),
            );
            const selection = await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection`,
            );
            assert.notEqual(
                selection.anchorTarget,
                selection.focusTarget,
                'Different root Text targets selected',
            );
            await exercise('visual-' + mode, header + 'あ日本あ', mode === 'cancel-cross');
            if (mode !== 'cancel-cross') {
                await b.type('本');
                await wait(
                    () =>
                        app.snapshot().projection === header + 'あ日本本あ' &&
                        app.snapshot().preview === 'current',
                );
                await ready();
            }
        }
        result.status =
            'PASS: seven real OS source/visual commit/cancel/cross/reverse histories with continued typing';
    });
} catch (error) {
    result.status = 'FAIL: ' + error.message;
    result.snapshot = app.snapshot();
    console.error(error);
    process.exitCode = 1;
} finally {
    await app.close();
    await fs.writeFile(evidence, JSON.stringify(result, null, 2) + '\n');
}
console.log(result.status);
