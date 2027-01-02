// Real publication adoption: paint equality never supplies query/edit authority.
import assert from 'node:assert/strict';
import { decodeRun } from './native_svg_oracle.mjs';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { NEAR, withEditorBrowser, check, openSourcePane } from './editor_browser_driver.mjs';
import { fixtures } from './editor_prose_fixtures.mjs';
import { atStoryEnd, caretAtOffset, caretToStoryEnd, paragraphStart } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const row = fixtures().find((r) => r.name === 'varied-prose-100-tracking');
// Independent decoding of the editor's glyph runs (OUTPUT, Glyph runs): per page, each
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
const installedPaint = `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,i=w.litrynPreviewInstallation,p=w.litrynPreview.publication,pages=[...w.document.querySelectorAll('svg.page')].map((s,pi)=>{const out=[];for(let k=0;;k++){const a=i.diagnostic(p,pi,k);if(!a)break;out.push([a.outline,...a.fields]);}return out;});const names=[...new Set(pages.flat().map(d=>d[0]))];return{pages,outlines:Object.fromEntries(names.map(n=>[n,i.outline(p,n)]))};})()`;
const usedOutlines = (paint) =>
    Object.fromEntries(
        [...new Set(paint.pages.flat().map((d) => d[0]))].map((n) => [n, paint.outlines[n]]),
    );
