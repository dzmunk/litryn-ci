import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import { fixtures } from './editor_prose_fixtures.mjs';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import {
    chooseValue,
    awaitPublication,
    check,
    clickExample,
    compositionReady,
    commitField,
    openComposition,
    openSourcePane,
    queriesQuiet,
    showCompositionSource,
    closeEditStyle,
    openEditStyle,
    resetStyleField,
    setStyleField,
    styleOrigin,
    styleField,
    styleReady,
    styleRefusal,
    withEditorBrowser,
    applyStyle,
    styleRow,
    dockStyleLabels,
    downloadCheck,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, hookKey, jsFieldControl, jsHook, jsHookKey } from './editor_hooks.mjs';
const [
    worker = 'build-editor-typography-native/litryn_editor_worker',
    browser = 'google-chrome',
    editorAssets = process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets = process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets,
    inspectionAssets,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('dependencies/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await openSourcePane(b);
        const ready = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)};})()`,
            );
        await b.wait(ready);
        // Native settings values belong to one revision: they are read here only once the section
        // shows the current one, the last reading standing until then. History leaves the caret in
        // Source, whose paragraph Properties then shows: Document Settings shows the section again.
        const current = async () => {
            if (
                !(await b.evaluate(
                    `(()=>{const e=document.querySelector(${jsHook('composition.form')});return !!e&&e.getBoundingClientRect().height>0})()`,
                ))
            )
                await openComposition(b);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('composition.form')}).dataset.revision===${JSON.stringify(`${app.snapshot().document}:${app.snapshot().revision}`)}`,
                ),
            );
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.disabled&&e.getBoundingClientRect().width>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // A document something was written in is asked about before another replaces it.
        const { source: untouched } = app.snapshot();
        await b.clickElement('.cm-content');
        await b.type('x');
        await b.wait(() => app.snapshot().source !== untouched);
        await b.wait(ready);
        await click(hook('file.examples'));
        await b.screenshot(
            `/tmp/litryn-typography-${b.firefox ? 'firefox' : 'chrome'}-examples.png`,
        );
        await b.evaluate('window.confirm=()=>false');
        await clickExample(b, 'English spacing');
        check(app.snapshot().document === '1', 'Dirty document refusal preserves identity');
        await b.evaluate('window.confirm=()=>true');
        await clickExample(b, 'English spacing');
        await b.wait(() => app.snapshot().document === '2' && app.snapshot().preview === 'current');
        await b.wait(ready);
        const original = app.snapshot().source;
        check(
            original ===
                (await fs.readFile('examples/editor-typography.litryn')).toString('base64'),
            'Named example opens exact intended fixture',
        );
        check(app.snapshot().steps === 0, 'Opening example resets history normally');
        check(app.snapshot().usage.spaces === 0, 'Start has zero adjusted spaces');
        await openComposition(b);
        await current();
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(fieldControl('typography.alignment'))}).disabled`,
            ),
        );
        await showCompositionSource(b);
        await b.wait(() =>
            b.evaluate(
                // The first setting the document declares: defaults are not restated in source.
                'document.activeElement.closest(".cm-editor")!==null&&getSelection().toString()==="(min: 75%, max: 150%)"',
            ),
        );
        check(
            app.snapshot().source === original && app.snapshot().steps === 0,
            'Source reveal uses native projection without history',
        );
        await compositionReady(b, fieldControl('typography.alignment'));
        await chooseValue(b, fieldControl('typography.alignment'), '1');
        await b.wait(() => app.snapshot().steps === 1 && app.snapshot().preview === 'current');
        await b.wait(ready);
        check(app.snapshot().usage.spaces > 0, 'Native justification has a real effect');
        const justified = app.snapshot().source;
        check(
            Buffer.from(justified, 'base64').toString() ===
                Buffer.from(original, 'base64')
                    .toString()
                    .replace('\\document(', '\\document(align: justify, '),
            'Settings changes only the intended value',
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(fieldControl('typography.alignment'))}).value==="1"`,
            ),
        );
        await b.screenshot(`/tmp/litryn-typography-${b.firefox ? 'firefox' : 'chrome'}-panel.png`);
        const witness = { ...app.snapshot().usage };
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().source === original && app.snapshot().preview === 'current',
        );
        await click(hook('edit.redo'));
        await b.wait(
            () => app.snapshot().source === justified && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await current();
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(fieldControl('typography.word-spacing-max'))}).disabled`,
            ),
        );
        await compositionReady(b, fieldControl('typography.word-spacing-max'));
        await b.evaluate(
            `document.querySelector(${JSON.stringify(fieldControl('typography.word-spacing-max'))}).value="100"`,
        );
        await commitField(b, fieldControl('typography.word-spacing-max'));
        await b.wait(() => app.snapshot().steps === 2 && app.snapshot().preview === 'current');
        // Optimized breaking may still shrink spaces; zero capacity means min and max both 100%.
        await b.wait(ready);
        await current();
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(fieldControl('typography.word-spacing-min'))}).disabled`,
            ),
        );
        await compositionReady(b, fieldControl('typography.word-spacing-min'));
        await b.evaluate(
            `document.querySelector(${JSON.stringify(fieldControl('typography.word-spacing-min'))}).value="100"`,
        );
        await commitField(b, fieldControl('typography.word-spacing-min'));
        await b.wait(() => app.snapshot().steps === 3 && app.snapshot().preview === 'current');
        check(app.snapshot().usage.spaces === 0, 'Zero capacity remains zero effect');
        const zeroWitness = { ...app.snapshot().usage };
        // A signed range part writes only itself: letter spacing's minimum, then Undo.
        const zeroSource = app.snapshot().source;
        await b.wait(ready);
        await current();
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(fieldControl('typography.letter-spacing-min'))}).disabled`,
            ),
        );
        await compositionReady(b, fieldControl('typography.letter-spacing-min'));
        await b.evaluate(
            `document.querySelector(${JSON.stringify(fieldControl('typography.letter-spacing-min'))}).value="-0.4"`,
        );
        await commitField(b, fieldControl('typography.letter-spacing-min'));
        await b.wait(() => app.snapshot().steps === 4 && app.snapshot().preview === 'current');
        const lettered = Buffer.from(app.snapshot().source, 'base64').toString();
        check(
            /letter-spacing:\s*\(min:\s*-0\.4%\)/.test(lettered) &&
                lettered.replace(/letter-spacing:\s*\(min:\s*-0\.4%\),\s*/, '') ===
                    Buffer.from(zeroSource, 'base64').toString(),
            'A letter spacing minimum writes only itself',
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(fieldControl('typography.letter-spacing-min'))}).value==="-0.4"`,
            ),
        );
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().source === zeroSource && app.snapshot().preview === 'current',
        );
        // Undo keeps the step for Redo: `steps` counts it, `cursor` stands before it. A wait for a
        // step count would already hold here, so each write below waits for its own effect.
        check(
            app.snapshot().steps === 4 && app.snapshot().cursor === 3,
            'Undo keeps the undone step for Redo',
        );
        // Desired word spacing is a field of its own; past the max (here 100%) it is refused under
        // the field, and Source is unchanged.
        await b.wait(ready);
        await current();
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(fieldControl('typography.word-spacing-desired'))}).disabled`,
            ),
        );
        check(
            await b.evaluate(
                `document.querySelector(${JSON.stringify(fieldControl('typography.word-spacing-desired'))}).value==="100"`,
            ),
            'Desired word spacing reads its value',
        );
        await compositionReady(b, fieldControl('typography.word-spacing-desired'));
        await b.evaluate(
            `document.querySelector(${JSON.stringify(fieldControl('typography.word-spacing-desired'))}).value="101"`,
        );
        await commitField(b, fieldControl('typography.word-spacing-desired'));
        await b.wait(() =>
            b.evaluate(
                `/min ≤ desired ≤ max/.test(document.querySelector(${jsHookKey('typography.setting-error', 'word-spacing.desired')}).textContent)`,
            ),
        );
        check(app.snapshot().source === zeroSource, 'A desired value past max writes nothing');
        await openComposition(b);
        await current();
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(fieldControl('typography.word-spacing-max'))}).disabled`,
            ),
        );
        await compositionReady(b, fieldControl('typography.word-spacing-max'));
        await b.evaluate(
            `document.querySelector(${JSON.stringify(fieldControl('typography.word-spacing-max'))}).value="150"`,
        );
        // Undo keeps steps for Redo, so wait for this write's own effect.
        const maxFrom = app.snapshot().cursor,
            maxSource = app.snapshot().source;
        await commitField(b, fieldControl('typography.word-spacing-max'));
        try {
            await b.wait(
                () =>
                    app.snapshot().source !== maxSource &&
                    app.snapshot().cursor === maxFrom + 1 &&
                    app.snapshot().preview === 'current',
            );
        } catch (error) {
            console.error({
                settingsSelection: app.snapshot(),
                feedback: await b.evaluate(
                    `({notice:document.querySelector(${jsHook('status.notice')}).textContent,action:document.querySelector(${jsHook('typography.action-error')}).textContent,field:document.querySelector(${jsHookKey('typography.setting-error', 'word-spacing.max')}).textContent,paragraph:document.querySelector(${jsHook('paragraph.error')}).textContent})`,
                ),
            });
            throw error;
        }
        await b.wait(ready);
        // Choose editable endpoints from the current native packet, not browser text geometry.
        await click(hook('properties.toggle'));
        await b.wait(ready);
        const edge = async (position, after) =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+32)+(${after}?n(at+40):0)!==${position})continue;const x=Number(v.getBigInt64(at+48,true))/4294967296+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296*(${after}?0.8:0.2),y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('No native edge');})()`,
            );
        await b.drag(await edge(0, false), await edge(10, true));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false`,
            ),
        );
        await b.screenshot(
            `/tmp/litryn-typography-${b.firefox ? 'firefox' : 'chrome'}-selection.png`,
        );
        const beforeVisual = app.snapshot().source;
        await b.type('X');
        try {
            await b.wait(
                () =>
                    app.snapshot().projection.includes('X begins with') &&
                    app.snapshot().preview === 'current',
            );
        } catch (error) {
            console.error(
                await b.evaluate(
                    `({active:document.activeElement?.outerHTML.slice(0,120),frameActive:document.querySelector(${jsHook('preview.frame')}).contentDocument.activeElement?.outerHTML.slice(0,160),notice:document.querySelector(${jsHook('status.notice')}).textContent,observation:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().input})`,
                ),
            );
            console.error({
                status: app.snapshot().status,
                revision: app.snapshot().revision,
                steps: app.snapshot().steps,
            });
            throw error;
        }
        check(
            app.snapshot().projection.includes('X begins with'),
            'A selection on the reflowed page replaces the logical word once',
        );
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().source === beforeVisual && app.snapshot().preview === 'current',
        );
        // Edit the same setting as source using the real source Find/selection flow.
        await click(hook('source.editor'));
        await b.key('Home', ['Control']);
        await b.key('f', ['Control']);
        await click(hook('search.text'));
        await b.key('a', ['Control']);
        await b.type('align: justify');
        await click(`${hook('search.panel')} summary`);
        await click(hook('search.replacement'));
        await b.type('align: start');
        await click(hook('search.replace-all'));
        await click(hook('search.close'));
        await b.wait(
            () =>
                app.snapshot().projection.includes('align: start') &&
                app.snapshot().preview === 'current',
        );
        await openComposition(b);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(fieldControl('typography.alignment'))}).value==="0"`,
            ),
        );
        await click(hook('properties.toggle'));
        const exact = app.snapshot().source;
        const before = new Set(await fs.readdir(b.downloadDir));
        await click(
            (await b.evaluate(`document.querySelector(${jsHook('file.download-source')}).hidden`))
                ? hook('file.save-source')
                : hook('file.download-source'),
        );
        await b.wait(() => app.snapshot().exported);
        const whole = downloadCheck(
            b.downloadDir,
            before,
            '.litryn',
            Buffer.from(exact, 'base64').length,
        );
        let downloaded;
        await b.wait(async () => !!(downloaded = await whole()));
        check(
            (await fs.readFile(downloaded)).toString('base64') === exact,
            'Downloaded source is exact',
        );
        await b.files(hook('file.open-input'), [downloaded]);
        await b.wait(() => app.snapshot().document === '3');
        check(app.snapshot().source === exact, 'Reopened source is exact');
        check(
            !app.snapshot().trusted && app.snapshot().steps === 0,
            'Reopen uses normal consent and history lifecycle',
        );
        if (!app.snapshot().authorized) await click(hook('scripts.trust'));
        await b.wait(() => app.snapshot().authorized && app.snapshot().preview === 'current');
        await b.wait(ready);
        check(app.snapshot().usage.spaces === 0, 'Reopened Start policy is active');
        // Compare hyphenation off and Auto under Justify with the one optimized line breaking.
        await openComposition(b);
        await b.wait(ready);
        await current();
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(fieldControl('typography.alignment'))}).disabled`,
            ),
        );
        await compositionReady(b, fieldControl('typography.alignment'));
        await chooseValue(b, fieldControl('typography.alignment'), '1');
        await b.wait(() => app.snapshot().preview === 'current' && app.snapshot().usage.spaces > 0);
        await b.wait(ready);
        // Hyphenation is on by default: turn it off for the plain lines.
        const choose = async (value) => {
            await current();
            await b.wait(() =>
                b.evaluate(
                    `!document.querySelector(${JSON.stringify(fieldControl('typography.hyphenation'))}).disabled`,
                ),
            );
            await compositionReady(b, fieldControl('typography.hyphenation'));
            const before = app.snapshot().source;
            await chooseValue(b, fieldControl('typography.hyphenation'), String(value));
            await b.wait(
                () => app.snapshot().source !== before && app.snapshot().preview === 'current',
            );
            await awaitPublication(b);
            await b.wait(ready);
        };
        await choose('0');
        const lineStarts = () =>
            b.evaluate(
                `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=(await ${snapshotExpression('w')}),v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,lines=new Map();for(let i=0;i<n(120);i++){const at=base+i*96,line=n(at+16),start=n(at+32);lines.set(line,Math.min(lines.get(line)??Infinity,start));}return [...lines].sort((a,b)=>a[0]-b[0]);})()`,
            );
        const plainLines = await lineStarts(),
            plainSource = app.snapshot().source;
        check(app.snapshot().usage.optimized, 'Optimized line breaking is the only composition');
        await choose('1');
        const optimizedSource = app.snapshot().source,
            optimizedWitness = { ...app.snapshot().usage },
            optimizedLines = await lineStarts();
        check(
            Buffer.from(optimizedSource, 'base64').toString() ===
                Buffer.from(plainSource, 'base64')
                    .toString()
                    .replace('hyphenate: false', 'hyphenate: true'),
            'Hyphenation command preserves unrelated bytes',
        );
        check(optimizedWitness.automaticBreaks > 0, 'Automatic hyphenation selected real marks');
        check(
            optimizedWitness.certified > 0 && optimizedWitness.states > 0,
            'Interactive search actually ran',
        );
        check(
            JSON.stringify(optimizedLines) !== JSON.stringify(plainLines),
            'Actual selected native line boundaries differ',
        );
        await b.screenshot(
            `/tmp/litryn-typography-${b.firefox ? 'firefox' : 'chrome'}-optimized.png`,
        );
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().source === plainSource && app.snapshot().preview === 'current',
        );
        await click(hook('edit.redo'));
        await b.wait(
            () => app.snapshot().source === optimizedSource && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await click(hook('properties.toggle'));
        await b.drag(await edge(0, false), await edge(10, true));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false`,
            ),
        );
        await b.type('X');
        await b.wait(
            () =>
                app.snapshot().projection.includes('X begins with') &&
                app.snapshot().preview === 'current',
        );
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().source === optimizedSource && app.snapshot().preview === 'current',
        );
        // Chrome may reuse the download filename; remove only this test's first artifact.
        await fs.unlink(downloaded);
        // A completed file transfer precedes the application's save acknowledgement. Hold that
        // real response: an Open made meanwhile waits for it and is sent after it.
        await b.evaluate(
            `(()=>{const original=window.fetch.bind(window);window.__saveMarkHeld=false;window.__saveMarkReleased=false;window.__opens=[];window.fetch=async(...args)=>{if(String(args[0])==='open')window.__opens.push(window.__saveMarkReleased?'after':'during');const response=await original(...args);if(String(args[0])==='command'&&JSON.parse(args[1].body).kind==='mark'&&!window.__saveMarkHeld){window.__saveMarkHeld=true;await new Promise(resolve=>window.__releaseSaveMark=()=>{window.__saveMarkReleased=true;resolve();});}return response;};})()`,
        );
        const previousDownloads = new Set(await fs.readdir(b.downloadDir));
        await click(
            (await b.evaluate(`document.querySelector(${jsHook('file.download-source')}).hidden`))
                ? hook('file.save-source')
                : hook('file.download-source'),
        );
        const optimizedWhole = downloadCheck(
            b.downloadDir,
            previousDownloads,
            '.litryn',
            Buffer.from(optimizedSource, 'base64').length,
        );
        let optimizedFile;
        await b.wait(async () => !!(optimizedFile = await optimizedWhole()));
        check(
            (await fs.readFile(optimizedFile)).toString('base64') === optimizedSource,
            'Optimized download has exact source',
        );
        await b.wait(() => b.evaluate('window.__saveMarkHeld'));
        const pendingSaveSource = app.snapshot().source,
            pendingSaveHistory = app.snapshot().steps;
        // Open while the save is acknowledged: it waits for the save and is served after it
        // (EDITOR_APP "Protocol"), neither refusing nor changing anything meanwhile.
        await b.files(hook('file.open-input'), [optimizedFile]);
        await new Promise((resolve) => setTimeout(resolve, 500));
        check(
            app.snapshot().document === '3' &&
                app.snapshot().source === pendingSaveSource &&
                app.snapshot().steps === pendingSaveHistory &&
                (await b.evaluate('window.__opens.length')) === 0,
            'An Open made during a save waits without source/history mutation',
        );
        await b.evaluate('window.__releaseSaveMark()');
        try {
            await b.wait(() => app.snapshot().document === '4');
        } catch (error) {
            const s = app.snapshot();
            console.error(
                JSON.stringify({
                    phase: 'optimized-reopen',
                    document: s.document,
                    revision: s.revision,
                    preview: s.preview,
                    cursor: s.cursor,
                    ui: await b.evaluate(
                        `({busy:document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy'),notice:document.querySelector(${jsHook('status.notice')})?.textContent,diagnostics:document.querySelector(${jsHook('problems.diagnostics')})?.textContent.slice(0,8000),identity:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.identity})`,
                    ),
                }),
            );
            await b.screenshot(
                `/tmp/litryn-optimized-reopen-failure-${b.firefox ? 'firefox' : 'chrome'}.png`,
            );
            throw error;
        }
        check(
            app.snapshot().source === optimizedSource && !app.snapshot().trusted,
            'Optimized reopen retains exact untrusted source',
        );
        check(
            (await b.evaluate('JSON.stringify(window.__opens)')) === '["after"]',
            'The Open is sent once, after the save it waited for',
        );
        if (!app.snapshot().authorized) await click(hook('scripts.trust'));
        await b.wait(() => app.snapshot().authorized && app.snapshot().preview === 'current');
        await b.wait(ready);
        await awaitPublication(b);
        check(
            app.snapshot().usage.optimized &&
                JSON.stringify(await lineStarts()) === JSON.stringify(optimizedLines),
            'Reopened optimized document selects identical native boundaries',
        );
        // Certified fitting now admits this original Book control inside its budget.
        await openComposition(b);
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(fieldControl('typography.alignment'))}).disabled`,
            ),
        );
        const beforeBook = app.snapshot();
        await click(hook('composition.starting-sets'));
        await click(hook('typography.preset-book'));
        await b.wait(
            () =>
                app.snapshot().revision !== beforeBook.revision &&
                app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await awaitPublication(b);
        check(
            app.snapshot().usage.automaticBreaks > 0 &&
                app.snapshot().usage.optical > 0 &&
                app.snapshot().cursor === beforeBook.cursor + 1,
            'Original Book preset now prepares with real effects',
        );
        await click(hook('properties.toggle'));
        // The frozen 100-prose case is a positive capacity journey, and so is the unchanged
        // formatting-leaf stress body.
        const stressSource = fixtures(1)
            .find((row) => row.name === 'formatting-leaves')
            .source.replace('hyphenate:true', 'hyphenate:false');
        const stressFile = path.join(b.downloadDir, 'stress-control.litryn');
        await fs.writeFile(stressFile, stressSource);
        const stressDocument = app.snapshot().document;
        await b.files(hook('file.open-input'), [stressFile]);
        await b.wait(() => app.snapshot().document !== stressDocument);
        if (!app.snapshot().authorized) await click(hook('scripts.trust'));
        await b.wait(() => app.snapshot().authorized && app.snapshot().preview === 'current');
        await b.wait(ready);
        await openComposition(b);
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(fieldControl('typography.alignment'))}).disabled`,
            ),
        );
        const beforeStress = app.snapshot();
        await click(hook('composition.starting-sets'));
        await click(hook('typography.preset-book'));
        // One composition: lines beyond the spacing ranges are set and marked, never refused,
        // so the preset publishes. The stress body can outlast the usual wait on a loaded machine,
        // so it is given 30 s.
        try {
            await b.wait(
                () =>
                    app.snapshot().revision !== beforeStress.revision &&
                    app.snapshot().preview === 'current',
                1200,
            );
        } catch (error) {
            const now = app.snapshot();
            error.message += ` (stress control: revision ${beforeStress.revision} -> ${now.revision}, preview ${now.preview}, render status ${now.renderStatus})`;
            throw error;
        }
        check(app.snapshot().cursor === beforeStress.cursor + 1, 'The stress preset commits once');
        await click(hook('properties.toggle'));
        await click(hook('edit.undo'));
        await b.wait(
            () =>
                app.snapshot().source === beforeStress.source &&
                app.snapshot().preview === 'current',
        );
        await b.wait(ready);

        // The Headings walkthrough: its `for:` styles have no names, so Styles lists
        // them by what they style, and editing one restyles level 2 alone.
        {
            const headings = await fs.readFile('examples/headings.litryn', 'utf8');
            const text = () => Buffer.from(app.snapshot().source, 'base64').toString();
            const choose = (selector, value) => chooseValue(b, selector, value);
            await b.evaluate('window.confirm=()=>true');
            await click(hook('file.examples'));
            await clickExample(b, 'Headings');
            await b.wait(() => text() === headings && app.snapshot().preview === 'current');
            await b.wait(ready);
            const labels = ['No style', 'for \\heading', 'for \\heading(level: 2)', 'aside'];
            await styleRow(b, 'aside');
            check(
                JSON.stringify(await dockStyleLabels(b)) === JSON.stringify(labels),
                'The Styles dock lists the styles by what they style',
            );
            await b.clickElement(await styleRow(b, 'aside'));
            await b.key('F10', ['Shift']);
            check(
                await b.evaluate(`document.querySelector(${jsHook('styles.delete')}).disabled`),
                'A style applied to the heading is protected',
            );
            await click(hook('styles.duplicate'));
            const original = headings.split('\n')[7];
            const copied = headings.replace(
                original,
                original.replace('aside', 'aside-2') + '\n' + original,
            );
            await b.wait(() => text() === copied && app.snapshot().preview === 'current');
            const copyRow = await styleRow(b, 'aside-2');
            await b.clickElement(copyRow);
            await b.key('F10', ['Shift']);
            await click(hook('styles.delete'));
            await b.wait(() => text() === headings && app.snapshot().preview === 'current');
            await click(hook('edit.undo'));
            await b.wait(() => text() === copied && app.snapshot().preview === 'current');
            await click(hook('edit.undo'));
            await b.wait(() => text() === headings && app.snapshot().preview === 'current');
            await b.wait(ready);
            await b.clickElement(await styleRow(b, '#1'));
            await b.key('F10', ['Shift']);
            check(
                await b.evaluate(`document.querySelector(${jsHook('style.apply-story')}).disabled`),
                'A story is offered named styles only',
            );
            check(
                await b.evaluate(`document.querySelector(${jsHook('styles.duplicate')}).disabled`),
                'A selector cannot be duplicated',
            );
            await click(hook('styles.show-source'));
            const selectedStyle = () =>
                b.evaluate(
                    `(()=>{const v=document.querySelector('.cm-content')?.cmTile?.root?.view;if(!v?.hasFocus)return '';const s=v.state.selection.main;return v.state.sliceDoc(s.from,s.to)})()`,
                );
            await b.wait(selectedStyle);
            check(
                (await selectedStyle()) === headings.split('\n')[5],
                'The exact unnamed style declaration',
            );
            check(text() === headings, 'Showing the declaration leaves the source alone');
            // Edit Style lists the unnamed styles by what they style, and shows one by its key.
            await openEditStyle(b, '#1');
            await setStyleField(b, 'font-size', '20pt');
            await b.wait(
                () =>
                    text() === headings.replace('font-size: 16pt', 'font-size: 20pt') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            // An OpenType property is typed as its spelling (LANGUAGE §6); a word it does not
            // take changes nothing.
            await openEditStyle(b, '#1');
            await setStyleField(b, 'figures', 'tall');
            await b.wait(async () => (await styleRefusal(b)).length > 0);
            check(text() === headings.replace('font-size: 16pt', 'font-size: 20pt'), 'Refused');
            await setStyleField(b, 'figures', 'lining');
            await b.wait(
                () => /figures: ?lining/.test(text()) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            // `caps: all` sets letters as capitals (LANGUAGE §6), written as its spelling.
            await openEditStyle(b, '#1');
            await setStyleField(b, 'caps', 'all');
            await b.wait(() => /caps: ?all/.test(text()) && app.snapshot().preview === 'current');
            await b.wait(ready);
            // `features` lists the other OpenType tags (LANGUAGE §6) as its spelling; a tag
            // another property sets is refused before any edit.
            const capped = text();
            await openEditStyle(b, '#1');
            await setStyleField(b, 'features', '["liga"]');
            await b.wait(async () => (await styleRefusal(b)).length > 0);
            check(text() === capped, 'A tag ligatures sets is refused');
            await setStyleField(b, 'features', '["zero", "-calt"]');
            await b.wait(
                () =>
                    /features: ?\["zero", "-calt"\]/.test(text()) &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            // The Kerning field takes `optical` (LANGUAGE §6: spacing from the outlines).
            await openEditStyle(b, '#1');
            await setStyleField(b, 'kerning', 'optical');
            await b.wait(
                () => /kerning: ?optical/.test(text()) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            // Italic's Toggle writes `italic: toggle` (LANGUAGE §6), one Undo step.
            await openEditStyle(b, '#1');
            await setStyleField(b, 'italic', 'toggle');
            await b.wait(
                () => /italic: ?toggle/.test(text()) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await closeEditStyle(b);
            await click(hook('edit.undo'));
            await b.wait(
                () =>
                    !/italic: ?toggle/.test(text()) &&
                    /kerning: ?optical/.test(text()) &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click(hook('edit.undo'));
            await b.wait(
                () =>
                    !/kerning: ?optical/.test(text()) &&
                    /features: ?\[/.test(text()) &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click(hook('edit.undo'));
            await b.wait(
                () =>
                    !/features: ?\[/.test(text()) &&
                    /caps: ?all/.test(text()) &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click(hook('edit.undo'));
            await b.wait(
                () =>
                    !/caps: ?all/.test(text()) &&
                    /figures: ?lining/.test(text()) &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click(hook('edit.undo'));
            await b.wait(
                () =>
                    text() === headings.replace('font-size: 16pt', 'font-size: 20pt') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click(hook('edit.undo'));
            await b.wait(() => text() === headings && app.snapshot().preview === 'current');
            await b.wait(ready);
            // A heading's own style: caret in the level-1 header, then Apply to heading.
            const header = headings.indexOf('\\heading(intro') + 3;
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${header}}});v.focus();})()`,
            );
            await applyStyle(b, 'aside', 'element');
            await b.wait(
                () =>
                    text() ===
                        headings.replace('\\heading(intro)', '\\heading(intro, style: aside)') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click(hook('edit.undo'));
            await b.wait(() => text() === headings && app.snapshot().preview === 'current');
            await b.wait(ready);

            // The Styles walkthrough: a list's own style.
            const styled = await fs.readFile('examples/styles.litryn', 'utf8');
            await click(hook('file.examples'));
            await clickExample(b, 'Styles');
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);
            // The item and the list header both target the list, including its numbering.
            for (const listCaret of [
                styled.indexOf('\\list(kind: numbered, style: steps)') + 3,
                styled.indexOf("The list's own style") + 5,
            ]) {
                await b.evaluate(
                    `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${listCaret}}});v.focus();})()`,
                );
                await applyStyle(b, 'quiet', 'element');
                await b.wait(
                    () =>
                        text() ===
                            styled.replace(
                                '\\list(kind: numbered, style: steps)',
                                '\\list(kind: numbered, style: quiet)',
                            ) && app.snapshot().preview === 'current',
                );
                await b.wait(ready);
                await click(hook('edit.undo'));
                await b.wait(() => text() === styled && app.snapshot().preview === 'current');
                await b.wait(ready);
            }

            // An object's own style from the inspector: the note frame shows its style, None
            // removes it from its call, Undo restores it, and Edit Style shows that style.
            await click(hook('tool.select'));
            const noteFrame = `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object="note"]')`;
            await b.wait(() => b.evaluate(`!!${noteFrame}`));
            await queriesQuiet(b);
            const note = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),g=${noteFrame};g.scrollIntoView({block:'center',inline:'center'});const r=g.getBoundingClientRect(),o=f.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2};})()`,
            );
            await b.click(note.x, note.y);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsFieldControl('object-style.choice')})?.value==='boxed'`,
                ),
            );
            await choose(fieldControl('object-style.choice'), '');
            await b.wait(
                () =>
                    text() === styled.replace(', style: boxed){A frame', '){A frame') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click(hook('edit.undo'));
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);
            // The parts the frame takes from its style (Styles, steps 5 and 6): the inspector says
            // so and shows them as the style's; a width written there is the frame's own part,
            // which merges with the style's line, and emptied it goes; None is written as the
            // frame's fill, and emptying the field takes it away.
            const fromStyle = (selector) =>
                `document.querySelector(${selector}).hasAttribute('data-from-style')`;
            await b.wait(() =>
                b.evaluate(
                    `/From its style: fill, stroke, corner/.test(document.querySelector(${jsHook('frame.styled')}).textContent)&&${fromStyle(jsFieldControl('frame.stroke-width'))}&&${fromStyle(jsFieldControl('frame.fill'))}`,
                ),
            );
            check(
                await b.evaluate(
                    `getComputedStyle(document.querySelector(${jsFieldControl('frame.fill')})).fontStyle==='italic'`,
                ),
                'inherited fill appears in italics',
            );
            // A corner chosen alone is the style's too, as its four are.
            check(
                await b.evaluate(fromStyle(jsFieldControl('frame.corner'))),
                'the corners are the style’s',
            );
            await choose(fieldControl('frame.corner-which'), 'top-left');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsFieldControl('frame.corner-which')}).value==='top-left'&&${fromStyle(jsFieldControl('frame.corner'))}`,
                ),
            );
            await choose(fieldControl('frame.corner-which'), 'all');
            // The preview and the frame inspector arrive separately. Wait for
            // the field's own value origin before changing it, just as a person
            // needs to see the override before clearing it.
            const partReady = (selector, inherited) =>
                b.wait(() =>
                    b.evaluate(
                        `(()=>{const e=document.querySelector(${selector});return !!e&&e.matches(':enabled')&&e.getClientRects().length>0&&e.hasAttribute('data-from-style')===${inherited};})()`,
                    ),
                );
            const writePart = (selector, value) =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${selector});e.value=${JSON.stringify(value)};e.dispatchEvent(new Event('change'))})()`,
                );
            await partReady(jsFieldControl('frame.stroke-width'), true);
            await writePart(jsFieldControl('frame.stroke-width'), '2');
            await b.wait(
                () =>
                    text() ===
                        styled.replace(
                            '\\frame(note, x: 3in',
                            '\\frame(note, stroke: (width: 2pt), x: 3in',
                        ) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await partReady(jsFieldControl('frame.stroke-width'), false);
            await writePart(jsFieldControl('frame.stroke-width'), '');
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);
            await partReady(jsFieldControl('frame.stroke-width'), true);
            await partReady(jsFieldControl('frame.fill'), true);
            await writePart(jsFieldControl('frame.fill'), 'none');
            await b.wait(
                () =>
                    text() ===
                        styled.replace(
                            '\\frame(note, x: 3in',
                            '\\frame(note, fill: none, x: 3in',
                        ) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await partReady(jsFieldControl('frame.fill'), false);
            await writePart(jsFieldControl('frame.fill'), '');
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);
            await partReady(jsFieldControl('frame.fill'), true);
            for (let undo = 0; undo < 3; ++undo) await click(hook('edit.undo'));
            await b.wait(
                () =>
                    text() ===
                        styled.replace(
                            '\\frame(note, x: 3in',
                            '\\frame(note, stroke: (width: 2pt), x: 3in',
                        ) && app.snapshot().preview === 'current',
            );
            await click(hook('edit.undo'));
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsFieldControl('object-style.choice')})?.value==='boxed'`,
                ),
            );
            await click(hook('object-style.menu'));
            await click(hook('object-style.edit'));
            await styleReady(b, 'boxed');
            await closeEditStyle(b);

            // Wrap options through an object style: the small square takes its wrap from
            // style: clear, which its Wrap shows; None under Object style takes the wrap away
            // with the style, one Undo step.
            const square = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),o=[...f.contentDocument.querySelectorAll('[data-publishing-object] rect')].find(r=>Math.abs(Number(r.getAttribute('x'))-4.6)<0.01&&Math.abs(Number(r.getAttribute('y'))-2.15)<0.01);if(!o)return null;o.scrollIntoView({block:'center'});const a=f.getBoundingClientRect(),r=o.getBoundingClientRect();return{x:a.x+r.x+r.width/2,y:a.y+r.y+r.height/2};})()`,
            );
            if (!square) throw new Error('the styled square has no handle');
            await b.click(square.x, square.y);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsFieldControl('object-style.choice')})?.value==='clear'&&document.querySelector(${jsFieldControl('wrap.choice')}).value==='bounds'`,
                ),
            );
            await choose(fieldControl('object-style.choice'), '');
            await b.wait(
                () =>
                    text() ===
                        styled.replace(', height: 0.7in, style: clear)', ', height: 0.7in)') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click(hook('edit.undo'));
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);

            // What a style applies (Styles step 11, LANGUAGE §6): accent's colour and fill each
            // apply somewhere, so nothing is warned; with the rectangle filled on its own, accent's
            // fill applies nowhere (warning 4047 at it); a span naming boxed takes none of it
            // (problem 3280 at the name). Each edit is typed over a selection in Source, and Undo
            // takes it back a word at a time (EDITOR_APP "Typing and Undo"), to the exact bytes.
            const edited = async (within, from, to, code, words) => {
                const at = styled.indexOf(within) + within.indexOf(from);
                const changed = styled.slice(0, at) + to + styled.slice(at + from.length);
                await b.evaluate(
                    `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${at},head:${at + from.length}}});v.focus();})()`,
                );
                await b.type(to);
                // A warning leaves the pages current; problem 3280 refuses them.
                const warned = code === 4047;
                await b.wait(
                    () =>
                        text() === changed &&
                        (!warned || app.snapshot().preview === 'current') &&
                        app
                            .snapshot()
                            .problems.some(
                                (p) =>
                                    p.code === code &&
                                    changed.slice(p.from, p.from + 4) ===
                                        (code === 4047 ? 'fill' : 'boxe'),
                            ),
                );
                if (warned) await b.wait(ready);
                let undos = 0;
                while (text() !== styled && undos <= words) {
                    const before = app.snapshot().revision;
                    await click(hook('edit.undo'));
                    await b.wait(() => app.snapshot().revision !== before);
                    undos++;
                }
                check(
                    undos === words,
                    `${undos} Undo steps for the ${words} typed words of ${JSON.stringify(to)}`,
                );
                await b.wait(
                    () =>
                        text() === styled &&
                        app.snapshot().preview === 'current' &&
                        !app.snapshot().problems.some((p) => p.code === 4047 || p.code === 3280),
                );
                await b.wait(ready);
            };
            // Over "style: accent": "fill: (", "r: ", "250, ", "g: ", "230, ", "b: ", "200)".
            await edited(
                'height: 1in, style: accent)',
                'style: accent',
                'fill: (r: 250, g: 230, b: 200)',
                4047,
                7,
            );
            await edited('\\format(accent)', 'accent', 'boxed', 3280, 1);

            // The document's style (Styles step 12, LANGUAGE §6): Edit Style lists it first, as
            // Document, with no paragraph box; a field writes `\\document`'s own option and its
            // mark's Reset removes it, one Undo step each.
            await openEditStyle(b, '#document');
            check(
                await b.evaluate(
                    `(()=>{const o=document.querySelector(${JSON.stringify(fieldControl('edit-style.style'))}).choices[0];return o.value==='#document'&&o.label==='Document'})()`,
                ),
                'Edit Style lists the document style first, as Document',
            );
            check(
                await b.evaluate(
                    `document.querySelector(${jsHookKey('edit-style.section', 'Paragraph rules and box')}).hidden`,
                ),
                'Document has no paragraph box',
            );
            check(
                (await b.evaluate(
                    `document.querySelector(${JSON.stringify(styleField('font-size'))}).value`,
                )) === '11pt' && (await styleOrigin(b, 'font-size')) === 'Written on this style',
                'Document reads the font size \\document writes',
            );
            const before = app.snapshot().cursor;
            await setStyleField(b, 'font-size', '12pt');
            const larger = styled.replace(
                '\\document(font-size: 11pt',
                '\\document(font-size: 12pt',
            );
            await b.wait(() => text() === larger && app.snapshot().preview === 'current');
            await b.wait(ready);
            check(app.snapshot().cursor === before + 1, 'one Undo step');
            await styleReady(b, '#document');
            await resetStyleField(b, 'font-size');
            const reset = styled.replace('\\document(font-size: 11pt, ', '\\document(');
            await b.wait(() => text() === reset && app.snapshot().preview === 'current');
            await b.wait(ready);
            await closeEditStyle(b);
            await click(hook('edit.undo'));
            await click(hook('edit.undo'));
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);

            // The Counters walkthrough: a list's own numbering at the caret in its header.
            const counted = await fs.readFile('examples/counters.litryn', 'utf8');
            await click(hook('tool.text'));
            await click(hook('file.examples'));
            await clickExample(b, 'Counters');
            await b.wait(() => text() === counted && app.snapshot().preview === 'current');
            await b.wait(ready);
            // A heading in a list item (Counters step 9): set, in the outline after Soundings.
            await click(hook('left.outline'));
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const t=document.querySelector(${jsHook('outline.list')})?.textContent??'',s=t.indexOf('Soundings');return s>=0&&t.indexOf('The gauge')>s&&!${JSON.stringify(app.snapshot().problems.length)};})()`,
                ),
            );
            // The list's own numbering, in Properties' List section at the caret in its second
            // item: one source change, one Undo step.
            const countedItem = counted.indexOf('Write the depth down.') + 3;
            const listField = (name) => `${hookKey('paragraph.list-field', name)} input`;
            // The field its list's kind shows, in the section shown for a list (closed until
            // revealed), at a caret in the item.
            // Known bug: Undo of a Properties change leaves no caret in text (Properties then
            // shows the page), where it should keep the caret where it was; the caret is placed
            // again before each field until Undo keeps it.
            const setList = async (name, value, expected) => {
                await b.evaluate(
                    `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${countedItem}}});v.focus();})()`,
                );
                // Shown on the page: the caret there is the text Properties reads.
                await b.reveal(hook('selection.reveal-document'));
                await b.clickElement(hook('selection.reveal-document'), { y: 10 });
                // Source can already show this list. Wait for Show on Page to
                // finish moving focus before giving the field its Enter.
                await b.wait(() =>
                    b.evaluate(
                        `(()=>{const e=document.querySelector(${JSON.stringify(hookKey('paragraph.list-field', name))});return document.activeElement===document.querySelector(${jsHook('preview.frame')})&&!!e&&!e.hidden&&!document.querySelector(${jsHook('paragraph.list')}).hidden})()`,
                    ),
                );
                const selector = JSON.stringify(listField(name));
                await b.reveal(listField(name));
                await b.wait(() =>
                    b.evaluate(
                        `(()=>{const e=document.querySelector(${selector});return !!e&&e.matches(':enabled')&&e.getClientRects().length>0;})()`,
                    ),
                );
                await b.clickElement(listField(name));
                await b.wait(() =>
                    b.evaluate(`document.activeElement===document.querySelector(${selector})`),
                );
                await b.evaluate(`document.activeElement.value=${JSON.stringify(value)}`);
                await b.key('Enter');
                await b.wait(
                    () =>
                        text() === counted.replace('\\list(kind: numbered)', expected) &&
                        app.snapshot().preview === 'current',
                );
                await b.wait(ready);
                await click(hook('edit.undo'));
                await b.wait(() => text() === counted && app.snapshot().preview === 'current');
                await b.wait(ready);
            };
            await setList('numbering', 'roman', '\\list(kind: numbered, numbering: roman)');
            // Its own marker gap (LANGUAGE §6), the same way: a bare number is points.
            await setList('marker-gap', '4', '\\list(kind: numbered, marker-gap: 4pt)');
            // A figure's own style (LANGUAGE §6), cleared at the caret in its header: the
            // chart reads Figure 2.1 again from its for: style, one Undo step.
            const figureHeader = counted.indexOf('\\figure(style: chart-label)') + 3;
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${figureHeader}}});v.focus();})()`,
            );
            await applyStyle(b, '', 'element');
            await b.wait(
                () =>
                    text() === counted.replace('\\figure(style: chart-label)', '\\figure') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click(hook('edit.undo'));
            await b.wait(() => text() === counted && app.snapshot().preview === 'current');
            await b.wait(ready);
        }
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                dirtyProtection: true,
                example: true,
                exactSettingsBytes: true,
                undoRedo: true,
                nonzero: witness,
                zeroCapacity: zeroWitness,
                visualReplacement: true,
                selectionAfterSettings: true,
                sourceSetting: true,
                downloadReopen: true,
                optimized: optimizedWitness,
                hyphenationChangesBreaks: true,
                optimizedVisualReplacement: true,
                optimizedDownloadReopen: true,
                stressPresetComposes: true,
                screenshots: 4,
                forStylesWalkthrough: true,
                osIme: 'UNRUN',
            }),
        );
    });
} finally {
    await app.close();
}
