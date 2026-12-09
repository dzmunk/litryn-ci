import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import {
    downloadCheck,
    awaitPublication,
    check,
    clickExample,
    commitChoice,
    compositionAt,
    compositionReady,
    enterField,
    openComposition,
    openSourcePane,
    settingFeedback,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, jsHook } from './editor_hooks.mjs';
const [
    worker = 'build-editor-typography-native/litryn_editor_worker',
    browser = 'google-chrome',
    editorAssets = process.env.LITRYN_EDITOR_ASSETS || 'build-editor-typography-app',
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
                `document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview?.isActive()`,
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        await b.wait(ready);
        await b.evaluate('window.confirm=()=>true');
        const load = async (name) => {
            const doc = app.snapshot().document;
            await click(hook('file.examples'));
            await clickExample(b, name);
            await b.wait(
                () => app.snapshot().document !== doc && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await awaitPublication(b, app);
        };
        const shown = (selector) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&e.getBoundingClientRect().height>0})()`,
            );
        const panel = async () => {
            if (!(await shown(hook('composition.form')))) await openComposition(b);
        };
        // Properties stays docked beside the page; hiding it gives the page the width it had.
        const close = async () => {
            if (await shown(hook('properties.panel'))) await click(hook('properties.toggle'));
        };
        // The section shows a revision's values once that revision has been read.
        const panelCurrent = async () => {
            await compositionReady(b, hook('composition.starting-sets'));
            await compositionAt(b, `${app.snapshot().document}:${app.snapshot().revision}`);
        };
        // The composition fields this journey sets, by the field the intention names.
        const controls = {
            protrusion: fieldControl('typography.protrusion'),
            'glyph-scaling.min': fieldControl('typography.glyph-scaling-min'),
            'glyph-scaling.max': fieldControl('typography.glyph-scaling-max'),
            'letter-spacing.min': fieldControl('typography.letter-spacing-min'),
            'letter-spacing.max': fieldControl('typography.letter-spacing-max'),
        };
        const set = async (field, value) => {
            await panel();
            await panelCurrent();
            const revision = app.snapshot().revision;
            const control = controls[field];
            if (field === 'protrusion') {
                await compositionReady(b, control);
                await b.evaluate(
                    `document.querySelector(${JSON.stringify(control)}).value=${JSON.stringify(String(value))}`,
                );
                await commitChoice(b, control);
            } else await enterField(b, control, String(value));
            try {
                await b.wait(
                    () =>
                        app.snapshot().revision !== revision &&
                        app.snapshot().preview === 'current',
                );
            } catch (error) {
                console.error(JSON.stringify({ field, feedback: await settingFeedback(b) }));
                throw error;
            }
            await b.wait(ready);
            await awaitPublication(b, app);
        };
        const undo = async (source) => {
            await click(hook('edit.undo'));
            await b.wait(
                () => app.snapshot().source === source && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await awaitPublication(b, app);
        };
        const editFirst = async () => {
            await close();
            const original = app.snapshot().source;
            // A point from the actual native first cell, including its transformed origin.
            const point = await b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,p=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,page=n(p+8),left=q(p+48),right=q(p+64),top=q(p+56),bottom=q(p+72),svg=w.document.querySelectorAll('svg.page')[page],pt=new w.DOMPoint(left+(right-left)*.05,(top+bottom)/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+pt.x,y:r.y+pt.y,left};})()`,
            );
            await b.click(point.x, point.y);
            await b.type('Z');
            await b.wait(
                () => app.snapshot().source !== original && app.snapshot().preview === 'current',
            );
            check(
                Buffer.from(app.snapshot().source, 'base64').toString() ===
                    Buffer.from(original, 'base64')
                        .toString()
                        .replace('“Typography', 'Z“Typography'),
                'Native transformed first endpoint inserts exact source',
            );
            await undo(original);
            return point.left;
        };
        const reopen = async () => {
            await close();
            const source = app.snapshot().source,
                document = app.snapshot().document;
            const facts = () => ({
                lines: app.snapshot().usage.lineDetails,
                expansion: app.snapshot().usage.expansion,
                tracking: app.snapshot().usage.tracking,
                optical: app.snapshot().usage.optical,
                automatic: app.snapshot().usage.automaticBreaks,
            });
            const expected = JSON.stringify(facts()),
                files = new Set(await fs.readdir(b.downloadDir));
            await click(
                (await b.evaluate(
                    `document.querySelector(${jsHook('file.download-source')}).hidden`,
                ))
                    ? hook('file.save-source')
                    : hook('file.download-source'),
            );
            const whole = downloadCheck(
                b.downloadDir,
                files,
                '.litryn',
                Buffer.from(source, 'base64').length,
            );
            let file;
            await b.wait(async () => !!(file = await whole()));
            check(
                (await fs.readFile(file)).toString('base64') === source,
                'Profile download preserves exact source',
            );
            await b.wait(
                () =>
                    app.snapshot().exported &&
                    b.evaluate(`!document.querySelector(${jsHook('file.open')}).disabled`),
            );
            await b.files(hook('file.open-input'), [file]);
            await b.wait(() => app.snapshot().document !== document);
            check(
                app.snapshot().source === source &&
                    !app.snapshot().trusted &&
                    app.snapshot().steps === 0,
                'Profile reopen preserves source and resets trust/history normally',
            );
            if (!app.snapshot().authorized) await click(hook('scripts.trust'));
            await b.wait(() => app.snapshot().authorized);
            await b.wait(() => app.snapshot().preview === 'current');
            await b.wait(ready);
            await awaitPublication(b, app);
            check(
                JSON.stringify(facts()) === expected,
                'Reopened profile reproduces exact native fitting geometry and effects',
            );
        };
        const witnesses = [];
        // A range is off when its min and max are both its desired value: two parts, two steps.
        const off = async (range, desired) => {
            await set(`${range}.min`, desired);
            await set(`${range}.max`, desired);
        };
        const undoTwice = async (source) => {
            const middle = app.snapshot().cursor - 1;
            await click(hook('edit.undo'));
            await b.wait(
                () => app.snapshot().cursor === middle && app.snapshot().preview === 'current',
            );
            await undo(source);
        };
        await load('Glyph scaling and letter spacing');
        let original = app.snapshot().source;
        check(
            app.snapshot().usage.expansion > 0 && app.snapshot().usage.tracking > 0,
            'Microspacing uses both actual services',
        );
        witnesses.push({
            example: 'microspacing',
            expansion: app.snapshot().usage.expansion,
            tracking: app.snapshot().usage.tracking,
        });
        await editFirst();
        await off('glyph-scaling', 100);
        check(
            app.snapshot().usage.expansion === 0 && app.snapshot().usage.tracking > 0,
            'Glyph scaling off retains letter spacing',
        );
        await undoTwice(original);
        await off('letter-spacing', 0);
        check(
            app.snapshot().usage.tracking === 0 && app.snapshot().usage.expansion > 0,
            'Letter spacing off retains glyph scaling',
        );
        await undoTwice(original);
        await panel();
        await b.screenshot(`/tmp/litryn-profiles-${b.firefox ? 'firefox' : 'chrome'}-panel.png`);
        await reopen();
        await load('Optical edges');
        original = app.snapshot().source;
        const before = app.snapshot().usage.lineDetails[0];
        // Main-story lines report page coordinates: the example's 0.5in left margin
        // in signed Q31.32 inches is the body start.
        const bodyLeft = 2147483648n;
        check(
            app.snapshot().usage.optical > 0 &&
                BigInt(before.origin) < bodyLeft &&
                BigInt(before.left) > 0n &&
                BigInt(before.right) > 0n,
            'Optical example uses both actual physical edges',
        );
        check(
            BigInt(before.target) ===
                BigInt(before.body) + BigInt(before.left) + BigInt(before.right) &&
                BigInt(before.origin) === bodyLeft - BigInt(before.left) &&
                before.residual === '0' &&
                before.optical === before.body,
            'Both optical edges fit the body with the exact native target/origin relationship',
        );
        check(
            BigInt(before.residual) === BigInt(before.target) - BigInt(before.logical),
            'Residual is actual target minus final logical width',
        );
        const opticalLeft = await editFirst();
        check(opticalLeft < 0.5, 'Overhanging first cell is editable in the physical margin');
        await set('protrusion', 0);
        const after = app.snapshot().usage.lineDetails[0];
        check(
            app.snapshot().usage.optical === 0 &&
                BigInt(after.origin) === bodyLeft &&
                after.target === after.body,
            'Off restores exact zero allowance/offset',
        );
        await undo(original);
        await panel();
        // Undo gave Source the keyboard. The window losing it and coming back (another window
        // took it) is no caret the person placed: Properties keeps the document's composition.
        await b.evaluate(
            `(()=>{window.dispatchEvent(new FocusEvent('blur'));document.querySelector('.cm-content').dispatchEvent(new FocusEvent('focusin',{bubbles:true}));return true})()`,
        );
        await b.evaluate('new Promise((done)=>setTimeout(()=>done(true),100))');
        check(
            await shown(hook('composition.form')),
            "a window's return gives Source the keyboard, not the subject",
        );
        await b.screenshot(`/tmp/litryn-profiles-${b.firefox ? 'firefox' : 'chrome'}-optical.png`);
        const revision = app.snapshot().revision;
        await click(hook('composition.starting-sets'));
        await click(hook('typography.preset-none'));
        await b.wait(
            () => app.snapshot().revision !== revision && app.snapshot().preview === 'current',
        );
        check(
            !app.snapshot().usage.configured && !app.snapshot().projection.includes('protrusion:'),
            'Remove restores genuine no-composition source',
        );
        await undo(original);
        const history = app.snapshot().cursor;
        await panelCurrent();
        await click(hook('composition.starting-sets'));
        await click(hook('typography.preset-glyph-scaling'));
        await b.wait(
            () => app.snapshot().source !== original && app.snapshot().preview === 'current',
        );
        await awaitPublication(b, app);
        check(
            app.snapshot().steps === history + 1 &&
                app.snapshot().cursor === history + 1 &&
                app.snapshot().usage.expansion > 0 &&
                app.snapshot().usage.tracking > 0,
            'Preset is one native history step with actual effects',
        );
        await undo(original);
        await reopen();
        await load('Danish typography');
        check(
            app.snapshot().usage.automaticBreaks > 0 && app.snapshot().usage.overfull === 0,
            'Danish example has real selected breaks and no overfull lines',
        );
        witnesses.push({
            example: 'Danish',
            breaks: app.snapshot().usage.automaticBreaks,
            lines: app.snapshot().usage.lines,
        });
        await load('Mixed formatting and authority');
        check(app.snapshot().renderStatus === 0, 'Mixed formatting and authority example renders');
        await load('Plain editing');
        check(!app.snapshot().usage.configured, 'Plain editing states no composition');
        await load('English spacing');
        check(app.snapshot().usage.configured, 'Spacing example loads');
        await load('English automatic breaks');
        check(app.snapshot().usage.automaticBreaks === 3, 'Automatic example loads');
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                witnesses,
                examples: 7,
                nativeMicrospacingEditing: true,
                opticalOverhangEditing: true,
                opticalTarget: before,
                zeroAllowance: after,
                presetOneStep: true,
                reset: true,
                undo: true,
                profileDownloadReopen: true,
                screenshots: 2,
                osIme: 'UNRUN',
            }),
        );
    });
} finally {
    await app.close();
}
