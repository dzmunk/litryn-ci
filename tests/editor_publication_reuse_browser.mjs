// Real publication adoption: paint equality never supplies query/edit authority.
import assert from 'node:assert/strict';
import { decodeRun } from './native_svg_oracle.mjs';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, chooseSplit } from './editor_browser_driver.mjs';
import { fixtures } from './editor_prose_fixtures.mjs';
import { atStoryEnd, caretAtOffset, caretToStoryEnd, paragraphStart } from './story_fixture.mjs';
const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const row = fixtures().find((r) => r.name === 'varied-prose-100-tracking');
// Independent decoding of the editor's glyph runs (TEXT_DISPLAY, Glyph runs): per page, each
// draw's outline name and fifteen decimal fields, an empty field repeating the previous glyph's.
function artifactPaint(html) {
    const article = html.slice(html.indexOf('<article id="document"'), html.indexOf('</article>'));
    const pages = article
        .split('<section data-page=')
        .slice(1)
        .map((section) => {
            const draws = [];
            for (const run of section.matchAll(/<g data-lines="[^"]*" data-glyphs="[^"]*"\/>/g))
                for (const fields of decodeRun(run[0]))
                    draws.push([
                        'g' + ((BigInt(fields[1]) << 32n) + BigInt(fields[2])).toString(),
                        ...fields,
                    ]);
            return draws;
        });
    const outlines = Object.fromEntries(
        [...article.matchAll(/<path id="([^"]*)" d="([^"]*)"\/>/g)].map((m) => [m[1], m[2]]),
    );
    return { pages, outlines };
}
// The installed paint read through the installer: the same per-page draws, and each outline
// name's path data.
const installedPaint = `(()=>{const w=document.querySelector('#native-frame').contentWindow,i=w.litrynPreviewInstallation,p=w.litrynPreview.publication,pages=[...w.document.querySelectorAll('svg.page')].map((s,pi)=>{const out=[];for(let k=0;;k++){const a=i.diagnostic(p,pi,k);if(!a)break;out.push([a.outline,...a.fields]);}return out;});const names=[...new Set(pages.flat().map(d=>d[0]))];return{pages,outlines:Object.fromEntries(names.map(n=>[n,i.outline(p,n)]))};})()`;
const usedOutlines = (paint) =>
    Object.fromEntries(
        [...new Set(paint.pages.flat().map((d) => d[0]))].map((n) => [n, paint.outlines[n]]),
    );
