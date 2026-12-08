// Lost settings replies and source-authored invalid configuration remain repairable: a value its
// option refuses stands in, the preview stays current with the problem located at the value and
// saying what the option takes, the source downloads exactly, and Undo, Redo and Replace All move
// between it and the repaired source.
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import { storySource } from './story_fixture.mjs';
import {
    withEditorBrowser,
    awaitPublication,
    check,
    compositionAt,
    enterField,
    openComposition,
    openSourcePane,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, jsHook } from './editor_hooks.mjs';
const [worker = 'build-editor-typography-native/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-typography-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('dependencies/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        // Read-only access to pinned CodeMirror view/state; never dispatch a query or
        // refresh the panel from this observer. Missing internals are explicit evidence.
        const observe = (selector) =>
            b.evaluate(`(()=>{
  const e=document.querySelector(${JSON.stringify(selector)}),v=document.querySelector('.cm-content')?.cmTile?.root?.view,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent),q=v?.state.values.find(x=>x?.query?.spec)?.query.spec;
  const model=v?.state.doc.toString(),matches=[];if(q?.valid){const c=q.getCursor(v.state);for(let m=c.next();!m.done&&matches.length<16;m=c.next())matches.push(m.value);}
  const label=e=>e?{tag:e.tagName,id:e.id,name:e.getAttribute('name'),test:e.dataset.test,classes:e.className}:null;
  const ancestors=[];for(let a=e;a&&ancestors.length<8;a=a.parentElement)ancestors.push({...label(a),hidden:a.hidden,display:getComputedStyle(a).display,visibility:getComputedStyle(a).visibility,open:a instanceof HTMLDetailsElement?a.open:undefined});
  return {selector:${JSON.stringify(selector)},count:document.querySelectorAll(${JSON.stringify(selector)}).length,present:!!e,disabled:e?.disabled,disabledType:typeof e?.disabled,width:e?.getBoundingClientRect().width,height:e?.getBoundingClientRect().height,ancestors,active:label(document.activeElement),search:document.querySelector(${jsHook('search.text')})?.value,replacement:document.querySelector(${jsHook('search.replacement')})?.value,query:q?{search:q.search,replace:q.replace,valid:q.valid,caseSensitive:q.caseSensitive,wholeWord:q.wholeWord,literal:q.literal,matches}:null,countText:document.querySelector(${jsHook('search.count')})?.textContent,model,document:d.document,revision:d.revision,history:d.history,queue:{...d.queue,installedUrl:undefined,installationUrl:undefined},previewActive:document.querySelector(${jsHook('preview.frame')})?.contentWindow.litrynPreview?.isActive(),trace:window.repairTrace||[]};
 })()`);
        const host = () => {
            const s = app.snapshot();
            return {
                document: s.document,
                revision: s.revision,
                source: s.source,
                projection: s.projection,
                cursor: s.cursor,
                steps: s.steps,
                preview: s.preview,
                phase: s.phase,
                renderStatus: s.renderStatus,
            };
        };
        const click = async (selector) => {
            await b.reveal(selector);
            const initial = await observe(selector);
            let last = initial;
            try {
                await b.wait(async () => {
                    last = await observe(selector);
                    return last.present && !last.disabled && last.width > 0;
                });
            } catch (error) {
                console.error(
                    JSON.stringify({
                        stage: 'control-unavailable',
                        browser: b.version,
                        host: host(),
                        initial,
                        last,
                    }),
                );
                throw error;
            }
            await b.clickElement(selector);
        };
        const ready = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)};})()`,
            );
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await openSourcePane(b);
        const source = storySource(
            '\\style(basic,align:justify)\n\\document(style:basic)\n\n',
            'Hello.',
        );
        await click('.cm-content');
        await b.key('a', ['Control']);
        await b.type(source);
        await b.wait(
            () => app.snapshot().projection === source && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await openComposition(b);
        const before = app.snapshot();
        await compositionAt(b, `${before.document}:${before.revision}`);
        const wordMax = JSON.stringify(fieldControl('typography.word-spacing-max'));
        await b.evaluate(
            `(()=>{const original=fetch.bind(window);window.settingsRequests=[];let lost=false;window.fetch=async(...args)=>{const response=await original(...args);if(String(args[0])==='command'&&JSON.parse(args[1].body).kind==='redo')await new Promise(resolve=>window.releaseRepairRedo=resolve);if(String(args[0])==='command'&&JSON.parse(args[1].body).kind==='composition'){settingsRequests.push(JSON.parse(args[1].body));if(!lost){lost=true;throw Error('Controlled lost settings reply after native commit');}}return response;};})()`,
        );
        await enterField(b, fieldControl('typography.word-spacing-max'), '175');
        await b.wait(
            () =>
                app.snapshot().revision !== before.revision && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${wordMax}).value==="175"&&!document.querySelector(${wordMax}).disabled`,
            ),
        );
        check(
            app.snapshot().cursor === before.cursor + 1 &&
                BigInt(app.snapshot().revision) === BigInt(before.revision) + 1n,
            'Lost settings reply commits once',
        );
        const requests = await b.evaluate('settingsRequests');
        check(
            requests.length === 2 && JSON.stringify(requests[0]) === JSON.stringify(requests[1]),
            'Settings replay retains exact identity and typed payload',
        );
        const valid = app.snapshot().projection;
        await click(hook('properties.toggle'));
        // Host commitment precedes browser adoption and Undo/Redo focus restoration.
        // Source repair requires that acknowledgement, never a valid native preview.
        const sourceMatches = (o, expected) =>
            o.document === expected.document &&
            o.revision === expected.revision &&
            o.model === expected.projection &&
            o.queue?.busy === false &&
            o.queue?.pendingCommands === 0;
        const sourceReady = async (expected) => {
            let last;
            try {
                await b.wait(async () => {
                    last = await observe('.cm-content');
                    return sourceMatches(last, expected);
                });
            } catch (error) {
                console.error(
                    JSON.stringify({
                        stage: 'source-acknowledgement-wait',
                        browser: b.version,
                        expected: {
                            document: expected.document,
                            revision: expected.revision,
                            projection: expected.projection,
                        },
                        last,
                    }),
                );
                throw error;
            }
        };
        const replaceSource = async (from, to) => {
            const expected = app.snapshot();
            await sourceReady(expected);
            await click('.cm-content');
            await b.key('f', ['Control']);
            await click(hook('search.text'));
            await b.key('a', ['Control']);
            await b.type(from);
            if (
                !(await b.evaluate(
                    `document.querySelector(${jsHook('search.panel', ' details')}).open`,
                ))
            )
                await click(`${hook('search.panel')} summary`);
            await click(hook('search.replacement'));
            await b.key('a', ['Control']);
            await b.type(to);
            const observed = await observe(hook('search.replace-all'));
            check(
                sourceMatches(observed, expected) &&
                    observed.active?.test === 'search.replacement' &&
                    observed.search === from &&
                    observed.replacement === to &&
                    observed.query?.search === from &&
                    observed.query?.replace === to &&
                    observed.query.valid &&
                    observed.query.matches.length === 1,
                'Real search/replacement input stays in the current source panel: ' +
                    JSON.stringify(observed),
            );
            check(
                app.snapshot().source === expected.source &&
                    app.snapshot().revision === expected.revision &&
                    app.snapshot().cursor === expected.cursor,
                'Entering a query/replacement cannot edit source or history',
            );
            await click(hook('search.replace-all'));
            await click(hook('search.close'));
        };
        const invalid = valid.replace('align:justify', 'align:justified');
        // The refused value is the one problem, at its own bytes (3035: a value of a kind its
        // option refuses); the document composes with it standing in.
        const at = invalid.indexOf('justified');
        const located = () => {
            const problems = app.snapshot().problems.filter((p) => p.code < 4000);
            return (
                problems.length === 1 &&
                problems[0].code === 3035 &&
                problems[0].from === at &&
                problems[0].to === at + 'justified'.length
            );
        };
        const standsIn = () =>
            app.snapshot().projection === invalid &&
            app.snapshot().preview === 'current' &&
            located();
        await replaceSource('justify', 'justified');
        await b.wait(standsIn);
        await b.wait(ready);
        // Its Problems row says what `align` takes, once the problem help has arrived.
        await b.wait(() =>
            b.evaluate(
                `(document.querySelector(${jsHook('problems.list')})?.textContent??'').includes('\`align\` takes')`,
            ),
        );
        const files = new Set(await fs.readdir(b.downloadDir));
        await click(
            (await b.evaluate(`document.querySelector(${jsHook('file.download-source')}).hidden`))
                ? hook('file.save-source')
                : hook('file.download-source'),
        );
        let downloaded;
        await b.wait(async () => {
            downloaded = (await fs.readdir(b.downloadDir)).find(
                (n) => n.endsWith('.litryn') && !files.has(n),
            );
            return (
                !!downloaded &&
                !(await fs.readdir(b.downloadDir)).some((n) => n.endsWith('.part')) &&
                (await fs.stat(path.join(b.downloadDir, downloaded))).size ===
                    Buffer.byteLength(invalid)
            );
        });
        check(
            (await fs.readFile(path.join(b.downloadDir, downloaded), 'utf8')) === invalid,
            'Invalid configuration source downloads exactly',
        );
        await b.wait(
            () =>
                app.snapshot().exported &&
                b.evaluate(
                    `document.querySelector(${jsHook('preview.pane')}).getAttribute("aria-busy")==="false"`,
                ),
        );
        await click(hook('edit.undo'));
        await b.wait(
            () =>
                app.snapshot().projection === valid &&
                app.snapshot().preview === 'current' &&
                !app.snapshot().problems.some((p) => p.code < 4000),
        );
        await b.wait(ready);
        await b.evaluate(`(()=>{
  const v=document.querySelector('.cm-content').cmTile.root.view;window.repairTrace=[];
  const record=(type,extra={})=>{const a=document.activeElement,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);repairTrace.push({type,...extra,at:performance.now(),active:a?.getAttribute('name')||a?.className,revision:d.revision,model:v.state.doc.toString().slice(0,1024),search:document.querySelector(${jsHook('search.text')})?.value,replace:document.querySelector(${jsHook('search.replacement')})?.value});if(repairTrace.length>100)repairTrace.shift();};
  for(const type of ['focusin','input','beforeinput','keydown','pointerdown','click'])document.addEventListener(type,e=>record(type,{target:e.target.getAttribute?.('name')||e.target.className,test:e.target.closest?.('[data-test]')?.dataset.test,key:e.key,inputType:e.inputType,trusted:e.isTrusted}),true);
  const update=v.update.bind(v);v.update=tr=>{const result=update(tr);record('transaction',{changed:tr.some(t=>t.docChanged)});return result;};
 })()`);
        await click(hook('edit.redo'));
        // The host has committed Redo; its page is composed once the held acknowledgement lets the
        // editor ask for it.
        await b.wait(() => app.snapshot().projection === invalid);
        const redo = app.snapshot();
        await b.wait(() => b.evaluate('!!window.releaseRepairRedo'));
        const held = await observe('.cm-content');
        check(
            held.revision !== redo.revision &&
                held.model === valid &&
                held.queue.busy &&
                !held.previewActive,
            'Redo committed but response remains held; old source/paint has no new authority',
        );
        let heldRejected = false;
        try {
            await replaceSource('justified', 'justify');
        } catch (error) {
            if (error.message !== 'Browser condition timed out') throw error;
            heldRejected = true;
        }
        check(heldRejected, 'A genuinely pending acknowledgement cannot admit source repair');
        check(
            !(await b.evaluate(`!!document.querySelector(${jsHook('search.panel')})`)),
            'Waiting for Redo cannot initiate search input',
        );
        check(
            app.snapshot().source === redo.source && app.snapshot().cursor === redo.cursor,
            'Held acknowledgement wait cannot change native source/history',
        );
        await b.evaluate('releaseRepairRedo()');
        await sourceReady(redo);
        await b.wait(standsIn);
        await b.wait(ready);
        const acknowledged = await observe('.cm-content');
        check(
            acknowledged.model === invalid && standsIn(),
            'Source repair admitted with the refused value standing in, located, and current',
        );
        check(
            !sourceMatches({ ...acknowledged, model: valid }, redo) &&
                !sourceMatches({ ...acknowledged, revision: held.revision }, redo) &&
                !sourceMatches(
                    { ...acknowledged, queue: { ...acknowledged.queue, pendingCommands: 1 } },
                    redo,
                ),
            'Wrong source/revision or stranded source work still refuses',
        );
        // Actual CodeMirror queries, entered through real input, retain no-match and
        // empty-query refusal; neither may mutate the invalid source or its journal.
        await click('.cm-content');
        await b.key('f', ['Control']);
        await b.type('absent-repair-text');
        let noMatch = await observe(hook('search.replace-all'));
        check(
            noMatch.query?.valid && noMatch.query.matches.length === 0 && noMatch.disabled,
            'No-match Replace All refuses',
        );
        await b.key('a', ['Control']);
        await b.key('Backspace');
        noMatch = await observe(hook('search.replace-all'));
        check(noMatch.query?.valid === false && noMatch.disabled, 'Empty/invalid query refuses');
        await click(hook('search.close'));
        check(
            app.snapshot().source === redo.source &&
                app.snapshot().revision === redo.revision &&
                app.snapshot().cursor === redo.cursor,
            'Refused queries preserve exact invalid source/history',
        );
        console.log(
            JSON.stringify({
                stage: 'redo-source-acknowledged',
                browser: b.version,
                revision: redo.revision,
                heldRejected,
                invalidSourceEditable: true,
                negativeQueries: true,
            }),
        );
        const repaired = invalid.replace('align:justified', 'align:justify');
        await replaceSource('justified', 'justify');
        await b.wait(
            () =>
                app.snapshot().projection === repaired &&
                app.snapshot().preview === 'current' &&
                !app.snapshot().problems.some((p) => p.code < 4000),
        );
        await b.wait(ready);
        check(
            app.snapshot().cursor === redo.cursor + 1 &&
                BigInt(app.snapshot().revision) === BigInt(redo.revision) + 1n,
            'Real Replace All repairs in exactly one native transaction',
        );
        check(
            await b.evaluate(
                "repairTrace.some(e=>e.type==='click'&&e.test==='search.replace-all'&&e.trusted)",
            ),
            'Repair uses the real Replace All gesture',
        );
        await awaitPublication(b, app);
        check(
            app.snapshot().usage.optimized,
            'Source repair adopts the requested native algorithm',
        );
        const diagnostic = await b.evaluate(
            `JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent)`,
        );
        check(
            diagnostic.timing.command.document === app.snapshot().document &&
                diagnostic.timing.command.cpuUs >= 0 &&
                diagnostic.timing.render.revision === app.snapshot().revision &&
                diagnostic.timing.frame.revision === app.snapshot().revision,
            'Diagnostic stages retain their actual command/render/frame identities',
        );
        check(
            diagnostic.timing.frame.readerMarks.length <= 32 &&
                diagnostic.queue.pendingCommands === 0 &&
                BigInt(diagnostic.allocationBytes.retained) > 0n,
            'Diagnostics are bounded and separate queue and retained allocation facts',
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                lostSettingsReplyExactlyOnce: true,
                identicalReplay: true,
                panelAcknowledged: true,
                invalidSourceRetained: true,
                invalidDownloadExact: true,
                undoRedo: true,
                sourceRepair: true,
                osIme: 'UNRUN',
            }),
        );
    });
} finally {
    await app.close();
}
