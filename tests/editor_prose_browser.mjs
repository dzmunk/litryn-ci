import { snapshotExpression } from './editor_snapshot_expression.mjs';
// Fitting prose and native-page editing; no test-only mutation route.
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import {
    clickExample,
    withEditorBrowser,
    awaitPublication,
    check,
    openSourcePane,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
const [
    worker = 'build-editor-prose-native/litryn_editor_worker',
    browser = 'google-chrome',
    editorAssets = process.env.LITRYN_EDITOR_ASSETS || 'build-editor-prose-app',
    inspectionAssets = process.env.LITRYN_INSPECTION_ASSETS || 'build-editor-prose-inspection',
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
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')})?.contentWindow;return w?.litrynPreview?.isActive()&&JSON.parse(w.document.querySelector('#snapshot').textContent).revision===${JSON.stringify(app.snapshot().revision)};})()`,
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        await b.wait(ready);
        await b.evaluate('window.confirm=()=>true');
        const document = app.snapshot().document;
        await click(hook('file.examples'));
        await clickExample(b, 'Fit-aware prose');
        await b.wait(
            () => app.snapshot().document !== document && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await awaitPublication(b, app);
        const v1 = app.snapshot().source,
            before = structuredClone(app.snapshot().usage);
        // Line breaking minimizes positive overflow first: the repeated long word fits without
        // hyphenation.
        check(
            before.overfull === 0 && before.totalOverflow === '0' && before.lines > 1,
            'The fitting breakable-word path is found',
        );
        // Source endpoint is derived from the published native first cell.
        const firstPoint = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,p=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,svg=w.document.querySelectorAll('svg.page')[n(p+8)],pt=new w.DOMPoint(q(p+48)+(q(p+64)-q(p+48))*.05,(q(p+56)+q(p+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+pt.x,y:r.y+pt.y};})()`,
            );
        const point = await firstPoint();
        await b.click(point.x, point.y);
        await b.type('Z');
        await b.wait(() => app.snapshot().source !== v1 && app.snapshot().preview === 'current');
        await b.wait(ready);
        check(
            Buffer.from(app.snapshot().source, 'base64').toString() ===
                Buffer.from(v1, 'base64').toString().replace('{\nhyphenation', '{\nZhyphenation'),
            'Native visual insertion preserves authored settings',
        );
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().source === v1 && app.snapshot().preview === 'current');
        await b.wait(ready);
        await awaitPublication(b, app);
        check(app.snapshot().usage.overfull === before.overfull, 'Undo restores the layout');
        const files = new Set(await fs.readdir(b.downloadDir));
        await click(
            (await b.evaluate(`document.querySelector(${jsHook('file.download-source')}).hidden`))
                ? hook('file.save-source')
                : hook('file.download-source'),
        );
        let file;
        await b.wait(async () => {
            file = (await fs.readdir(b.downloadDir)).find(
                (n) => n.endsWith('.litryn') && !files.has(n),
            );
            return (
                !!file &&
                !(await fs.readdir(b.downloadDir)).some((n) => n.endsWith('.part')) &&
                (await fs.stat(path.join(b.downloadDir, file))).size ===
                    Buffer.from(v1, 'base64').length
            );
        });
        file = path.join(b.downloadDir, file);
        check((await fs.readFile(file)).toString('base64') === v1, 'Exact source is downloaded');
        const identity = app.snapshot().document;
        await b.wait(
            () =>
                app.snapshot().exported &&
                b.evaluate(`!document.querySelector(${jsHook('file.open')}).disabled`),
        );
        await b.files(hook('file.open-input'), [file]);
        await b.wait(() => app.snapshot().document !== identity);
        check(
            app.snapshot().source === v1 && !app.snapshot().trusted && !app.snapshot().steps,
            'Reopen preserves source and resets trust/history',
        );
        if (!app.snapshot().authorized) await click(hook('scripts.trust'));
        await b.wait(() => app.snapshot().authorized);
        await b.wait(() => app.snapshot().preview === 'current');
        await b.wait(ready);
        await awaitPublication(b, app);
        check(
            app.snapshot().usage.overfull === 0 &&
                JSON.stringify(app.snapshot().usage.lineDetails) ===
                    JSON.stringify(before.lineDetails),
            'Reopened layout is equivalent',
        );
        await b.screenshot(`/tmp/litryn-prose-${b.firefox ? 'firefox' : 'chrome'}-pages.png`);
        // The unchanged English spacing body with the Book settings opens cold here.
        const previousDocument = app.snapshot().document;
        await click(hook('file.examples'));
        await clickExample(b, 'Book');
        await b.wait(
            () =>
                app.snapshot().document !== previousDocument &&
                app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await awaitPublication(b, app);
        const book = structuredClone(app.snapshot().usage);
        // Opening replays in its final pass the plans its sizing pass searched; the usage reports
        // that search, so the open shows its certified fitting.
        check(
            book.overfull === 0 &&
                book.automaticBreaks > 0 &&
                book.optical > 0 &&
                book.searchDetails.fitting_certified > 0 &&
                book.certified > 0,
            'Book uses real automatic/optical effects and certified search at Open',
        );
        await b.screenshot(`/tmp/litryn-prose-${b.firefox ? 'firefox' : 'chrome'}-book.png`);
        const bookSource = app.snapshot().source,
            bookPoint = await firstPoint();
        await b.click(bookPoint.x, bookPoint.y);
        await b.type('Z');
        await b.wait(
            () => app.snapshot().source !== bookSource && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await awaitPublication(b, app);
        // An edit composes once at the last page counts: the edited paragraph is searched again.
        check(
            app.snapshot().usage.searchDetails.fitting_certified > 0,
            'Book edits use certified search',
        );
        check(
            Buffer.from(app.snapshot().source, 'base64').toString() ===
                Buffer.from(bookSource, 'base64').toString().replace('Typography', 'ZTypography'),
            'Book native typing preserves exact source',
        );
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().source === bookSource && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await click(hook('source.editor'));
        await b.key('Home', ['Control']);
        await b.key('f', ['Control']);
        await click(hook('search.text'));
        await b.key('a', ['Control']);
        await b.type('Typography');
        if (
            !(await b.evaluate(
                `document.querySelector(${jsHook('search.panel', ' details')})?.open||document.querySelector(${jsHook('search.panel')}).open`,
            ))
        )
            await click(`${hook('search.panel')} summary`);
        await click(hook('search.replacement'));
        await b.key('a', ['Control']);
        await b.type('TypographyZ');
        await click(hook('search.replace-all'));
        await click(hook('search.close'));
        await b.wait(
            () => app.snapshot().source !== bookSource && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        check(
            Buffer.from(app.snapshot().source, 'base64').toString() ===
                Buffer.from(bookSource, 'base64')
                    .toString()
                    .replaceAll('Typography', 'TypographyZ'),
            'Book source typing uses shared native history',
        );
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().source === bookSource && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                fitting: {
                    lines: before.lines,
                    overfull: before.overfull,
                    overflow: before.totalOverflow,
                },
                book: {
                    lines: book.lines,
                    automatic: book.automaticBreaks,
                    optical: book.optical,
                    edges: book.edges,
                    bothPanesEditing: true,
                },
                profileOnly: true,
                oneHistoryStep: true,
                visualEdit: true,
                undoRedo: true,
                downloadReopen: true,
                osIme: 'UNRUN',
            }),
        );
    });
} finally {
    await app.close();
}