const dir = temporaryDirectory('litryn-reuse-');
const file = path.join(dir, 'prose.litryn');
await fs.writeFile(file, row.source);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
        (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        try {
            await b.navigate(app.url);
            await openSourcePane(b);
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
        // Ready: the page shows the current revision, every page of it exact unless `whole` is
        // false (pages left pending complete once the session is quiet, PUBLISHING "Pending
        // pages").
        const ready = (whole = true) =>
            b
                .wait(() =>
                    b.evaluate(
                        `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)}&&(${!whole}||!p.pendingNear(${NEAR}))&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                    ),
                )
                .catch(async (error) => {
                    throw Error(
                        error.message +
                            ': ' +
                            (await b.evaluate(
                                `document.querySelector(${jsHook('status.notice')}).textContent`,
                            )) +
                            ' ' +
                            JSON.stringify({
                                phase: app.snapshot().phase,
                                renderStatus: app.snapshot().renderStatus,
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
        await b.files(hook('file.open-input'), [file]);
        await b.wait(() => app.snapshot().projection === row.source && !app.snapshot().trusted);
        if (!app.snapshot().authorized) await click(hook('scripts.trust'));
        await b.wait(() => app.snapshot().authorized);
        await ready();
        await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')});window.__reuse={frame:f,realm:f.contentWindow,preview:f.contentWindow.litrynPreview,sink:f.contentDocument.querySelector('[aria-label="Committed native text input"]'),pane:f.contentDocument.querySelector('#document'),svg:f.contentDocument.querySelector('svg.page'),outline:f.contentDocument.querySelector('defs path'),paint:f.contentDocument.querySelector('svg.page use')};})()`,
        );
        // The fixture's pages on the default page (A4): every one but the last stays as it was.
        const pageCount = await b.evaluate(
            `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page').length`,
        );
        check(pageCount > 4, 'The fixture fills several pages');
        // The lines each page's thumbnail is drawn from, held on the page.
        const pageLines = (name) =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview;return (window.__lines??={})[${JSON.stringify(name)}]=Array.from({length:${pageCount}},(_,i)=>w.litrynPageLines(p.publication,i)),true;})()`,
            );
        await pageLines('before');
        await click(hook('source.editor'));
        await caretToStoryEnd(b, row.source);
        await b.type('S');
        await b.wait(() => app.snapshot().projection === atStoryEnd(row.source, 'S'));
        await ready();
        // Not a wait for the current page: the retained page, after ready().
        check(
            await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),old=window.__reuse;return f===old.frame&&f.contentWindow===old.realm&&f.contentDocument.querySelector('#document')===old.pane&&f.contentDocument.querySelector('svg.page')===old.svg&&f.contentDocument.querySelector('svg.page use')===old.paint&&f.contentDocument.querySelector('defs path')===old.outline&&!old.preview.isActive()&&old.preview.storage().native.wasmHeapBytes===0&&old.preview.commandSelection(old.preview.publication)===null&&f.contentWindow.litrynPreview!==old.preview;})()`,
            ),
            'Exact paint node reused with fresh reader; retained old callbacks refuse',
        );
        check(
            await b.evaluate(
                `(()=>{const old=window.__reuse,w=old.realm,host=window.litrynEditorFrame,keydown=host.keydown;let calls=0;host.keydown=(...args)=>{calls++;return keydown(...args);};try{const same=w.document.querySelector('[aria-label="Committed native text input"]')===old.sink;old.sink.dispatchEvent(new w.KeyboardEvent('keydown',{key:'Shift',bubbles:true}));w.CSS.highlights.set('component',new w.Highlight());old.preview.clear();const kept=w.CSS.highlights.has('component');w.CSS.highlights.delete('component');return same&&calls===0&&kept;}finally{host.keydown=keydown;}})()`,
            ),
            'One input field across publications; retired callbacks and clear cannot act through the persistent realm',
        );
        const work = await b.evaluate(
            `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreviewInstallation.observe()`,
        );
        check(
            work.reusedPages >= pageCount - 1 && work.staging === 0,
            'Every unchanged page reused',
        );
        await pageLines('after');
        assert.deepEqual(
            await b.evaluate(
                `(({before,after})=>before.map((lines,i)=>!!lines?.length&&lines===after[i]))(window.__lines)`,
            ),
            Array.from({ length: pageCount }, (_, i) => i < pageCount - 1),
            'A page an edit leaves alone keeps the lines read of it',
        );
        // The edited page shows the typed character once its runs near the viewport are drawn:
        // its paint is this publication's, each run shown over the page's visible part drawn; an
        // older publication's token is refused. (Typing here is in the source pane, so the page
        // has no caret; the typing endpoint asks the same over the page's caret.)
        const shownPage = `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,s=[...w.document.querySelectorAll('svg.page')].at(-1);s.scrollIntoView({block:'end'});})()`;
        await b.evaluate(shownPage);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,i=w.litrynPreviewInstallation,p=w.litrynPreview,pages=[...w.document.querySelectorAll('svg.page')],r=pages.at(-1).getBoundingClientRect(),at={left:r.left,right:r.right,top:Math.max(r.top,0),bottom:Math.min(r.bottom,w.innerHeight)};return i.painted(p.publication,pages.length-1,at)&&!i.painted(window.__reuse.preview.publication,pages.length-1,at);})()`,
            ),
        );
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
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().projection === row.source);
            await ready();
            await b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;window.__pageBefore={preview:w.litrynPreview,pages:[...w.document.querySelectorAll('svg.page')],layers:[...w.document.querySelectorAll('svg.page foreignObject[data-glyphs]')]};})()`,
            );
            await click(hook('source.editor'));
            await caretAtOffset(b, paragraphStart(row.source, paragraph));
            await b.type(insertion);
            const parts = row.source.split('\n\n');
            parts[paragraph + 1] = insertion + parts[paragraph + 1];
            await b.wait(() => app.snapshot().projection === parts.join('\n\n'));
            await ready();
            // Not a wait for the current page: the retained page, after ready().
            const retained = await b.evaluate(
                `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,old=window.__pageBefore,pages=[...d.querySelectorAll('svg.page')];const layers=[...d.querySelectorAll('svg.page foreignObject[data-glyphs]')];return {pages:pages.filter((p,i)=>p===old.pages[i]).length,layers:layers.filter(l=>old.layers.includes(l)).length,allLayers:layers.length,oldActive:old.preview.isActive(),oldHeap:old.preview.storage().native.wasmHeapBytes};})()`,
            );
            check(
                retained.pages === pageCount && !retained.oldActive && retained.oldHeap === 0,
                'Page roots retain current associations across local edits and genuine reflow',
            );
            check(
                retained.layers === retained.allLayers,
                'Retained pages keep their glyph layers; a changed run repaints in place',
            );
            check(
                await b.evaluate(
                    `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return w.litrynPreviewInstallation.diagnostic(window.__pageBefore.preview.publication,0,0)===null;})()`,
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
        // Change-only installation equals a full one (PUBLISHING "Update transport"): after the
        // same visual edit, the installed pages (their sections, svgs, overlays and caret paint, but
        // not what the canvas draws over them a moment later), the caret and where three clicks land
        // equal those of the publication loaded whole.
        const frameQuery = jsHook('preview.frame');
        const pageAt = (fx, fy) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frameQuery}),s=f.contentDocument.querySelector('svg.page');s.scrollIntoView({block:'start'});const r=f.getBoundingClientRect(),q=s.getBoundingClientRect();return {x:r.left+q.left+q.width*${fx},y:r.top+q.top+q.height*${fy}};})()`,
            );
        const installed = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${frameQuery}).contentWindow,d=w.document,p=w.litrynPreview;const kids=e=>[...e.children].filter(c=>!c.matches('[data-canvas]')).flatMap(c=>c.localName==='g'&&!c.attributes.length&&c.parentElement.matches('svg.page')?[...c.children]:[c]);const node=e=>e.matches('[data-glyphs]')?'glyphs':e.localName+'('+[...e.attributes].filter(a=>a.name!=='style').map(a=>a.name+'='+a.value).sort().join(' ')+')'+(e.localName==='foreignObject'?'':'['+kids(e).map(node).join('')+']');const c=p.commandSelection(p.publication);return {sections:[...d.querySelectorAll('#document > section[data-page]')].map(node),selection:c&&c.slice(6)};})()`,
            );
        const visualEdit = async () => {
            const start = await pageAt(0.3, 0.15),
                revision = app.snapshot().revision;
            await b.click(start.x, start.y);
            await b.type('Q');
            await b.wait(() => app.snapshot().revision !== revision);
            await ready();
            // What the canvas draws is compared too: it stands on the pages near the view, those
            // shown and one on each side (EDITOR_APP "Handles drawn again"), and on no other.
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=document.querySelector(${frameQuery}).contentDocument,pages=[...d.querySelectorAll('svg.page')],shown=pages.flatMap((p,i)=>{const r=p.getBoundingClientRect();return r.bottom>0&&r.top<d.defaultView.innerHeight?[i]:[];});return pages.every((p,i)=>!!p.querySelector('[data-publishing-edge]')===(i>=shown[0]-1&&i<=shown.at(-1)+1));})()`,
                ),
            );
            const state = await installed(),
                landed = [];
            // The installed draws equal the published artifact's (the full route reads none).
            const artifact = artifactPaint(
                await (await fetch(new URL(app.snapshot().artifact.url, app.url).href)).text(),
            );
            if (!(await b.evaluate('!!window.litrynFullPublication'))) {
                const paint = await b.evaluate(installedPaint);
                assert.equal(paint.pages.length, artifact.pages.length);
                paint.pages.forEach((draws, i) =>
                    assert.ok(
                        JSON.stringify(draws) === JSON.stringify(artifact.pages[i]),
                        `Change-only installation draws page ${i} as published`,
                    ),
                );
                assert.ok(
                    JSON.stringify(paint.outlines) === JSON.stringify(usedOutlines(artifact)),
                    'Change-only installation draws the published outlines',
                );
            }
            for (const [fx, fy] of [
                [0.5, 0.3],
                [0.6, 0.45],
                [0.25, 0.6],
            ]) {
                const at = await pageAt(fx, fy),
                    before = JSON.stringify((await installed()).selection);
                await b.click(at.x, at.y);
                await b.wait(async () => JSON.stringify((await installed()).selection) !== before);
                landed.push((await installed()).selection);
            }
            const projection = app.snapshot().projection,
                undone = app.snapshot().revision;
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().revision !== undone);
            await ready();
            return { state, landed, projection };
        };
        const changeOnly = await visualEdit();
        await b.evaluate('window.litrynFullPublication=true');
        const whole = await visualEdit();
        await b.evaluate('delete window.litrynFullPublication');
        assert.equal(changeOnly.projection, whole.projection, 'The same visual edit');
        // A staged page groups its paint in one plain group (to move it whole); a page loaded whole
        // has none, so the comparison reads through it. A run of glyphs is compared by its draws,
        // against the artifact (its layer may still be its placeholder until it comes near the
        // viewport). The first difference of each page is named.
        assert.equal(changeOnly.state.sections.length, whole.state.sections.length);
        changeOnly.state.sections.forEach((page, i) => {
            const other = whole.state.sections[i];
            let at = 0;
            while (at < page.length && page[at] === other[at]) at++;
            assert.equal(
                page.slice(Math.max(0, at - 160), at + 160),
                other.slice(Math.max(0, at - 160), at + 160),
                `Change-only installation equals a full one: page ${i}`,
            );
        });
        assert.deepEqual(changeOnly.state.selection, whole.state.selection, 'The same caret');
        assert.deepEqual(changeOnly.landed, whole.landed, 'Clicks land where a full one has them');
        // A pending page (PUBLISHING "Update transport"): a publication whose page table
        // marks every page after the second pending keeps those pages' shown paint as it stands,
        // marked, with no caret on them; a press on one waits, and the completing generation of
        // the same publication takes it there.
        const pendingFrom = 2;
        // The full publication above loaded a frame whole, which has no installed paint to keep
        // (a pending page there shows what the publication carries): an edit and its Undo install
        // in place first.
        {
            const start = await pageAt(0.3, 0.15),
                revision = app.snapshot().revision;
            await b.click(start.x, start.y);
            await b.type('P');
            await b.wait(() => app.snapshot().revision !== revision);
            await ready();
            const typed = app.snapshot().revision;
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().revision !== typed);
            await ready();
        }
        // The synthetic pending pages stay pending while the checks below look at them.
        await b.evaluate('window.litrynCompletionHeld=true');
        await b.evaluate(
            `(()=>{const w=document.querySelector(${frameQuery}).contentWindow,installer=w.litrynPreviewInstallation;window.__partial={svgs:[...w.document.querySelectorAll('svg.page')]};w.litrynPreviewInstallation={...installer,stage:(html,url,expected)=>{w.litrynPreviewInstallation=installer;if(typeof html!=='string'&&html.pages){window.__partial.staged={html,url,expected,states:html.pages.states.slice()};html.pages.states.fill(0,${pendingFrom});}return installer.stage(html,url,expected);}};})()`,
        );
        {
            const start = await pageAt(0.3, 0.15),
                revision = app.snapshot().revision;
            await b.click(start.x, start.y);
            await b.type('P');
            await b.wait(() => app.snapshot().revision !== revision);
            await ready(false);
        }
        const partial = await b.evaluate(
            `(()=>{const w=document.querySelector(${frameQuery}).contentWindow,d=w.document,q=window.__partial,sections=[...d.querySelectorAll('#document > section[data-page]')];return {staged:!!q.staged,pages:sections.length,marked:q.staged?[...q.staged.html.pages.states].flatMap((v,i)=>v&1?[]:[i]):null,pending:sections.filter(s=>s.hasAttribute('data-pending')).map(s=>Number(s.dataset.page)),kept:sections.slice(${pendingFrom}).every((s,i)=>s.querySelector('svg.page')===q.svgs[${pendingFrom}+i]),focusPage:w.litrynPreview.selectionState().focusPage};})()`,
        );
        check(partial.staged, 'The edit was installed from its sections and page table');
        // The table marks every page from the third pending, and any the worker left pending.
        check(
            partial.marked.at(-1) === partial.pages - 1 &&
                partial.marked.includes(pendingFrom) &&
                !partial.marked.includes(0),
            'The page table marks the pages from the third pending: ' + JSON.stringify(partial),
        );
        assert.deepEqual(
            partial.pending,
            partial.marked,
            'Every page the table marks pending, and no other, is marked',
        );
        check(partial.kept, 'A pending page keeps the shown paint as it stands');
        check(partial.focusPage === 0, 'The caret stays on the exact page it was typed on');
        const pendingAt = await b.evaluate(
            `(()=>{const f=document.querySelector(${frameQuery}),s=f.contentDocument.querySelectorAll('svg.page')[${pendingFrom}];s.scrollIntoView({block:'start'});const r=f.getBoundingClientRect(),q=s.getBoundingClientRect();return {x:r.left+q.left+q.width*0.5,y:r.top+q.top+q.height*0.3};})()`,
        );
        const selectionBefore = JSON.stringify((await installed()).selection);
        // A press asks for its page at once: the answer is held while the page is looked at.
        await b.evaluate(
            `(()=>{const fetched=window.fetch;window.__answers={fetched};window.fetch=async(...args)=>{const answer=await fetched.apply(window,args);if(String(args[0])==='render')while(window.__answers)await new Promise((r)=>setTimeout(r,20));return answer;};})()`,
        );
        await b.click(pendingAt.x, pendingAt.y);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${frameQuery}).contentDocument.documentElement.getAttribute('aria-busy')==='true'`,
            ),
        );
        check(
            JSON.stringify((await installed()).selection) === selectionBefore &&
                (await b.evaluate(
                    `!document.querySelector(${frameQuery}).contentDocument.querySelector('#document > section[data-pending] [data-native-edit]')`,
                )),
            'A press on a pending page places no caret and draws nothing there',
        );
        // Released, the page asked for comes and the quiet session completes the others: the
        // publication in which the pressed page is exact takes the waiting press there.
        await b.evaluate(
            '(window.fetch=window.__answers.fetched,delete window.__answers,delete window.litrynCompletionHeld,delete window.__partial)',
        );
        await ready();
        const completed = await b.evaluate(
            `(()=>{const w=document.querySelector(${frameQuery}).contentWindow,d=w.document;return {pending:d.querySelectorAll('#document > section[data-pending]').length,waiting:d.documentElement.getAttribute('aria-busy')==='true',focusPage:w.litrynPreview.selectionState().focusPage};})()`,
        );
        check(
            completed.pending === 0 && !completed.waiting && completed.focusPage === pendingFrom,
            'The complete publication takes the waiting press on its page: ' +
                JSON.stringify(completed),
        );
        {
            const revision = app.snapshot().revision;
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().revision !== revision);
            await ready();
        }
        // A caret key whose move reaches a pending page waits for it (EDITOR_APP "The caret"):
        // Ctrl+End with the pages from the third pending places its caret only once every page
        // is exact, at the story's end on the last page.
        {
            await b.evaluate('window.litrynCompletionHeld=true');
            await b.evaluate(
                `(()=>{const w=document.querySelector(${frameQuery}).contentWindow,installer=w.litrynPreviewInstallation;w.litrynPreviewInstallation={...installer,stage:(html,url,expected)=>{w.litrynPreviewInstallation=installer;if(typeof html!=='string'&&html.pages)html.pages.states.fill(0,${pendingFrom});return installer.stage(html,url,expected);}};})()`,
            );
            const start = await pageAt(0.3, 0.15),
                revision = app.snapshot().revision;
            await b.click(start.x, start.y);
            await b.type('P');
            await b.wait(() => app.snapshot().revision !== revision);
            await ready(false);
            const held = await b.evaluate(
                `(()=>{const w=document.querySelector(${frameQuery}).contentWindow;return {pending:!!w.litrynPreview.pendingPages(),pages:w.document.querySelectorAll('svg.page').length};})()`,
            );
            check(held.pending, 'Pages from the third are pending before Ctrl+End');
            // Each caret the page places, with whether a page was pending as it did.
            await b.evaluate(
                `(()=>{const h=window.litrynEditorFrame,s=h.selection;window.__placed=[];h.selection=(w)=>{window.__placed.push(!!w.litrynPreview?.pendingPages());return s(w);};window.__selection=s;})()`,
            );
            await b.key('End', [process.platform === 'darwin' ? 'Meta' : 'Control']);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${frameQuery}).contentWindow.litrynPreview.selectionState().focusPage===${held.pages - 1}`,
                ),
            );
            const placed = await b.evaluate(
                '(()=>{const p=window.__placed;window.litrynEditorFrame.selection=window.__selection;delete window.__placed;delete window.__selection;return p;})()',
            );
            check(
                placed.length > 0 && !placed.includes(true),
                'Ctrl+End places its caret only once no page is pending: ' + JSON.stringify(placed),
            );
            await b.evaluate('delete window.litrynCompletionHeld');
            const typed = app.snapshot().revision;
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().revision !== typed);
            await ready();
        }
        url = new URL(app.snapshot().artifact.url, app.url).href;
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
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,p=w.litrynPreview,u=${JSON.stringify(url)};let html=await(await fetch(u)).text();const fetched=html;const expected={document:${JSON.stringify(app.snapshot().document)},revision:p.identity.revision,publication:p.identity.publication};if(${JSON.stringify(mutation)}==='resource')html=html.replace(/data-resource="[0-9]+"/,'data-resource="999999"');else if(${JSON.stringify(mutation)}==='revision')expected.revision='999999';else if(${JSON.stringify(mutation)}==='document')expected.document='999999';else if(${JSON.stringify(mutation)}==='snapshot-version')html=html.replace(/\\{"version":[0-9]+,/,'{"version":999,');else if(${JSON.stringify(mutation)}==='tuple')html=html.replace(/(<g data-lines="[^"]*" data-glyphs=")/,'$1-');else if(${JSON.stringify(mutation)}==='shell')html=html.replace('<header>','<missingheader>');else if(${JSON.stringify(mutation)}==='outline')html=html.replace(/<path id="g[0-9]+" d="[^"]*"\\/>/,'');else html=html.replace('"native":','"missingNative":');if(html===fetched&&!['revision','document'].includes(${JSON.stringify(mutation)}))return 'mutation did not apply';w.CSS.highlights.set('component',new w.Highlight());let refused=false;try{const c=await w.litrynPreviewInstallation.stage(html,u,expected);c?.cancel();}catch{refused=true;}const kept=w.CSS.highlights.has('component');w.CSS.highlights.delete('component');return refused&&kept&&p===w.litrynPreview&&p.isActive()&&w.litrynPreviewInstallation.observe().staging===0;})()`,
            );
            check(
                outcome === true,
                mutation + ' staging refused without changing current publication: ' + outcome,
            );
        }
        // Remove test-only references before lifecycle/retention observation.
        await b.evaluate('delete window.__reuse');
        // Typed text is an Undo step a word (EDITOR_APP "Typing and Undo"). Undo each actual
        // journal entry; do not pretend the gesture was one.
        let undoBatches = 0;
        while (app.snapshot().projection !== row.source) {
            check(++undoBatches <= 64, 'Bounded source input history');
            const revision = app.snapshot().revision,
                cursor = app.snapshot().cursor;
            await click(hook('edit.undo'));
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
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview,u=${JSON.stringify(stagedUrl)};window.__cancelledPublication=await w.litrynPreviewInstallation.stage(await(await fetch(u)).text(),u,{document:${JSON.stringify(app.snapshot().document)},revision:p.identity.revision,publication:p.identity.publication});return {currentActive:p.isActive(),candidateActive:window.__cancelledPublication.preview.isActive(),currentHeap:p.storage().native.wasmHeapBytes,candidateHeap:window.__cancelledPublication.preview.storage().native.wasmHeapBytes};})()`,
        );
        check(
            stagedOwners.currentActive &&
                !stagedOwners.candidateActive &&
                stagedOwners.currentHeap > 0 &&
                stagedOwners.candidateHeap > 0,
            'Validated candidate is inactive while both reader heaps are held',
        );
        const oldDocument = app.snapshot().document;
        await click(hook('file.new'));
        await click(hook('new.create'));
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
