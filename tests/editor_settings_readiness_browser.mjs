// Properties › Composition while a revision is read (EDITOR_APP "Calm while typing"): its fields keep
// the last reading and stay in use, and a choice made then stands as given, waits for that reading
// and is written once, at the revision it read. Controlled response ordering; production controls,
// barriers and native commands remain real.
import path from 'node:path';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import { launchEditor } from '../tools/editor.mjs';
import {
    check,
    chooseValue,
    commitChoice,
    compositionAt,
    compositionReady,
    openComposition,
    openSourcePane,
    settingFeedback,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { atStoryEnd, caretToStoryEnd } from './story_fixture.mjs';
import { fieldControl, hook, jsHook } from './editor_hooks.mjs';
const [worker, browser = 'google-chrome'] = process.argv.slice(2);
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
        await b.navigate(app.url);
        await openSourcePane(b);
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)}&&p.identity.generation===${JSON.stringify(app.snapshot().artifact?.generation)}&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e||e.disabled)throw Error('Control unavailable: '+${JSON.stringify(selector)});const r=e.getBoundingClientRect();if(!r.width||!r.height)throw Error('Control hidden');})()`,
            );
            await b.clickElement(selector);
        };
        const input = fieldControl('typography.hyphenation');
        // The section shows the settings read at the current revision, in use.
        const enabled = async () => {
            await compositionReady(b, input);
            await compositionAt(b, `${app.snapshot().document}:${app.snapshot().revision}`);
        };
        // Properties › Composition, opened once and kept open while nothing is selected.
        const composition = async () => {
            if (
                !(await b.evaluate(
                    `document.querySelector(${jsHook('composition.form')})?.getBoundingClientRect().height>0`,
                ))
            )
                await openComposition(b);
        };
        // The section's one refusal line and the reading's refusal both stand empty.
        // What the section says: its refusal and error lines, empty when it reports nothing.
        const feedback = () =>
            b.evaluate(
                `[${jsHook('typography.setting-error')},${jsHook('typography.error')},${jsHook('typography.action-error')}].map((s)=>document.querySelector(s).textContent).join('')`,
            );
        const quiet = async (message) => {
            const said = await feedback();
            check(said === '', `${message}: ${said}`);
        };
        const verifyInput = async (stage, holdQuery = false) => {
            const point = await b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=await ${snapshotExpression('w')},v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,at=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(q(at+48)+(q(at+64)-q(at+48))*.2,(q(at+56)+q(at+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};})()`,
            );
            await b.click(point.x, point.y);
            // Not a wait for the current page: its caret, after ready().
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),p=f.contentWindow.litrynPreview,c=f.contentDocument.querySelector('[data-native-edit=caret]');return p.isActive()&&p.selectionState().nativeSelection&&p.commandSelection(p.publication)&&c?.getBoundingClientRect().height>0;})()`,
                ),
            );
            // A configuration refresh may outlive both publication adoption and
            // caret acquisition. Observe the complete contract with the driver's existing
            // deadline; a visible caret alone is not evidence that this query has drained.
            const expected = app.snapshot(),
                queueFields = [
                    'busy',
                    'querying',
                    'pendingCommands',
                    'installing',
                    'preparing',
                    'wantedRender',
                    'scheduled',
                ];
            // Not a wait for the current page: what the page shows, observed.
            const observe = () =>
                b.evaluate(
                    `(()=>{const d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent),f=document.querySelector(${jsHook('preview.frame')}),p=f.contentWindow.litrynPreview,e=document.querySelector('.cm-content'),c=f.contentDocument.querySelector('[data-native-edit=caret]');return {document:d.document,revision:d.revision,queue:d.queue,source:[...e.querySelectorAll('.cm-line')].map(n=>n.textContent).join('\\n'),model:e.cmTile?.root?.view.state.doc.toString(),identity:p.identity,active:p.isActive(),selection:p.selectionState().nativeSelection,command:p.commandSelection(p.publication),caret:!!c&&c.getBoundingClientRect().height>0};})()`,
                );
            // cmTile is a read-only test bridge to the pinned CodeMirror document. Missing
            // model/diagnostic fields fail closed; rendered lines alone are not its owner.
            const predicates = (o) => ({
                document: typeof o.document === 'string' && o.document === expected.document,
                revision: typeof o.revision === 'string' && o.revision === expected.revision,
                source: typeof o.source === 'string' && o.source === expected.projection,
                model: typeof o.model === 'string' && o.model === expected.projection,
                publication:
                    o.identity?.revision === expected.revision &&
                    o.identity?.publication === expected.artifact.publication &&
                    o.identity?.generation === expected.artifact.generation,
                authority:
                    o.command?.[0] === expected.document &&
                    o.command?.[2] === expected.revision &&
                    o.command?.[4] === expected.artifact.publication &&
                    o.command?.[5] === expected.artifact.generation,
                active: o.active === true,
                selection: !!o.selection,
                caret: o.caret === true,
                ...Object.fromEntries(
                    queueFields.map((k) => [
                        k,
                        o.queue?.[k] === (k === 'pendingCommands' ? 0 : false),
                    ]),
                ),
            });
            const difference = (actual) => {
                if (typeof actual !== 'string') return { type: typeof actual };
                let at = 0;
                while (
                    at < actual.length &&
                    at < expected.projection.length &&
                    actual[at] === expected.projection[at]
                )
                    at++;
                return {
                    length: actual.length,
                    expectedLength: expected.projection.length,
                    firstMismatch: actual === expected.projection ? null : at,
                    ...(actual === expected.projection
                        ? {}
                        : {
                              actual: actual.slice(Math.max(0, at - 24), at + 48),
                              expected: expected.projection.slice(Math.max(0, at - 24), at + 48),
                          }),
                };
            };
            const report = (o) => ({
                predicates: predicates(o),
                document: { actual: o.document, expected: expected.document },
                revision: { actual: o.revision, expected: expected.revision },
                source: difference(o.source),
                model: difference(o.model),
                queue: Object.fromEntries(
                    queueFields.map((k) => [
                        k,
                        {
                            present: Object.hasOwn(o.queue || {}, k),
                            type: typeof o.queue?.[k],
                            value: o.queue?.[k],
                        },
                    ]),
                ),
                identity: o.identity,
                expectedPublication: expected.artifact,
                command: o.command,
                selection: o.selection,
                active: o.active,
                caret: o.caret,
            });
            let drained;
            const waitForDrained = () =>
                b.wait(async () => {
                    drained = await observe();
                    return Object.values(predicates(drained)).every(Boolean);
                });
            if (holdQuery) {
                // A real withheld response must exhaust the ordinary wait, not pass because
                // source/paint/caret happen to be current. Never release it on a timing sleep.
                let heldTimeout = false;
                try {
                    await waitForDrained();
                } catch (error) {
                    if (error.message !== 'Browser condition timed out') throw error;
                    heldTimeout = true;
                }
                check(
                    heldTimeout,
                    'Withheld configuration response must not satisfy drained readiness',
                );
                check(
                    Object.entries(predicates(drained))
                        .filter(([, ok]) => !ok)
                        .map(([name]) => name)
                        .join(',') === 'querying',
                    'Only the deliberately held query prevents readiness: ' +
                        JSON.stringify(report(drained)),
                );
                console.log(
                    JSON.stringify({
                        stage: 'held-query-rejected',
                        browser: b.version,
                        observation: report(drained),
                    }),
                );
                await b.evaluate("settingsControl.releases['composition-state']()");
            }
            try {
                await waitForDrained();
            } catch (error) {
                throw Error(error.message + ': ' + JSON.stringify(report(drained)));
            }
            const recovered = app.snapshot();
            check(
                recovered.source === expected.source &&
                    recovered.revision === expected.revision &&
                    recovered.cursor === expected.cursor &&
                    recovered.steps === expected.steps &&
                    recovered.highWater === expected.highWater,
                'Query completion changes no source, journal or command identity',
            );
            // Sensitivity controls use the same acceptance predicate, not a copied state
            // machine. Persistent wrong observations cannot become passes through waiting.
            check(
                !predicates({ ...drained, source: drained.source + 'X' }).source,
                'Wrong source still refuses readiness',
            );
            check(
                !predicates({ ...drained, model: drained.model + 'X' }).model,
                'Wrong CodeMirror document still refuses readiness',
            );
            check(
                !predicates({ ...drained, revision: String(BigInt(drained.revision) + 1n) })
                    .revision,
                'Wrong revision still refuses readiness',
            );
            for (const field of queueFields) {
                check(
                    !predicates({
                        ...drained,
                        queue: {
                            ...drained.queue,
                            [field]: field === 'pendingCommands' ? 1 : true,
                        },
                    })[field],
                    'Pending ' + field + ' still refuses readiness',
                );
                check(
                    !predicates({ ...drained, queue: { ...drained.queue, [field]: undefined } })[
                        field
                    ],
                    'Missing ' + field + ' cannot count as idle',
                );
            }
            console.log(
                JSON.stringify({
                    stage: stage + '-current-caret',
                    browser: b.version,
                    observation: report(drained),
                }),
            );
            const before = app.snapshot();
            await b.type('Q');
            await b.wait(() => app.snapshot().revision !== before.revision);
            await ready();
            const typed = app.snapshot();
            check(
                typed.projection.length === before.projection.length + 1 &&
                    typed.projection.replace('Q', '') === before.projection &&
                    typed.cursor === before.cursor + 1 &&
                    BigInt(typed.revision) === BigInt(before.revision) + 1n,
                'Usable native caret commits exactly one marker/history operation',
            );
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().source === before.source);
            await ready();
            check(
                app.snapshot().cursor === before.cursor &&
                    BigInt(app.snapshot().revision) === BigInt(typed.revision) + 1n,
                'Native marker Undo restores exact bytes with one history operation',
            );
            console.log(
                JSON.stringify({
                    stage,
                    browser: b.version,
                    currentNativeInput: true,
                    beforeRevision: before.revision,
                    typedRevision: typed.revision,
                    undoRevision: app.snapshot().revision,
                    cursor: app.snapshot().cursor,
                }),
            );
        };
        await ready();
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [
            path.resolve('examples/editor-hyphenation.litryn'),
        ]);
        await b.wait(() => app.snapshot().document === '2' && !app.snapshot().trusted);
        if (!app.snapshot().authorized) await click(hook('scripts.trust'));
        await b.wait(() => app.snapshot().authorized);
        await ready();
        check(
            app.snapshot().authorized &&
                app.snapshot().projection.includes('\\document(align: justify)'),
            'Explicitly trusted existing hyphenation fixture',
        );
        // Status diagnostics are sampled, not live flags; gate receipts and the actual
        // installer observer establish the boundary even before the next status refresh.
        // Unlike a held update GET, this gates the real newly constructed Wasm reader
        // while the production installer awaits it. Both release orders run through real
        // Undo, query, form submission and publication owners; no admission is modeled.
        for (const order of ['query-first', 'reader-first']) {
            const original = app.snapshot();
            await click('.cm-content');
            await caretToStoryEnd(b, original.projection);
            await b.type('R');
            await b.wait(() => app.snapshot().projection === atStoryEnd(original.projection, 'R'));
            await ready();
            await composition();
            await enabled();
            const edited = app.snapshot();
            // Not a wait for the current page: what the page shows, traced.
            await b.evaluate(`(()=>{
   const fetchOriginal=window.fetch,host=window.litrynEditorFrame,engineOriginal=host.createInspectionEngine;
   const frameWindow=document.querySelector(${jsHook('preview.frame')}).contentWindow,installer=frameWindow.litrynPreviewInstallation,stageOriginal=installer.stage;
   const c=window.readerOrder={events:[],releases:{},queryHeld:false,readerHeld:false};
   c.observe=(event,details={})=>{const d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent),p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;
    if(c.events.length>=80)throw Error('Reader-order trace exceeded its bounded event budget');c.events.push({event,...details,document:d.document,revision:d.revision,diagnosticQueue:d.queue,diagnosticPublication:d.timing.publication,reader:p.identity,active:p.isActive(),installWork:installer.observe(),value:document.querySelector('${input}').value,disabled:document.querySelector('${input}').disabled,shown:document.querySelector(${jsHook('composition.form')}).dataset.revision,feedback:document.querySelector(${jsHook('typography.setting-error')}).textContent});};
   window.fetch=async(...args)=>{const route=String(args[0]),body=args[1]?.body?JSON.parse(args[1].body):null;c.observe('request',{route,body});const r=await fetchOriginal(...args);
    if(route==='composition-state'&&!c.queryHeld){c.queryHeld=true;c.observe('query-held',{body});await new Promise(resolve=>c.releases.query=resolve);c.observe('query-released');}return r;};
   host.createInspectionEngine=async(...args)=>{const engine=await engineOriginal(...args);
    if(!c.readerHeld){c.readerHeld=true;c.observe('reader-created');await new Promise(resolve=>c.releases.reader=resolve);c.observe('reader-released');}return engine;};
   frameWindow.litrynPreviewInstallation={...installer,stage:async(...args)=>{c.observe('stage-start',{association:args[2]});try{const staged=await stageOriginal(...args);c.observe('stage-result',{association:args[2],cancelled:!staged});return staged;}catch(error){c.observe('stage-rejected',{error:String(error)});throw error;}}};
   c.choose=e=>c.observe('change',{trusted:e.isTrusted,chosen:e.target.value});
   document.querySelector('${input}').addEventListener('change',c.choose,true);
   c.restore=()=>{Object.values(c.releases).forEach(release=>release());window.fetch=fetchOriginal;host.createInspectionEngine=engineOriginal;frameWindow.litrynPreviewInstallation=installer;document.querySelector('${input}').removeEventListener('change',c.choose,true);};
  })()`);
            try {
                await click(hook('edit.undo'));
                await b.wait(() =>
                    b.evaluate('!!readerOrder.releases.reader&&!!readerOrder.releases.query'),
                );
                const undone = app.snapshot();
                const held = await b.evaluate(
                    `(()=>{readerOrder.observe('both-held');return readerOrder.events.at(-1);})()`,
                );
                check(
                    undone.source === original.source &&
                        undone.cursor === edited.cursor - 1 &&
                        BigInt(undone.revision) === BigInt(edited.revision) + 1n,
                    'Undo commits exactly once before reader/query gates',
                );
                console.log(
                    JSON.stringify({
                        stage: 'reader-query-held',
                        order,
                        held,
                        nativeRevision: undone.revision,
                    }),
                );
                check(
                    held.revision === undone.revision &&
                        held.diagnosticQueue.installing &&
                        held.installWork.staging === 1 &&
                        !held.active &&
                        held.shown === `${edited.document}:${edited.revision}` &&
                        held.value === '1' &&
                        !held.disabled,
                    'Acknowledged Undo awaits actual reader staging and source query: old paint inert, the fields in use on the last reading',
                );
                if (order === 'reader-first') {
                    await b.evaluate('readerOrder.releases.reader()');
                    await b.wait(() =>
                        b.evaluate(
                            `(()=>{const p=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).timing.publication;return p.revision===${JSON.stringify(undone.revision)}&&['current','failed'].includes(p.phase);})()`,
                        ),
                    );
                    check(
                        await b.evaluate(
                            `JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).timing.publication.phase==='current'`,
                        ),
                        'Released actual reader stages a current publication',
                    );
                    check(
                        await b.evaluate(
                            `document.querySelector(${jsHook('composition.form')}).dataset.revision===${JSON.stringify(`${edited.document}:${edited.revision}`)}&&JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).queue.querying`,
                        ),
                        'Reader completion does not fabricate configuration readiness',
                    );
                }
                await b.evaluate('readerOrder.releases.query()');
                await enabled();
                check(
                    await b.evaluate(`document.querySelector('${input}').value==='1'`),
                    'Current Undo query displays Auto',
                );
                // Not a wait for the current page: the held page is not yet current.
                if (order === 'query-first')
                    check(
                        !(await b.evaluate(
                            `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.isActive()`,
                        )),
                        'Current source query grants no stale visual authority',
                    );
                await chooseValue(b, input, '0');
                await b.wait(() => app.snapshot().projection.includes('hyphenate: false'));
                const changed = app.snapshot();
                check(
                    changed.cursor === undone.cursor + 1 &&
                        BigInt(changed.revision) === BigInt(undone.revision) + 1n,
                    'Source-current Off commits once independently of reader completion',
                );
                if (order === 'query-first') await b.evaluate('readerOrder.releases.reader()');
                await ready();
                await enabled();
                const trace = await b.evaluate('readerOrder.events');
                const commands = trace
                    .filter((e) => e.event === 'request' && e.route === 'command')
                    .map((e) => e.body);
                check(
                    commands.length === 2 &&
                        commands[0].kind === 'undo' &&
                        commands[0].revision === edited.revision &&
                        commands[1].kind === 'composition' &&
                        commands[1].revision === undone.revision &&
                        BigInt(commands[1].sequence) === BigInt(commands[0].sequence) + 1n &&
                        commands[1].field === 'hyphenate' &&
                        commands[1].value === 0,
                    'Real Undo and Auto Off dispatch exactly their intended identities',
                );
                check(
                    trace.some((e) => e.event === 'change' && e.chosen === '0' && !e.disabled),
                    'Auto Off is chosen on the enabled field',
                );
                if (order === 'query-first')
                    check(
                        trace.some(
                            (e) =>
                                e.event === 'stage-result' &&
                                e.association.revision === undone.revision &&
                                e.cancelled,
                        ),
                        'Superseded reader stage is cancelled, never adopted',
                    );
                await quiet('Current action and query finish without stale feedback');
                console.log(
                    JSON.stringify({
                        stage: 'undo-reader-order',
                        order,
                        browser: b.version,
                        undo: {
                            revision: undone.revision,
                            cursor: undone.cursor,
                            artifact: undone.artifact,
                        },
                        changed: { revision: changed.revision, cursor: changed.cursor },
                        trace,
                    }),
                );
            } catch (error) {
                console.error(
                    JSON.stringify({
                        stage: 'reader-order-failed',
                        order,
                        error: String(error),
                        native: app.snapshot(),
                        trace: await b.evaluate('readerOrder.events'),
                    }),
                );
                throw error;
            } finally {
                await b.evaluate('readerOrder.restore()');
            }
            await verifyInput(order);
            // Restore Auto through the same journal before the next independent schedule.
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().source === original.source);
            await ready();
        }
        // Types text at the story's end through the source pane, one edit.
        const typeAtEnd = async (text) => {
            const before = app.snapshot().projection;
            await click('.cm-content');
            await caretToStoryEnd(b, before);
            await b.type(text);
            await b.wait(() => app.snapshot().projection === atStoryEnd(before, text));
            await ready();
        };
        await typeAtEnd('Z');
        await b.evaluate(
            `(()=>{const original=window.fetch;window.settingsControl={holds:['undo'],requests:[],events:[],releases:{}};window.fetch=async(...args)=>{const c=settingsControl,route=String(args[0]);if(route==='command')c.requests.push(JSON.parse(args[1].body));const r=await original(...args);if(route==='command'&&c.loseComposition&&JSON.parse(args[1].body).kind==='composition'){c.loseComposition=false;throw Error('Controlled lost settings acknowledgement');}const boundary=route==='command'&&JSON.parse(args[1].body).kind==='undo'?'undo':route;if(boundary===c.holds[0]){c.holds.shift();await new Promise(resolve=>c.releases[boundary]=resolve);}return r;};document.querySelector('${input}').addEventListener('change',e=>{settingsControl.events.push({type:'change',trusted:e.isTrusted,value:e.target.value,disabled:e.target.disabled});},true);})()`,
        );
        // Undo's native commitment and browser acknowledgement are distinct boundaries.
        await composition();
        await enabled();
        const beforeUndo = app.snapshot();
        await click(hook('edit.undo'));
        await b.wait(() => b.evaluate('!!settingsControl.releases.undo'));
        const heldUndo = app.snapshot();
        // Not a wait for the current page: what the page shows, observed.
        const waiting = await b.evaluate(
            `(()=>{const d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return {revision:d.revision,queue:d.queue,source:[...document.querySelectorAll('.cm-line')].map(e=>e.textContent).join('\\n'),active:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.isActive()};})()`,
        );
        check(
            BigInt(heldUndo.revision) === BigInt(beforeUndo.revision) + 1n &&
                heldUndo.cursor === beforeUndo.cursor - 1 &&
                !heldUndo.projection.includes('Z\n}'),
            'Held Undo has committed exactly one native history operation',
        );
        check(
            waiting.revision === beforeUndo.revision &&
                waiting.queue.busy &&
                waiting.source === beforeUndo.projection &&
                !waiting.active,
            'Browser still awaits Undo acknowledgement with old paint inactive',
        );
        await chooseValue(b, input, '0');
        check(
            (await b.evaluate('settingsControl.events')).some(
                (e) => e.value === '0' && !e.disabled,
            ),
            'Off is chosen on an enabled field while Undo acknowledgement is held',
        );
        check(
            !(await b.evaluate('settingsControl.requests')).some((c) => c.kind === 'composition'),
            'A setting cannot dispatch before Undo acknowledgement',
        );
        await b.evaluate('settingsControl.releases.undo()');
        await b.wait(() => app.snapshot().projection.includes('hyphenate: false'));
        await ready();
        const followed = app.snapshot();
        const waited = (await b.evaluate('settingsControl.requests')).filter(
            (c) => c.kind === 'composition',
        );
        check(
            waited.length === 1 &&
                waited[0].revision === heldUndo.revision &&
                waited[0].field === 'hyphenate' &&
                waited[0].value === 0 &&
                followed.cursor === heldUndo.cursor + 1 &&
                BigInt(followed.revision) === BigInt(heldUndo.revision) + 1n &&
                !followed.projection.includes('Z\n}'),
            'The setting follows the acknowledged Undo: one step, at the revision Undo made',
        );
        await quiet('A setting that waited for Undo reports nothing');
        console.log(
            JSON.stringify({
                stage: 'undo-acknowledgement-held',
                browser: b.version,
                browserRevision: waiting.revision,
                nativeRevision: heldUndo.revision,
                settingRevision: waited[0].revision,
                cursor: followed.cursor,
            }),
        );
        // Restore Auto and the edit before the independent render hold.
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().source === heldUndo.source);
        await ready();
        await typeAtEnd('Z');
        // Undo while its publication and then the reading of its revision are held: the field
        // stays in use on the last reading.
        await composition();
        await enabled();
        await b.evaluate(
            "(()=>{settingsControl.holds=['render','composition-state'];settingsControl.releases={};settingsControl.requests=[];settingsControl.events=[];})()",
        );
        const beforeHeld = app.snapshot();
        await click(hook('edit.undo'));
        await b.wait(() => b.evaluate('!!settingsControl.releases.render'));
        check(
            app.snapshot().source !== beforeHeld.source &&
                app.snapshot().cursor === beforeHeld.cursor - 1,
            'Undo has committed before held render response',
        );
        await b.evaluate('settingsControl.releases.render()');
        await b.wait(() => b.evaluate("!!settingsControl.releases['composition-state']"));
        check(
            await b.evaluate(
                `(()=>{const e=document.querySelector('${input}');return !e.disabled&&e.value==='1'})()`,
            ),
            'While its revision is read the field keeps the last reading, in use',
        );
        // The held reading is the one thing that keeps the page from being ready; verifyInput
        // releases it.
        await verifyInput('reading-held', true);
        await composition();
        await enabled();
        check(
            await b.evaluate(`document.querySelector('${input}').value==='1'`),
            'The reading of the current revision shows Auto',
        );
        // A choice made while the revision is read stands as given, and is written once that
        // reading has come, once, at the revision it read.
        await typeAtEnd('Z');
        await composition();
        await enabled();
        await b.evaluate(
            "Object.assign(settingsControl,{holds:['composition-state'],releases:{},requests:[]})",
        );
        await click(hook('edit.undo'));
        await b.wait(() => b.evaluate("!!settingsControl.releases['composition-state']"));
        const unread = app.snapshot();
        await chooseValue(b, input, '0');
        check(
            await b.evaluate(
                `(()=>{const c=settingsControl,e=document.querySelector('${input}');c.values=[e.value];c.watch=new MutationObserver(()=>c.values.push(e.value));c.watch.observe(e,{childList:true,characterData:true,subtree:true,attributes:true});return e.value==='0'&&!c.requests.some((r)=>r.kind==='composition')})()`,
            ),
            'A choice made while the revision is read waits for that reading',
        );
        await b.evaluate("settingsControl.releases['composition-state']()");
        await b.wait(() => app.snapshot().projection.includes('hyphenate: false'));
        await ready();
        await enabled();
        const chosen = await b.evaluate(
            "(()=>{const c=settingsControl;c.watch.disconnect();return {values:[...new Set(c.values)],requests:c.requests.filter((r)=>r.kind==='composition')};})()",
        );
        check(
            chosen.requests.length === 1 &&
                chosen.requests[0].revision === unread.revision &&
                app.snapshot().cursor === unread.cursor + 1,
            'It is written once, at the revision read: ' + JSON.stringify(chosen),
        );
        check(
            chosen.values.join() === '0',
            'It stands as given until then: ' + JSON.stringify(chosen.values),
        );
        await quiet('A choice that waited for its reading reports nothing');
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().source === unread.source);
        await ready();
        await enabled();
        // A starting set is one record and one history step.
        const beforePreset = app.snapshot();
        await click(hook('composition.starting-sets'));
        await click(hook('typography.preset-none'));
        await b.wait(() => app.snapshot().revision !== beforePreset.revision);
        await ready();
        await enabled();
        const presetCommands = await b.evaluate(
            "settingsControl.requests.filter(c=>c.kind==='composition-record')",
        );
        check(
            presetCommands.length === 1 && presetCommands[0].fields.length === 0,
            'One reset dispatches exactly one starting-set command',
        );
        check(
            app.snapshot().cursor === beforePreset.cursor + 1 &&
                BigInt(app.snapshot().revision) === BigInt(beforePreset.revision) + 1n,
            'A reset is exactly one native history transaction',
        );
        await quiet('A reset that commits reports nothing');
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().source === beforePreset.source);
        await ready();
        await enabled();
        // Lose a setting's native response: transport replays the identical identity and
        // payload, and the setting is one history step.
        const before = app.snapshot();
        await b.evaluate(
            '(()=>{settingsControl.requests=[];settingsControl.loseComposition=true;})()',
        );
        await chooseValue(b, input, '0');
        try {
            await b.wait(() => app.snapshot().projection.includes('hyphenate: false'));
        } catch (error) {
            console.error(JSON.stringify({ stage: 'lost', feedback: await settingFeedback(b) }));
            throw error;
        }
        await ready();
        await enabled();
        const commands = await b.evaluate(
            "settingsControl.requests.filter(c=>c.kind==='composition')",
        );
        check(
            commands.length === 2 && JSON.stringify(commands[0]) === JSON.stringify(commands[1]),
            'Lost settings response replays the identical command',
        );
        check(
            app.snapshot().cursor === before.cursor + 1 &&
                BigInt(app.snapshot().revision) === BigInt(before.revision) + 1n,
            'Settings commits once after the replay',
        );
        await quiet('A replayed setting reports nothing');
        // Undo acknowledges source while replacement publication is held. A fresh settings
        // query is source-owned and can finish before paint adoption; stale paint is inert.
        await b.evaluate("(()=>{settingsControl.holds=['update'];settingsControl.releases={};})()");
        // update.bin has an artifact URL, so hold it independently of POST route names.
        await b.evaluate(
            `(()=>{const original=window.fetch;window.fetch=async(...args)=>{const r=await original(...args);if(settingsControl.holds[0]==='update'&&String(args[0]).endsWith('/update.bin')){settingsControl.holds.shift();await new Promise(resolve=>settingsControl.releases.update=resolve);}return r;};})()`,
        );
        await click(hook('edit.undo'));
        await b.wait(() => b.evaluate('!!settingsControl.releases.update'));
        await enabled();
        await b.wait(() => b.evaluate(`document.querySelector('${input}').value==='1'`));
        // Not a wait for the current page: the held page is not yet current.
        check(
            !(await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.isActive()`,
            )),
            'Undo retires old paint before replacement adoption',
        );
        const undone = app.snapshot();
        await chooseValue(b, input, '0');
        await b.wait(() => app.snapshot().projection.includes('hyphenate: false'));
        await b.evaluate('settingsControl.releases.update()');
        await ready();
        await enabled();
        check(
            app.snapshot().cursor === undone.cursor + 1,
            'Current source settings accept without obsolete visual authority',
        );
        check(
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.identity.revision===${JSON.stringify(app.snapshot().revision)}`,
            ),
            'Cancelled Undo publication cannot revive old authority',
        );
        // Choosing the value the field already holds is no change: nothing is sent or written.
        const unchanged = app.snapshot();
        await commitChoice(b, input);
        await ready();
        check(
            app.snapshot().source === unchanged.source &&
                app.snapshot().revision === unchanged.revision &&
                app.snapshot().cursor === unchanged.cursor &&
                app.snapshot().highWater === unchanged.highWater,
            'Choosing the current setting changes nothing',
        );
        // Verify actual native interaction after the held/cancelled publications drain.
        await verifyInput('cancelled-transfer-drained');
        // Replacing the document leaves no result of the one before.
        await click(hook('file.new'));
        // The dialog opens once its starter list has loaded.
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
        await click(hook('new.create'));
        await b.wait(() => app.snapshot().document !== unchanged.document);
        await ready();
        await composition();
        await quiet('A new document has no previous section result');
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                readerQueryReleaseOrders: true,
                markerAndExactUndo: true,
                undoAcknowledgementHeld: true,
                settingFollowsUndo: true,
                currentNativeCaret: true,
                drainedQueue: true,
                readingHeldKeepsFields: true,
                choiceWaitsForReading: true,
                startingSetOneStep: true,
                identicalReplay: true,
                undoBeforeAdoption: true,
                obsoletePublicationRetired: true,
                unchangedSettingNoop: true,
                osIme: 'UNRUN',
            }),
        );
    });
} finally {
    await app.close();
}
