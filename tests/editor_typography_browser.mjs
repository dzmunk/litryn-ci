import { commitChoice } from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import { fixtures } from './editor_prose_fixtures.mjs';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import {
    clickExample,
    queriesQuiet,
    withEditorBrowser,
    awaitPublication,
    check,
    chooseSplit,
} from './editor_browser_driver.mjs';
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
        path.join('tests/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await chooseSplit(b);
        const ready = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector("iframe")?.contentWindow.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)};})()`,
            );
        await b.wait(ready);
        // Native settings values belong to one revision; edit only after the panel
        // shows the current one (its query briefly disables the controls).
        const current = () =>
            b.wait(() =>
                b.evaluate(
                    `document.querySelector('#typography-panel').dataset.revision===${JSON.stringify(`${app.snapshot().document}:${app.snapshot().revision}`)}`,
                ),
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.disabled&&e.getBoundingClientRect().width>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        await click('[data-command=examples]');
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
        await click('[aria-controls=typography-panel]');
        await current();
        await b.wait(() =>
            b.evaluate('!document.querySelector("#composition-alignment").disabled'),
        );
        // Score-only requires Justify; the refusal precedes any source change.
        await b.evaluate('document.querySelector("#composition-objective").value="1"');
        await commitChoice(b, '#composition-objective');
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#setting-error-objective").textContent.includes("requires Justify")',
            ),
        );
        check(app.snapshot().source === original, 'Unsupported combination does not change source');
        await click('[data-command=typography-source]');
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
        await b.evaluate('document.querySelector("#composition-objective").value="2"');
        await b.evaluate('document.querySelector("#composition-alignment").value="1"');
        await commitChoice(b, '#composition-alignment');
        await b.wait(() => app.snapshot().steps === 1 && app.snapshot().preview === 'current');
        await b.wait(ready);
        check(app.snapshot().usage.spaces > 0, 'Native justification has a real effect');
        const justified = app.snapshot().source;
        check(
            Buffer.from(justified, 'base64').toString() ===
                Buffer.from(original, 'base64')
                    .toString()
                    .replace('\\style(basic, ', '\\style(basic, align: justify, '),
            'Settings changes only the intended value',
        );
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#typography-state").textContent.includes("justify")',
            ),
        );
        await b.screenshot(`/tmp/litryn-typography-${b.firefox ? 'firefox' : 'chrome'}-panel.png`);
        const witness = { ...app.snapshot().usage };
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === original && app.snapshot().preview === 'current',
        );
        await click('[data-command=redo]');
        await b.wait(
            () => app.snapshot().source === justified && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await current();
        await b.wait(() => b.evaluate('!document.querySelector("#word-spacing-max").disabled'));
        await b.evaluate('document.querySelector("#word-spacing-max").value="100"');
        await click('#typography-panel form[data-setting="word-spacing.max"] button');
        await b.wait(() => app.snapshot().steps === 2 && app.snapshot().preview === 'current');
        // Optimized breaking may still shrink spaces; zero capacity means min and max both 100%.
        await b.wait(ready);
        await current();
        await b.wait(() => b.evaluate('!document.querySelector("#word-spacing-min").disabled'));
        await b.evaluate('document.querySelector("#word-spacing-min").value="100"');
        await click('#typography-panel form[data-setting="word-spacing.min"] button');
        await b.wait(() => app.snapshot().steps === 3 && app.snapshot().preview === 'current');
        check(app.snapshot().usage.spaces === 0, 'Zero capacity remains zero effect');
        const zeroWitness = { ...app.snapshot().usage };
        // A signed range part writes only itself: letter spacing's minimum, then Undo.
        const zeroSource = app.snapshot().source;
        await b.wait(ready);
        await current();
        await b.wait(() => b.evaluate('!document.querySelector("#letter-spacing-min").disabled'));
        await b.evaluate('document.querySelector("#letter-spacing-min").value="-0.4"');
        await click('#typography-panel form[data-setting="letter-spacing.min"] button');
        await b.wait(() => app.snapshot().steps === 4 && app.snapshot().preview === 'current');
        const lettered = Buffer.from(app.snapshot().source, 'base64').toString();
        check(
            /letter-spacing:\s*\(min:\s*-0\.4%\)/.test(lettered) &&
                lettered.replace(/letter-spacing:\s*\(min:\s*-0\.4%\),\s*/, '') ===
                    Buffer.from(zeroSource, 'base64').toString(),
            'A letter spacing minimum writes only itself',
        );
        await b.wait(() =>
            b.evaluate('document.querySelector("#letter-spacing-min").value==="-0.4"'),
        );
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === zeroSource && app.snapshot().preview === 'current',
        );
        // Undo keeps the step for Redo: `steps` counts it, `cursor` stands before it. A wait for a
        // step count would already hold here, so each write below waits for its own effect.
        check(
            app.snapshot().steps === 4 && app.snapshot().cursor === 3,
            'Undo keeps the undone step for Redo',
        );
        // Desired word spacing is a field of its own; past the max (here 100%) it is refused at
        // the field, and Source is unchanged.
        await b.wait(ready);
        await current();
        await b.wait(() => b.evaluate('!document.querySelector("#word-spacing-desired").disabled'));
        check(
            await b.evaluate('document.querySelector("#word-spacing-desired").value==="100"'),
            'Desired word spacing reads its value',
        );
        // Applied, it writes only itself, one step; Undo restores the bytes. The write itself is
        // awaited: the source changed and the history's cursor one past where it stood.
        const desiredFrom = app.snapshot().cursor;
        await click('#typography-panel form[data-setting="word-spacing.desired"] button');
        await b.wait(
            () =>
                app.snapshot().source !== zeroSource &&
                app.snapshot().cursor === desiredFrom + 1 &&
                app.snapshot().preview === 'current',
        );
        const desiredSource = Buffer.from(app.snapshot().source, 'base64').toString();
        check(
            /word-spacing:\s*\(desired:\s*100%,\s*min:\s*100%,\s*max:\s*100%\)/.test(
                desiredSource,
            ) || /word-spacing:\s*\([^)]*desired:\s*100%/.test(desiredSource),
            'A desired word spacing writes itself',
        );
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === zeroSource && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await current();
        await b.wait(() => b.evaluate('!document.querySelector("#word-spacing-desired").disabled'));
        await b.evaluate('document.querySelector("#word-spacing-desired").value="101"');
        await click('#typography-panel form[data-setting="word-spacing.desired"] button');
        await b.wait(() =>
            b.evaluate(
                '/min ≤ desired ≤ max/.test(document.querySelector(\'[id="setting-error-word-spacing.desired"]\').textContent)',
            ),
        );
        check(app.snapshot().source === zeroSource, 'A desired value past max writes nothing');
        // Choose editable endpoints from the current native packet, not browser text geometry.
        await click('#typography-panel [data-command=typography]');
        await b.wait(ready);
        const edge = async (position, after) =>
            b.evaluate(
                `(async()=>{const f=document.querySelector('iframe'),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+32)+(${after}?n(at+40):0)!==${position})continue;const x=Number(v.getBigInt64(at+48,true))/4294967296+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296*(${after}?0.8:0.2),y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};}throw Error('No native edge');})()`,
            );
        await b.drag(await edge(0, false), await edge(10, true));
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("iframe").contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false',
            ),
        );
        await click('[aria-controls=typography-panel]');
        await current();
        await b.wait(() => b.evaluate('!document.querySelector("#word-spacing-max").disabled'));
        await b.evaluate('document.querySelector("#word-spacing-max").value="150"');
        // The desired step undone is kept for Redo, so wait for this write's own effect.
        const maxFrom = app.snapshot().cursor,
            maxSource = app.snapshot().source;
        await click('#typography-panel form[data-setting="word-spacing.max"] button');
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
                    `({notice:document.querySelector('#notice').textContent,action:document.querySelector('#typography-action-error').textContent,field:document.querySelector('[id=\"setting-error-word-spacing.max\"]').textContent,paragraph:document.querySelector('#paragraph-error').textContent})`,
                ),
            });
            throw error;
        }
        await b.wait(ready);
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("iframe").contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false',
            ),
        );
        await b.screenshot(
            `/tmp/litryn-typography-${b.firefox ? 'firefox' : 'chrome'}-selection.png`,
        );
        await click('#typography-panel [data-command=typography]');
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
                    `({active:document.activeElement?.outerHTML.slice(0,120),frameActive:document.querySelector('iframe').contentDocument.activeElement?.outerHTML.slice(0,160),notice:document.querySelector('#notice').textContent,observation:document.querySelector('iframe').contentWindow.litrynPreview?.observe().input})`,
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
            'Relocated range replaces the logical word once',
        );
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === beforeVisual && app.snapshot().preview === 'current',
        );
        // Edit the same setting as source using the real source Find/selection flow.
        await click('#source-editor');
        await b.key('Home', ['Control']);
        await b.key('f', ['Control']);
        await click('[name=search]');
        await b.key('a', ['Control']);
        await b.type('align: justify');
        await click('.source-search summary');
        await click('[name=replace]');
        await b.type('align: start');
        await click('[data-search=all]');
        await click('[data-search=close]');
        await b.wait(
            () =>
                app.snapshot().projection.includes('align: start') &&
                app.snapshot().preview === 'current',
        );
        await click('[aria-controls=typography-panel]');
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#typography-state").textContent.includes("optimized, start")',
            ),
        );
        await click('#typography-panel [data-command=typography]');
        const exact = app.snapshot().source;
        await click(
            (await b.evaluate('document.querySelector("#download-button").hidden'))
                ? '#save-button'
                : '#download-button',
        );
        await b.wait(() => app.snapshot().exported);
        let names = [];
        await b.wait(async () => {
            names = await fs.readdir(b.downloadDir);
            const file = names.find((n) => n.endsWith('.litryn'));
            return (
                !!file &&
                !names.some((n) => n.endsWith('.part')) &&
                (await fs.stat(path.join(b.downloadDir, file))).size ===
                    Buffer.from(exact, 'base64').length
            );
        });
        const downloaded = path.join(
            b.downloadDir,
            names.find((n) => n.endsWith('.litryn')),
        );
        check(
            (await fs.readFile(downloaded)).toString('base64') === exact,
            'Downloaded source is exact',
        );
        await b.files('#open-file', [downloaded]);
        await b.wait(() => app.snapshot().document === '3');
        check(app.snapshot().source === exact, 'Reopened source is exact');
        check(
            !app.snapshot().trusted && app.snapshot().steps === 0,
            'Reopen uses normal consent and history lifecycle',
        );
        if (!app.snapshot().authorized) await click('[data-command=trust]');
        await b.wait(() => app.snapshot().preview === 'current');
        await b.wait(ready);
        check(app.snapshot().usage.spaces === 0, 'Reopened Start policy is active');
        // Compare hyphenation off and Auto under Justify with the one optimized line breaking.
        await click('[aria-controls=typography-panel]');
        await b.wait(ready);
        await current();
        await b.wait(() =>
            b.evaluate('!document.querySelector("#composition-alignment").disabled'),
        );
        await b.evaluate('document.querySelector("#composition-alignment").value="1"');
        await commitChoice(b, '#composition-alignment');
        await b.wait(() => app.snapshot().preview === 'current' && app.snapshot().usage.spaces > 0);
        await b.wait(ready);
        const lineStarts = () =>
            b.evaluate(
                `(async()=>{const w=document.querySelector('iframe').contentWindow,d=(await ${snapshotExpression('w')}),v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,lines=new Map();for(let i=0;i<n(120);i++){const at=base+i*96,line=n(at+16),start=n(at+32);lines.set(line,Math.min(lines.get(line)??Infinity,start));}return [...lines].sort((a,b)=>a[0]-b[0]);})()`,
            );
        const plainLines = await lineStarts(),
            plainSource = app.snapshot().source;
        check(app.snapshot().usage.optimized, 'Optimized line breaking is the only composition');
        // The alignment's revision disables the panel while its values are read: choose only
        // once the panel shows that revision.
        await current();
        await b.wait(() =>
            b.evaluate('!document.querySelector("#composition-hyphenation").disabled'),
        );
        await b.evaluate('document.querySelector("#composition-hyphenation").value="1"');
        await commitChoice(b, '#composition-hyphenation');
        await b.wait(
            () => app.snapshot().source !== plainSource && app.snapshot().preview === 'current',
        );
        await awaitPublication(b, app);
        await b.wait(ready);
        const optimizedSource = app.snapshot().source,
            optimizedWitness = { ...app.snapshot().usage },
            optimizedLines = await lineStarts();
        check(
            Buffer.from(optimizedSource, 'base64').toString() ===
                Buffer.from(plainSource, 'base64')
                    .toString()
                    .replace('\\style(basic, ', '\\style(basic, hyphenate: true, '),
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
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === plainSource && app.snapshot().preview === 'current',
        );
        await click('[data-command=redo]');
        await b.wait(
            () => app.snapshot().source === optimizedSource && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await click('#typography-panel [data-command=typography]');
        await b.drag(await edge(0, false), await edge(10, true));
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("iframe").contentWindow.litrynPreview?.observe().nativeSelection?.collapsed===false',
            ),
        );
        await b.type('X');
        await b.wait(
            () =>
                app.snapshot().projection.includes('X begins with') &&
                app.snapshot().preview === 'current',
        );
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === optimizedSource && app.snapshot().preview === 'current',
        );
        // Chrome may reuse the download filename; remove only this test's first artifact.
        await fs.unlink(downloaded);
        // A completed file transfer precedes the application's save acknowledgement.
        // Hold that real response to exercise refusal before a second explicit Open.
        await b.evaluate(
            `(()=>{const original=window.fetch.bind(window);window.__saveMarkHeld=false;window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='command'&&JSON.parse(args[1].body).kind==='mark'){window.fetch=original;window.__saveMarkHeld=true;await new Promise(resolve=>window.__releaseSaveMark=resolve);}return response;};})()`,
        );
        const previousDownloads = new Set(await fs.readdir(b.downloadDir));
        await click(
            (await b.evaluate('document.querySelector("#download-button").hidden'))
                ? '#save-button'
                : '#download-button',
        );
        let optimizedFile;
        await b.wait(async () => {
            optimizedFile = (await fs.readdir(b.downloadDir)).find(
                (n) => n.endsWith('.litryn') && !previousDownloads.has(n),
            );
            return (
                !!optimizedFile &&
                !(await fs.readdir(b.downloadDir)).some((n) => n.endsWith('.part')) &&
                (await fs.stat(path.join(b.downloadDir, optimizedFile))).size ===
                    Buffer.from(optimizedSource, 'base64').length
            );
        });
        optimizedFile = path.join(b.downloadDir, optimizedFile);
        check(
            (await fs.readFile(optimizedFile)).toString('base64') === optimizedSource,
            'Optimized download has exact source',
        );
        await b.wait(() => b.evaluate('window.__saveMarkHeld'));
        const pendingSaveSource = app.snapshot().source,
            pendingSaveHistory = app.snapshot().steps;
        await b.files('#open-file', [optimizedFile]);
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#notice").textContent.includes("Finish pending input before changing documents")',
            ),
        );
        check(
            app.snapshot().document === '3' &&
                app.snapshot().source === pendingSaveSource &&
                app.snapshot().steps === pendingSaveHistory,
            'Busy Open refuses without source/history mutation',
        );
        await b.evaluate('window.__releaseSaveMark()');
        await b.wait(() => app.snapshot().exported);
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#save-state").textContent.includes("Exported copy")',
            ),
        );
        await b.files('#open-file', [optimizedFile]);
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
                        `({busy:document.querySelector('#document-pane').getAttribute('aria-busy'),notice:document.querySelector('#notice')?.textContent,diagnostics:document.querySelector('#diagnostics')?.textContent.slice(0,8000),identity:document.querySelector('iframe').contentWindow.litrynPreview?.identity})`,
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
        if (!app.snapshot().authorized) await click('[data-command=trust]');
        await b.wait(() => app.snapshot().preview === 'current');
        await b.wait(ready);
        await awaitPublication(b, app);
        check(
            app.snapshot().usage.optimized &&
                JSON.stringify(await lineStarts()) === JSON.stringify(optimizedLines),
            'Reopened optimized document selects identical native boundaries',
        );
        // Certified fitting now admits this original Book control inside its budget.
        await click('[aria-controls=typography-panel]');
        await b.wait(() =>
            b.evaluate('!document.querySelector("#composition-alignment").disabled'),
        );
        await click('#typography-panel details:last-of-type summary');
        const beforeBook = app.snapshot();
        await click('[data-composition-preset="1"]');
        await b.wait(
            () =>
                app.snapshot().revision !== beforeBook.revision &&
                app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await awaitPublication(b, app);
        check(
            app.snapshot().usage.automaticBreaks > 0 &&
                app.snapshot().usage.optical > 0 &&
                app.snapshot().cursor === beforeBook.cursor + 1,
            'Original Book preset now prepares with real effects',
        );
        await click('#typography-panel [data-command=typography]');
        // The frozen 100-prose case is now a positive capacity journey. Keep the
        // unchanged formatting-leaf stress body as an independent real limit control.
        const limitSource = fixtures(1)
            .find((row) => row.name === 'formatting-leaves')
            .source.replace('hyphenate:true', 'hyphenate:false');
        const limitFile = path.join(b.downloadDir, 'work-limit-control.litryn');
        await fs.writeFile(limitFile, limitSource);
        const limitDocument = app.snapshot().document;
        await b.files('#open-file', [limitFile]);
        await b.wait(() => app.snapshot().document !== limitDocument);
        if (!app.snapshot().authorized) await click('[data-command=trust]');
        await b.wait(() => app.snapshot().preview === 'current');
        await b.wait(ready);
        await click('[aria-controls=typography-panel]');
        await b.wait(() =>
            b.evaluate('!document.querySelector("#composition-alignment").disabled'),
        );
        if (
            !(await b.evaluate(
                'document.querySelector("#typography-panel details:last-of-type").open',
            ))
        )
            await click('#typography-panel details:last-of-type summary');
        const beforeLimit = app.snapshot();
        await click('[data-composition-preset="1"]');
        // One composition: a work-limited result is a refusal, not a current publication. It runs
        // its whole allowance before it refuses, which can outlast the usual wait on a loaded
        // machine (gate s164 timed out here once in Chrome), so it is given 30 s.
        try {
            await b.wait(
                () =>
                    app.snapshot().revision !== beforeLimit.revision &&
                    app.snapshot().preview === 'outdated' &&
                    app.snapshot().usage.exhausted === 4,
                1200,
            );
        } catch (error) {
            const now = app.snapshot();
            error.message += ` (work-limit control: revision ${beforeLimit.revision} -> ${now.revision}, preview ${now.preview}, exhausted ${now.usage?.exhausted}, render status ${now.renderStatus})`;
            throw error;
        }
        const limited = app.snapshot();
        check(limited.cursor === beforeLimit.cursor + 1, 'Work-limited preset commits once');
        await click('#typography-panel [data-command=typography]');
        await b.evaluate(
            `(()=>{window.__retryCompleted=false;const original=window.fetch;window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='render'){await response.clone().json();window.__retryCompleted=true;window.fetch=original;}return response;};})()`,
        );
        await click('[data-command=render]');
        await b.wait(() => b.evaluate('window.__retryCompleted===true'));
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#document-pane").getAttribute("aria-busy")==="false"&&!document.querySelector("[data-command=undo]").disabled',
            ),
        );
        check(
            app.snapshot().source === limited.source &&
                app.snapshot().revision === limited.revision &&
                app.snapshot().steps === limited.steps &&
                app.snapshot().usage.exhausted === 4,
            'Retry preserves exact committed preset and history',
        );
        await click('[data-command=undo]');
        await b.wait(
            () =>
                app.snapshot().source === beforeLimit.source &&
                app.snapshot().preview === 'current',
        );
        await b.wait(ready);

        // The Native headings walkthrough: its `for:` styles have no names, so Styles lists
        // them by what they style, and editing one restyles level 2 alone.
        {
            const headings = await fs.readFile('examples/headings.litryn', 'utf8');
            const text = () => Buffer.from(app.snapshot().source, 'base64').toString();
            const choose = async (selector, value) => {
                await b.reveal(selector);
                await b.wait(() =>
                    b.evaluate(
                        `!document.querySelector(${JSON.stringify(selector)}).matches(':disabled')`,
                    ),
                );
                const index = await b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.focus();return [...e.options].findIndex(o=>o.value===${JSON.stringify(value)});})()`,
                );
                check(index >= 0, `${selector} offers ${value}`);
                await b.key('Home');
                for (let i = 0; i < index; i++) await b.key('ArrowDown');
                await b.key('Tab');
            };
            await b.evaluate('window.confirm=()=>true');
            await click('[data-command=examples]');
            await clickExample(b, 'Native headings');
            await b.wait(() => text() === headings && app.snapshot().preview === 'current');
            await b.wait(ready);
            await click('#styles-open');
            const labels = JSON.stringify(['for \\heading', 'for \\heading(level: 2)', 'aside']);
            await b.wait(() =>
                b.evaluate(
                    `JSON.stringify([...document.querySelectorAll('#style-list button')].map((e)=>e.textContent))===${JSON.stringify(labels)}`,
                ),
            );
            check(
                !(await b.evaluate(
                    `[...document.querySelector('#publishing-style').options].some((o)=>o.value.includes('#'))`,
                )),
                'A story is offered named styles only',
            );
            await choose('#publishing-declaration', '#1');
            await choose('#publishing-declaration-field', 'font-size');
            await click('#publishing-declaration-length');
            await b.key('a', ['Control']);
            await b.type('20');
            await click('#publishing-declaration-apply');
            await b.wait(
                () =>
                    text() === headings.replace('font-size: 16pt', 'font-size: 5in / 18') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            // An OpenType property is typed as its spelling (LANGUAGE_12 §6); a word it does not
            // take changes nothing.
            await choose('#publishing-declaration-field', 'figures');
            await click('#publishing-declaration-text');
            await b.key('a', ['Control']);
            await b.type('tall');
            await click('#publishing-declaration-apply');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector('#publishing-action-error').textContent.length>0`,
                ),
            );
            check(text() === headings.replace('font-size: 16pt', 'font-size: 5in / 18'), 'Refused');
            await click('#publishing-declaration-text');
            await b.key('a', ['Control']);
            await b.type('lining');
            await click('#publishing-declaration-apply');
            await b.wait(
                () => /figures: ?lining/.test(text()) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click('#styles-close');
            await click('[data-command=undo]');
            await b.wait(
                () =>
                    text() === headings.replace('font-size: 16pt', 'font-size: 5in / 18') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click('#styles-open');
            await click('#styles-close');
            await click('[data-command=undo]');
            await b.wait(() => text() === headings && app.snapshot().preview === 'current');
            await b.wait(ready);
            // A heading's own style: caret in the level-1 header, then Apply to heading.
            const header = headings.indexOf('\\heading(intro') + 3;
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${header}}});v.focus();})()`,
            );
            await click('#styles-open');
            await choose('#publishing-style', 'aside');
            await click('#publishing-style-element');
            await b.wait(
                () =>
                    text() ===
                        headings.replace(
                            '\\heading(intro, level: 1)',
                            '\\heading(intro, level: 1, style: aside)',
                        ) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click('#styles-close');
            await click('[data-command=undo]');
            await b.wait(() => text() === headings && app.snapshot().preview === 'current');
            await b.wait(ready);

            // The Styles walkthrough: a list's own style, chosen at the caret in its header.
            const styled = await fs.readFile('examples/styles.litryn', 'utf8');
            await click('[data-command=examples]');
            await clickExample(b, 'Styles');
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);
            const listHeader = styled.indexOf('\\list(kind: numbered, style: steps)') + 3;
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${listHeader}}});v.focus();})()`,
            );
            await click('#styles-open');
            await choose('#publishing-style', 'quiet');
            await click('#publishing-style-element');
            await b.wait(
                () =>
                    text() ===
                        styled.replace(
                            '\\list(kind: numbered, style: steps)',
                            '\\list(kind: numbered, style: quiet)',
                        ) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click('#styles-close');
            await click('[data-command=undo]');
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);

            // An object's own style from the inspector: the note frame shows its style, None
            // removes it from its call, Undo restores it, and Edit style opens its declaration.
            await click('#publishing-frame-tool');
            const noteFrame = `document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-object="note"]')`;
            await b.wait(() => b.evaluate(`!!${noteFrame}`));
            await queriesQuiet(b);
            const note = await b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),g=${noteFrame};g.scrollIntoView({block:'center',inline:'center'});const r=g.getBoundingClientRect(),o=f.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2};})()`,
            );
            await b.click(note.x, note.y);
            await b.wait(() =>
                b.evaluate(
                    `!document.querySelector('#object-actions').hidden&&document.querySelector('#object-style').value==='boxed'`,
                ),
            );
            await choose('#object-style', '');
            await click('#object-style-apply');
            await b.wait(
                () =>
                    text() === styled.replace(', style: boxed){A frame', '){A frame') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click('[data-command=undo]');
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);
            // A value the frame takes from its style (Styles step 7, protocol 126): the
            // inspector says so, and a stroke width written there is the style's line with that
            // width on the frame alone.
            await b.wait(() =>
                b.evaluate(
                    `/From its style: fill, stroke, corner/.test(document.querySelector('#publishing-frame-styled').textContent)`,
                ),
            );
            await b.evaluate(
                `(()=>{const e=document.querySelector('#publishing-frame-stroke-width');e.value='2';e.dispatchEvent(new Event('change'))})()`,
            );
            await b.wait(
                () =>
                    text() ===
                        styled.replace(
                            '\\frame(note, x: 3in',
                            '\\frame(note, stroke: (paint: (r: 40, g: 70, b: 120), width: 2pt), x: 3in',
                        ) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click('[data-command=undo]');
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);
            await choose('#object-style', 'boxed');
            await click('#object-style-edit');
            await b.wait(() =>
                b.evaluate(`document.querySelector('#publishing-declaration').value==='boxed'`),
            );
            await click('#styles-close');

            // Wrap options through an object style: the small square takes its wrap from
            // style: clear, which its Wrap shows; None under Object style takes the wrap away
            // with the style, one Undo step.
            const square = await b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),o=[...f.contentDocument.querySelectorAll('[data-publishing-object] rect')].find(r=>Math.abs(Number(r.getAttribute('x'))-4.6)<0.01&&Math.abs(Number(r.getAttribute('y'))-2.15)<0.01);if(!o)return null;o.scrollIntoView({block:'center'});const a=f.getBoundingClientRect(),r=o.getBoundingClientRect();return{x:a.x+r.x+r.width/2,y:a.y+r.y+r.height/2};})()`,
            );
            if (!square) throw new Error('the styled square has no handle');
            await b.click(square.x, square.y);
            await b.wait(() =>
                b.evaluate(
                    `!document.querySelector('#object-actions').hidden&&document.querySelector('#object-style').value==='clear'&&document.querySelector('#publishing-graphic-wrap').value==='bounds'`,
                ),
            );
            await choose('#object-style', '');
            await click('#object-style-apply');
            await b.wait(
                () =>
                    text() ===
                        styled.replace(', height: 0.7in, style: clear)', ', height: 0.7in)') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click('[data-command=undo]');
            await b.wait(() => text() === styled && app.snapshot().preview === 'current');
            await b.wait(ready);

            // The Counters walkthrough: a list's own numbering at the caret in its header.
            const counted = await fs.readFile('examples/counters.litryn', 'utf8');
            await click('#publishing-text-tool');
            await click('[data-command=examples]');
            await clickExample(b, 'Counters');
            await b.wait(() => text() === counted && app.snapshot().preview === 'current');
            await b.wait(ready);
            const countedList = counted.indexOf('\\list(kind: numbered)') + 3;
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${countedList}}});v.focus();})()`,
            );
            await b.reveal('#list-numbering');
            await choose('#list-numbering', 'roman');
            await click('#list-numbering-apply');
            await b.wait(
                () =>
                    text() ===
                        counted.replace(
                            '\\list(kind: numbered)',
                            '\\list(kind: numbered, numbering: roman)',
                        ) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click('[data-command=undo]');
            await b.wait(() => text() === counted && app.snapshot().preview === 'current');
            await b.wait(ready);
            // Its own marker gap (LANGUAGE_12 §6), the same way.
            await click('#list-marker-gap');
            await b.type('4');
            await click('#list-marker-gap-apply');
            await b.wait(
                () =>
                    text() ===
                        counted.replace(
                            '\\list(kind: numbered)',
                            '\\list(kind: numbered, marker-gap: 4pt)',
                        ) && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click('[data-command=undo]');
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
                workLimitSourceFirst: true,
                retryNoHistory: true,
                screenshots: 4,
                forStylesWalkthrough: true,
                osIme: 'UNRUN',
            }),
        );
    });
} finally {
    await app.close();
}
