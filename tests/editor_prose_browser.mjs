import { commitChoice } from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
// Real policy change and native-page editing; no test-only mutation route.
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import {
    clickExample,
    withEditorBrowser,
    awaitPublication,
    check,
    chooseSplit,
} from './editor_browser_driver.mjs';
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
                `(()=>{const w=document.querySelector('iframe')?.contentWindow;return w?.litrynPreview?.isActive()&&JSON.parse(w.document.querySelector('#snapshot').textContent).revision===${JSON.stringify(app.snapshot().revision)};})()`,
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        await b.wait(ready);
        await b.evaluate('window.confirm=()=>true');
        const document = app.snapshot().document;
        await click('[data-command=examples]');
        await clickExample(b, 'Fit-aware prose comparison');
        await b.wait(
            () => app.snapshot().document !== document && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await awaitPublication(b, app);
        const v1 = app.snapshot().source,
            before = structuredClone(app.snapshot().usage);
        check(before.overfull > 0, 'The unchanged v1 comparison has actual avoidable overflow');
        await click('[aria-controls=typography-panel]');
        await b.wait(() =>
            b.evaluate('!document.querySelector("#composition-objective").disabled'),
        );
        await b.evaluate('document.querySelector("#composition-objective").value="2"');
        await commitChoice(b, '#composition-objective');
        await b.wait(() => app.snapshot().source !== v1 && app.snapshot().preview === 'current');
        await b.wait(ready);
        await awaitPublication(b, app);
        const v2 = app.snapshot().source,
            after = structuredClone(app.snapshot().usage);
        check(
            Buffer.from(v2, 'base64').toString() ===
                Buffer.from(v1, 'base64').toString().replace('score-only', 'fit-first'),
            'Only the authored policy Symbol changes',
        );
        check(
            app.snapshot().steps === 1 && app.snapshot().cursor === 1,
            'One policy change is one history step',
        );
        check(
            after.overfull === 0 && after.totalOverflow === '0' && after.lines > 1,
            'V2 finds the independently fitting breakable-word path',
        );
        await b.screenshot(`/tmp/litryn-prose-${b.firefox ? 'firefox' : 'chrome'}-profile.png`);
        await click('#typography-panel [data-command=typography]');
        // Source endpoint is derived from the published native first cell.
        const firstPoint = () =>
            b.evaluate(
                `(async()=>{const f=document.querySelector('iframe'),w=f.contentWindow,d=(await ${snapshotExpression('w')}),v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,p=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,svg=w.document.querySelectorAll('svg.page')[n(p+8)],pt=new w.DOMPoint(q(p+48)+(q(p+64)-q(p+48))*.05,(q(p+56)+q(p+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+pt.x,y:r.y+pt.y};})()`,
            );
        const point = await firstPoint();
        await b.click(point.x, point.y);
        await b.type('Z');
        await b.wait(() => app.snapshot().source !== v2 && app.snapshot().preview === 'current');
        await b.wait(ready);
        check(
            Buffer.from(app.snapshot().source, 'base64').toString() ===
                Buffer.from(v2, 'base64').toString().replace('{\nhyphenation', '{\nZhyphenation'),
            'Native visual insertion preserves authored settings',
        );
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().source === v2 && app.snapshot().preview === 'current');
        await b.wait(ready);
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().source === v1 && app.snapshot().preview === 'current');
        await b.wait(ready);
        await awaitPublication(b, app);
        check(app.snapshot().usage.overfull === before.overfull, 'Undo restores v1 layout');
        await click('[data-command=redo]');
        await b.wait(() => app.snapshot().source === v2 && app.snapshot().preview === 'current');
        await b.wait(ready);
        const files = new Set(await fs.readdir(b.downloadDir));
        await click(
            (await b.evaluate('document.querySelector("#download-button").hidden'))
                ? '#save-button'
                : '#download-button',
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
                    Buffer.from(v2, 'base64').length
            );
        });
        file = path.join(b.downloadDir, file);
        check((await fs.readFile(file)).toString('base64') === v2, 'Exact v2 source is downloaded');
        const identity = app.snapshot().document;
        await b.wait(
            () =>
                app.snapshot().exported &&
                b.evaluate('!document.querySelector("[data-command=open]").disabled'),
        );
        await b.files('#open-file', [file]);
        await b.wait(() => app.snapshot().document !== identity);
        check(
            app.snapshot().source === v2 && !app.snapshot().trusted && !app.snapshot().steps,
            'Reopen preserves source and resets trust/history',
        );
        if (!app.snapshot().authorized) await click('[data-command=trust]');
        await b.wait(() => app.snapshot().preview === 'current');
        await b.wait(ready);
        await awaitPublication(b, app);
        check(
            app.snapshot().usage.overfull === 0 &&
                JSON.stringify(app.snapshot().usage.lineDetails) ===
                    JSON.stringify(after.lineDetails),
            'Reopened layout is equivalent',
        );
        await b.screenshot(`/tmp/litryn-prose-${b.firefox ? 'firefox' : 'chrome'}-pages.png`);
        // The unchanged English spacing body with explicit Book v2 opens cold here.
        const previousDocument = app.snapshot().document;
        await click('[data-command=examples]');
        await clickExample(b, 'Book fit-first');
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
            'Book v2 uses real automatic/optical effects and certified search at Open',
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
            'Book v2 edits use certified search',
        );
        check(
            Buffer.from(app.snapshot().source, 'base64').toString() ===
                Buffer.from(bookSource, 'base64').toString().replace('Typography', 'ZTypography'),
            'Book v2 native typing preserves exact source',
        );
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === bookSource && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await click('#source-editor');
        await b.key('Home', ['Control']);
        await b.key('f', ['Control']);
        await click('[name=search]');
        await b.key('a', ['Control']);
        await b.type('Typography');
        if (
            !(await b.evaluate(
                'document.querySelector(".source-search details")?.open||document.querySelector(".source-search").open',
            ))
        )
            await click('.source-search summary');
        await click('[name=replace]');
        await b.key('a', ['Control']);
        await b.type('TypographyZ');
        await click('[data-search=all]');
        await click('[data-search=close]');
        await b.wait(
            () => app.snapshot().source !== bookSource && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        check(
            Buffer.from(app.snapshot().source, 'base64').toString() ===
                Buffer.from(bookSource, 'base64')
                    .toString()
                    .replaceAll('Typography', 'TypographyZ'),
            'Book v2 source typing uses shared native history',
        );
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === bookSource && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                v1: { lines: before.lines, overfull: before.overfull },
                v2: { lines: after.lines, overfull: after.overfull, overflow: after.totalOverflow },
                book: {
                    lines: book.lines,
                    automatic: book.automaticBreaks,
                    optical: book.optical,
                    materializations: book.searchUsed[3],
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