const dir = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-reuse-'));
const file = path.join(dir, 'prose.litryn');
await fs.writeFile(file, row.source);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
        (f) => `tests/fonts/tinos/Tinos-${f}.ttf`,
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        try {
            await b.navigate(app.url);
            await chooseSplit(b);
        } catch (error) {
            const endpoint = {
                origin: new URL(app.url).origin,
                document: app.snapshot().document,
                revision: app.snapshot().revision,
            };
            try {
                const r = await fetch(app.url, { signal: AbortSignal.timeout(2000) });
                endpoint.httpStatus = r.status;
                await r.body?.cancel();
            } catch (probe) {
                endpoint.httpError = String(probe);
            }
            console.error('Publication host at navigation failure:', JSON.stringify(endpoint));
            throw error;
        }
        const ready = () =>
            b
                .wait(() =>
                    b.evaluate(
                        `(()=>{const p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false';})()`,
                    ),
                )
                .catch(async (error) => {
                    throw Error(
                        error.message +
                            ': ' +
                            (await b.evaluate('document.querySelector("#notice").textContent')) +
                            ' ' +
                            JSON.stringify({
                                phase: app.snapshot().phase,
                                renderStatus: app.snapshot().renderStatus,
                                exhausted: app.snapshot().usage?.exhausted,
                            }),
                    );
                });
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${JSON.stringify(selector)})&&!document.querySelector(${JSON.stringify(selector)}).disabled`,
                ),
            );
            await b.clickElement(selector);
        };
        await ready();
        await b.evaluate('window.confirm=()=>true');
        await b.files('#open-file', [file]);
        await b.wait(() => app.snapshot().projection === row.source && !app.snapshot().trusted);
        if (!app.snapshot().authorized) await click('[data-command=trust]');
        await ready();
        await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame');window.__reuse={frame:f,realm:f.contentWindow,preview:f.contentWindow.litrynPreview,sink:f.contentDocument.querySelector('[aria-label="Committed native text input"]'),pane:f.contentDocument.querySelector('#document'),svg:f.contentDocument.querySelector('svg.page'),outline:f.contentDocument.querySelector('defs path'),paint:f.contentDocument.querySelector('svg.page use')};})()`,
        );
        await click('#source-editor');
        await caretToStoryEnd(b, row.source);
        await b.type('S');
        await b.wait(() => app.snapshot().projection === atStoryEnd(row.source, 'S'));
        await ready();
        check(
            await b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),old=window.__reuse;return f===old.frame&&f.contentWindow===old.realm&&f.contentDocument.querySelector('#document')===old.pane&&f.contentDocument.querySelector('svg.page')===old.svg&&f.contentDocument.querySelector('svg.page use')===old.paint&&f.contentDocument.querySelector('defs path')===old.outline&&!old.preview.isActive()&&old.preview.storage().native.wasmHeapBytes===0&&old.preview.commandSelection(old.preview.publication)===null&&f.contentWindow.litrynPreview!==old.preview;})()`,
            ),
            'Exact paint node reused with fresh reader; retained old callbacks refuse',
        );
        check(
            await b.evaluate(
                `(()=>{const old=window.__reuse,w=old.realm,host=window.litrynEditorFrame,keydown=host.keydown;let calls=0;host.keydown=(...args)=>{calls++;return keydown(...args);};try{old.sink.dispatchEvent(new w.KeyboardEvent('keydown',{key:'Escape',bubbles:true}));w.CSS.highlights.set('component',new w.Highlight());old.preview.clear();const kept=w.CSS.highlights.has('component');w.CSS.highlights.delete('component');return calls===0&&kept;}finally{host.keydown=keydown;}})()`,
            ),
            'Retired sink callbacks and clear cannot act through the persistent realm',
        );
        const work = await b.evaluate(
            'document.querySelector("#native-frame").contentWindow.litrynPreviewInstallation.observe()',
        );
        check(work.reusedPages >= 11 && work.staging === 0, 'Eleven unchanged pages reused');
        // Independent canonical draw/outline comparison with the full native artifact.
        let url = new URL(app.snapshot().artifact.url, app.url).href;
        const html = await (await fetch(url)).text();
        const expected = artifactPaint(html);
        const actual = await b.evaluate(installedPaint);
        assert.deepEqual(actual.pages, expected.pages);
        assert.deepEqual(actual.outlines, usedOutlines(expected));
        // First/middle insertions change global diagnostic offsets and may renumber
        // glyph resources. Retained paint must still expose every current tuple/href.
        const locationReuse = [];
        for (const [paragraph, insertion, stable] of [
            [0, 'Z', true],
            [50, 'Z', true],
            [0, 'An added paragraph changes page placement.\n\n', false],
        ]) {
            await click('[data-command=undo]');
            await b.wait(() => app.snapshot().projection === row.source);
            await ready();
            await b.evaluate(
                `(()=>{const w=document.querySelector('#native-frame').contentWindow;window.__pageBefore={preview:w.litrynPreview,pages:[...w.document.querySelectorAll('svg.page')],layers:[...w.document.querySelectorAll('svg.page foreignObject[data-glyphs]')]};})()`,
            );
            await click('#source-editor');
            await caretAtOffset(b, paragraphStart(row.source, paragraph));
            await b.type(insertion);
            const parts = row.source.split('\n\n');
            parts[paragraph + 1] = insertion + parts[paragraph + 1];
            await b.wait(() => app.snapshot().projection === parts.join('\n\n'));
            await ready();
            const retained = await b.evaluate(
                `(()=>{const d=document.querySelector('#native-frame').contentDocument,old=window.__pageBefore,pages=[...d.querySelectorAll('svg.page')];const layers=[...d.querySelectorAll('svg.page foreignObject[data-glyphs]')];return {pages:pages.filter((p,i)=>p===old.pages[i]).length,layers:layers.filter(l=>old.layers.includes(l)).length,allLayers:layers.length,oldActive:old.preview.isActive(),oldHeap:old.preview.storage().native.wasmHeapBytes};})()`,
            );
            check(
                retained.pages === 12 && !retained.oldActive && retained.oldHeap === 0,
                'Page roots retain current associations across local edits and genuine reflow',
            );
            check(
                retained.layers === retained.allLayers,
                'Retained pages keep their glyph layers; a changed run repaints in place',
            );
            check(
                await b.evaluate(
                    `(()=>{const w=document.querySelector('#native-frame').contentWindow;return w.litrynPreviewInstallation.diagnostic(window.__pageBefore.preview.publication,0,0)===null;})()`,
                ),
                'Retired diagnostic association refuses',
            );
            url = new URL(app.snapshot().artifact.url, app.url).href;
            const expectedCurrent = artifactPaint(await (await fetch(url)).text());
            const current = await b.evaluate(installedPaint);
            assert.deepEqual(current.pages, expectedCurrent.pages);
            assert.deepEqual(current.outlines, usedOutlines(expectedCurrent));
            locationReuse.push({
                paragraph: paragraph + 1,
                stable,
                ...retained,
                currentDiagnostics: true,
            });
            await b.evaluate('(()=>{delete window.__pageBefore;})()');
        }
        // Failed native association and wrong selected revision leave current paint and
        // authority unchanged. Direct staging is read-only and cannot commit source.
        for (const mutation of [
            'resource',
            'revision',
            'packet',
            'document',
            'outline',
            'shell',
            'tuple',
            'snapshot-version',
        ]) {
            const outcome = await b.evaluate(
                `(async()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,p=w.litrynPreview,u=${JSON.stringify(url)};let html=await(await fetch(u)).text();const fetched=html;const expected={document:${JSON.stringify(app.snapshot().document)},revision:p.identity.revision,publication:p.identity.publication};if(${JSON.stringify(mutation)}==='resource')html=html.replace(/data-resource="[0-9]+"/,'data-resource="999999"');else if(${JSON.stringify(mutation)}==='revision')expected.revision='999999';else if(${JSON.stringify(mutation)}==='document')expected.document='999999';else if(${JSON.stringify(mutation)}==='snapshot-version')html=html.replace(/\\{"version":[0-9]+,/,'{"version":999,');else if(${JSON.stringify(mutation)}==='tuple')html=html.replace(/(<g data-lines="[^"]*" data-glyphs=")/,'$1-');else if(${JSON.stringify(mutation)}==='shell')html=html.replace('<header>','<missingheader>');else if(${JSON.stringify(mutation)}==='outline')html=html.replace(/<path id="g[0-9]+" d="[^"]*"\\/>/,'');else html=html.replace('"native":','"missingNative":');if(html===fetched&&!['revision','document'].includes(${JSON.stringify(mutation)}))return 'mutation did not apply';w.CSS.highlights.set('component',new w.Highlight());let refused=false;try{const c=await w.litrynPreviewInstallation.stage(html,u,expected);c?.cancel();}catch{refused=true;}const kept=w.CSS.highlights.has('component');w.CSS.highlights.delete('component');return refused&&kept&&p===w.litrynPreview&&p.isActive()&&w.litrynPreviewInstallation.observe().staging===0;})()`,
            );
            check(
                outcome === true,
                mutation + ' staging refused without changing current publication: ' + outcome,
            );
        }
        // Remove test-only references before lifecycle/retention observation.
        await b.evaluate('delete window.__reuse');
        // Firefox's trusted multi-character input can form several native source
        // batches. Undo each actual journal entry; do not pretend the gesture was one.
        let undoBatches = 0;
        while (app.snapshot().projection !== row.source) {
            check(++undoBatches <= 64, 'Bounded source input history');
            const revision = app.snapshot().revision,
                cursor = app.snapshot().cursor;
            await click('[data-command=undo]');
            await b.wait(() => app.snapshot().revision !== revision);
            check(
                app.snapshot().cursor === cursor - 1,
                'One native Undo step per acknowledged batch',
            );
        }
        await ready();
        // A fully validated but unadopted candidate has no interaction authority.
        // New must cancel it even though the iframe realm itself survives.
        const stagedUrl = new URL(app.snapshot().artifact.url, app.url).href;
        const stagedOwners = await b.evaluate(
            `(async()=>{const w=document.querySelector('#native-frame').contentWindow,p=w.litrynPreview,u=${JSON.stringify(stagedUrl)};window.__cancelledPublication=await w.litrynPreviewInstallation.stage(await(await fetch(u)).text(),u,{document:${JSON.stringify(app.snapshot().document)},revision:p.identity.revision,publication:p.identity.publication});return {currentActive:p.isActive(),candidateActive:window.__cancelledPublication.preview.isActive(),currentHeap:p.storage().native.wasmHeapBytes,candidateHeap:window.__cancelledPublication.preview.storage().native.wasmHeapBytes};})()`,
        );
        check(
            stagedOwners.currentActive &&
                !stagedOwners.candidateActive &&
                stagedOwners.currentHeap > 0 &&
                stagedOwners.candidateHeap > 0,
            'Validated candidate is inactive while both reader heaps are held',
        );
        const oldDocument = app.snapshot().document;
        await click('[data-command=new]');
        await click('[data-command=new-publication]');
        await b.wait(() => app.snapshot().document !== oldDocument);
        await ready();
        check(
            await b.evaluate(
                `(()=>{const c=window.__cancelledPublication;let refused=false;try{c.commit();}catch{refused=true;}const released=c.preview.storage().native.wasmHeapBytes===0;delete window.__cancelledPublication;return refused&&released;})()`,
            ),
            'Document replacement cancels pending adoption and retires its reader',
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                case: row.name,
                sha256: row.sha256,
                work,
                locationReuse,
                undoBatches,
                stagedOwners,
                draws: expected.pages.flat().length,
                canonicalPaint: true,
                freshAuthority: true,
                failedStageAtomic: true,
                sourceExact: true,
                osIme: 'UNRUN',
            }),
        );
    });
} finally {
    await app.close();
    await fs.rm(dir, { recursive: true, force: true });
}
