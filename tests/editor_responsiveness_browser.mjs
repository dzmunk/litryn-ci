// Opt-in measurement, not a timing acceptance threshold. Existing real launchers,
// corpus, drivers and journal. Optional serialization records use the private host observer.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { createNativePublishing, nextCommand } from '../apps/publishing/native.mjs';
import { decodeProject, writeProjectEntries, encodeProject } from '../apps/editor/host/project.mjs';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    chooseValue,
    closeEditStyle,
    closeSourcePane,
    examplesShown,
    openAdvanced,
    openEditStyle,
    openSourcePane,
    pause,
    selectObject,
    setStyleField,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { documentSource, fixtures, joinedParagraph, paragraph } from './editor_prose_fixtures.mjs';
import {
    serializationPrefix,
    serializationRecord,
    currentSerialization,
} from './editor_serialization_observation.mjs';
import { installAdoptionObservation, currentAdoption } from './editor_adoption_observation.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import {
    endpoints,
    observe,
    validateSamples,
    nativeReflow,
    armUsableFrame,
    visualPartition,
    validateFrameEndpoints,
    visualSummary,
} from './editor_responsiveness_observation.mjs';
import { fieldControl, hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [
    route,
    assets,
    worker,
    inspection,
    browser,
    caseName,
    count,
    output,
    detail = 'instrumented',
    parity = '',
    order = 'source-first',
    coldRequirement = '',
    extraList = '',
    // Untimed samples before the measured ones: each runs and is checked as a measured one, and
    // writes nothing.
    warmupCount = '0',
] = process.argv.slice(2);
assert(['native', 'wasm'].includes(route));
assert(['', 'parity'].includes(parity));
assert(
    [
        'instrumented',
        'low',
        'serialization',
        'serialization-off',
        'serialization-parent',
        'adoption',
        'adoption-off',
        'frame-endpoints',
    ].includes(detail),
);
// Frozen visual-first endpoints (EDITOR_PERFORMANCE.md#visual-first-endpoint-definitions).
const frameEndpoints = detail === 'frame-endpoints';
const extras = extraList ? extraList.split(',') : [];
assert(extras.every((x) => ['live-burst', 'rapid-undo'].includes(x)));
assert(frameEndpoints || !extras.length, 'Explicit extras belong to frame endpoints');
const adoption = detail === 'adoption',
    adoptionMode = detail.startsWith('adoption');
const breakdown = detail.startsWith('serialization'),
    enabled = detail === 'serialization';
const gradientDigest = '27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019';
const gradientPath = `images/${gradientDigest}.png`;
const nativeRecords = [];
let pendingRecord = '';
const stderr = process.stderr.write;
if (breakdown && route === 'native') {
    if (enabled) process.env.LITRYN_SERIALIZATION_PROFILE = '1';
    else delete process.env.LITRYN_SERIALIZATION_PROFILE;
    process.stderr.write = function (chunk, ...args) {
        pendingRecord += chunk.toString();
        while (pendingRecord.includes('\n')) {
            const at = pendingRecord.indexOf('\n'),
                line = pendingRecord.slice(0, at);
            pendingRecord = pendingRecord.slice(at + 1);
            if (line.startsWith(serializationPrefix)) {
                assert(nativeRecords.length < 256);
                nativeRecords.push(serializationRecord(line));
            }
        }
        assert(pendingRecord.length < 4096);
        return stderr.call(this, chunk, ...args);
    };
}
const editorial = caseName === 'field-notes',
    simpleLive = caseName === 'single-frame',
    mixedTypography = caseName === 'paragraph-typography',
    frozenFlow = ['uniform-report', 'long-paragraph'].includes(caseName),
    // One story of N numbered corpus paragraphs, edited at its middle one: on A4, 872 is 57 pages
    // and 1545 is 100, the document sizes the browser's per-page costs are measured at.
    // `headed-prose-N` puts a level-2 heading before every tenth paragraph, styled by a `for:
    // \heading` style and a `for: \heading(level: 2)` one, so each heading resolves its
    // composition through two matched styles. The level-2 style repeats the centring: the
    // document is the same whether the styles compose or only the nearer applies, so an A/B
    // across that change compares equal pages. `joined-prose-N` is in EB Garamond, in words whose
    // letters it joins: 1337 is 103 pages.
    numberedCase = /^(numbered|headed|joined)-prose-([0-9]{1,4})$/.exec(caseName),
    numberedCount = Number(numberedCase?.[2] ?? 0),
    headed = numberedCase?.[1] === 'headed',
    joined = numberedCase?.[1] === 'joined',
    numbered = numberedCount > 0;
const numberedAt = `Paragraph ${Math.floor(numberedCount / 2)}. `;
const live = editorial || simpleLive || mixedTypography || frozenFlow || numbered;
assert(['source-first', 'visual-first', 'visual-only', 'layout-controls'].includes(order));
const warmups = Number(warmupCount);
assert(Number.isSafeInteger(warmups) && warmups >= 0);
const samples = Number(count),
    editorialSource = editorial
        ? await fs.readFile('examples/field-notes.litryn', 'utf8')
        : simpleLive
          ? (await fs.readFile('examples/publishing-blank.litryn', 'utf8')).replace(
                String.raw`\blankline`,
                'A short live paragraph in one native frame.',
            )
          : mixedTypography
            ? await fs.readFile('examples/paragraph-typography.litryn', 'utf8')
            : frozenFlow
              ? await fs.readFile(`tests/fixtures/flow/${caseName}.litryn`, 'utf8')
              : numbered
                ? (headed
                      ? '\\style(for: \\heading, align: center)\n' +
                        '\\style(for: \\heading(level: 2), align: center, hyphenate: false)\n'
                      : '') +
                  documentSource(
                      Array.from(
                          { length: numberedCount },
                          (_, i) =>
                              (headed && i % 10 === 0
                                  ? `\\heading(level: 2){Section ${i / 10}}\n\n`
                                  : '') + `Paragraph ${i}. ${joined ? joinedParagraph : paragraph}`,
                      ).join('\n\n'),
                      joined ? { family: 'EB Garamond' } : {},
                  )
                : null;
const row = live
    ? {
          name: caseName,
          source: editorialSource,
          bytes: Buffer.byteLength(editorialSource),
          paragraphs: editorial
              ? 16
              : mixedTypography
                ? 6
                : caseName === 'uniform-report'
                  ? 86
                  : numbered
                    ? numberedCount
                    : 1,
          sha256: createHash('sha256').update(editorialSource).digest('hex'),
      }
    : fixtures().find((r) => r.name === caseName);
assert(
    row &&
        (live ||
            ['varied-prose-1', 'varied-prose-100', 'repeated-words-512-auto'].includes(caseName)),
);
assert(Number.isInteger(samples) && samples > 0 && samples <= (live ? 25 : 10));
if (live)
    assert(
        ['instrumented', 'frame-endpoints'].includes(detail),
        'Live acceptance retains explicit source/engine observations',
    );
const positions = editorial
    ? new Map([
          [0, 'The river begins here'],
          [8, 'We stop where the bank'],
          [15, 'This journal is an invitation'],
      ])
    : simpleLive
      ? new Map([[0, 'A short live paragraph']])
      : mixedTypography
        ? new Map([
              [0, 'One story, different typography'],
              [1, 'Typography begins with words'],
              [3, 'A caption has its own'],
          ])
        : frozenFlow
          ? new Map([[0, 'Continuation places complete lines']])
          : numbered
            ? new Map([[0, numberedAt]])
            : null;
const offsetFor = (paragraph) =>
    live
        ? row.source.indexOf(positions.get(paragraph))
        : row.source
              .split('\n\n')
              .slice(0, paragraph + 1)
              .join('\n\n').length + 2;

const coldOptions =
    editorial && process.env.LITRYN_MEASURE_COLD_PROJECT
        ? {
              worker: process.env.LITRYN_MEASURE_COLD_WORKER,
              assets: process.env.LITRYN_MEASURE_COLD_ASSETS,
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          }
        : null;
assert(
    order !== 'layout-controls' || editorial,
    'Layout controls require complete four-page fixture',
);
assert(['', 'cold-required'].includes(coldRequirement));
if (coldRequirement) assert(coldOptions, 'Explicit cold reference inputs required');
const coldProject = coldOptions
    ? await decodeProject(await fs.readFile(process.env.LITRYN_MEASURE_COLD_PROJECT))
    : null;
if (coldProject)
    assert.equal(
        coldProject.entries.get('source.litryn').toString(),
        row.source,
        'cold reference resolves the exact fixture',
    );
const log = await fs.open(output, 'wx');
const write = (value) => log.write(JSON.stringify(value) + '\n');
const scratch = temporaryDirectory('litryn-responsiveness-');
let app,
    stage = 'launch',
    lastObservation;
const stateFields = (s) => ({
    document: s.document,
    revision: s.revision,
    sequence: s.highWater,
    cursor: s.cursor,
    steps: s.steps,
    artifact: s.artifact && {
        publication: s.artifact.publication,
        generation: s.artifact.generation,
    },
    preview: s.preview,
    compositionView: s.compositionView,
});
try {
    await write({
        kind: 'identity',
        route,
        detail,
        case: caseName,
        samples,
        order,
        liveTargets: editorial
            ? {
                  samplesPerSession: 25,
                  sessionsPerRoute: 2,
                  medianMs: 100,
                  p95Ms: 200,
                  burstEvents: 80,
                  cadenceMs: 125,
                  drainMs: 1000,
              }
            : null,
        sourceSha256: row.sha256,
        bytes: row.bytes,
        paragraphs: row.paragraphs,
        commit: execFileSync('git', ['rev-parse', 'HEAD'], { encoding: 'utf8' }).trim(),
        dirty: execFileSync('git', ['status', '--porcelain'], { encoding: 'utf8' }),
        testHashes: Object.fromEntries(
            await Promise.all(
                ['editor_responsiveness_browser.mjs', 'editor_responsiveness_observation.mjs'].map(
                    async (name) => [
                        name,
                        createHash('sha256')
                            .update(await fs.readFile(new URL(name, import.meta.url)))
                            .digest('hex'),
                    ],
                ),
            ),
        ),
        manifest: JSON.parse(await fs.readFile(path.join(assets, 'manifest.json'), 'utf8')),
        command: process.argv,
        pollMs: 25,
        clock: 'top-window-performance',
        extras,
        frameEndpoints: frameEndpoints
            ? 'first animation frame with exact usable caret; partition from command/render requests and top-window installation boundaries'
            : null,
        nativeCommitEndpoint: 'not observed separately',
        coldReference: coldOptions && {
            worker: coldOptions.worker,
            manifest: JSON.parse(
                await fs.readFile(path.join(coldOptions.assets, 'manifest.json'), 'utf8'),
            ),
        },
        // Reflow is observed where it is checked: the editorial samples (unrelated stories keep
        // their text and cells) and the layout controls.
        reflowScope:
            'editorial samples and layout controls: warm pre/post editable-cell geometry and relative line order; zero-cell stories and nontext paint need independent canonical facts',
        cpuUsMeaning:
            route === 'native'
                ? 'process CPU microseconds'
                : 'Emscripten monotonic elapsed microseconds, not CPU',
        memory: 'caller-accounted native live/peak and inspection heap separately; process/JS/editor-Wasm heap unavailable',
    });
    app =
        route === 'wasm'
            ? await launchBrowserEditor(assets)
            : await launchEditor({
                  worker,
                  editorAssets: assets,
                  inspectionAssets: inspection,
                  family: 'Tinos',
                  fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                      path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
                  ),
              });
    await withEditorBrowser(browser, async (b) => {
        let metricsEnabled = false;
        // The browser engine answers state after the request ahead of it: opening a 100-page
        // story in Firefox's Wasm engine outlasts one script evaluation's deadline, so the page
        // gives up on a wait after ten seconds and asks again.
        // Each sample's time in the journey's own reads and checks around its keystroke, by kind
        // (ms): what a lane spends besides typing.
        let checks = {};
        const timed =
            (name, f) =>
            async (...args) => {
                const t0 = performance.now();
                try {
                    return await f(...args);
                } finally {
                    checks[name] = (checks[name] ?? 0) + performance.now() - t0;
                }
            };
        // The whole state, or with `light` only its identities, cursor and preview: on the browser
        // engine's route the state crosses the driver, and its source and projection are over a
        // megabyte on a 100-page story.
        const readState = async (light) => {
            if (route === 'native') return app.snapshot();
            const pick = light
                ? '.then((s)=>({document:s.document,revision:s.revision,cursor:s.cursor,preview:s.preview,artifact:s.artifact&&{publication:s.artifact.publication,generation:s.artifact.generation}}))'
                : '';
            for (const end = performance.now() + 600000; ; ) {
                const s = await b.evaluate(
                    `(async()=>await Promise.race([fetch("state").then((r)=>r.json())${pick},new Promise((r)=>setTimeout(()=>r(null),10000))]))()`,
                );
                if (s) return s;
                if (performance.now() > end) throw Error('Browser engine state unavailable');
            }
        };
        const state = timed('state', () => readState(false)),
            lightState = timed('lightState', () => readState(true));
        // Observing and the reflow check read the frame's whole packet: on a 100-page story in
        // Firefox's Wasm route that outlasts one evaluation's usual deadline.
        // What the page shows now, its document compared there with `source`, the source the
        // driver expects (sent to the page only when it changes, and again after a reload).
        let expectedInPage;
        const observation = timed('observation', async (source = null) => {
            if (source !== expectedInPage) {
                await b.evaluate(
                    `(()=>{window.litrynExpectedSource=${JSON.stringify(source)};})()`,
                    120000,
                );
                expectedInPage = source;
            }
            const o = await b.evaluate(`(${observe.toString()})()`, 120000);
            // A page that lost it (reloaded) is sent it at the next poll.
            if (source !== null && o.model === null) expectedInPage = undefined;
            // Which source `model` answers for, kept out of the records written.
            return (lastObservation = Object.defineProperty(o, 'expectedSource', {
                value: source,
            }));
        });
        const point = async (selector) => {
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.disabled&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            return b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect(),scroller=e.closest('.cm-scroller'),gutter=scroller?.querySelector('.cm-gutters')?.getBoundingClientRect(),box=scroller?.getBoundingClientRect(),clip=box?{left:Math.max(box.left,gutter?.right??box.left),top:box.top,right:box.right,bottom:box.bottom}:{left:0,top:0,right:innerWidth,bottom:innerHeight};const x=Math.max(0,r.left,clip.left)+Math.min(40,(Math.min(innerWidth,r.right,clip.right)-Math.max(0,r.left,clip.left))/2),y=Math.max(0,r.top,clip.top)+Math.min(15,(Math.min(innerHeight,r.bottom,clip.bottom)-Math.max(0,r.top,clip.top))/2);if(!e.contains(document.elementFromPoint(x,y)))throw Error('Covered measurement control '+${JSON.stringify(selector)}+' '+JSON.stringify({rect:r.toJSON(),x,y,hit:document.elementFromPoint(x,y)?.outerHTML.slice(0,300)}));return{x,y};})()`,
            );
        };
        const click = async (selector) => {
            await b.reveal(selector);
            const p = await point(selector);
            await b.click(p.x, p.y);
        };
        // Exact frame/image records use the explicit Advanced publication route.
        const openProperties = async () => {
            if (!(await b.evaluate(`document.querySelector(${jsHook('properties.panel')}).hidden`)))
                await click(hook('properties.toggle'));
            await click(hook('properties.toggle'));
            await openAdvanced(b);
        };
        // The whole state and the frame's observation are read only once the preview is current.
        const ready = timed('ready', async () => {
            await b.wait(async () => {
                if ((await lightState()).preview !== 'current') return false;
                const s = await state();
                return (
                    s.preview === 'current' &&
                    endpoints(await observation(s.projection), {
                        ...stateFields(s),
                        source: s.projection,
                    }).publication
                );
            });
        });
        if (breakdown && route === 'wasm') {
            // Observe startup too, including the real fresh-tab navigation, without
            // modifying the production receiver or storing observations in the app.
            const capture = `()=>{
        const original=console.info; window.serializationRecords=[];
        console.info=(...args)=>{const line=args[0];
          if(typeof line==='string'&&line.startsWith('LITRYN_SERIALIZATION ')){
            if(window.serializationRecords.length>=256)throw Error('Serialization observation bound');
            window.serializationRecords.push(line);
          }else original(...args);
        };
      }`;
            if (b.firefox)
                await b.call('script.addPreloadScript', { functionDeclaration: capture });
            else
                await b.call('Page.addScriptToEvaluateOnNewDocument', { source: `(${capture})()` });
        }
        await b.viewport(1440, 1000);
        const navigationStart = performance.now();
        await b.navigate(app.url + (enabled && route === 'wasm' ? '#serialization-profile=1' : ''));
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await openSourcePane(b);
        await ready();
        await write({
            kind: 'cold-start',
            nodeAutomationMs: performance.now() - navigationStart,
            browser: b.version,
            visibility: b.firefox ? 'real nested Xwayland' : 'headless',
            viewport: await b.evaluate(
                '({width:innerWidth,height:innerHeight,dpr:devicePixelRatio,visibility:document.visibilityState,timeOrigin:performance.timeOrigin})',
            ),
        });
        await b.evaluate('window.confirm=()=>true');
        if (breakdown && route === 'wasm')
            assert(await b.evaluate('Array.isArray(window.serializationRecords)'));
        const serializationRecords = async () =>
            route === 'native'
                ? nativeRecords
                : (await b.evaluate('window.serializationRecords')).map(serializationRecord);

        const file = path.join(scratch, row.name + '.litryn');
        await fs.writeFile(file, row.source);
        const openStart = performance.now();
        if (editorial) {
            await click(hook('file.examples'));
            await examplesShown(b);
            const selector = await b.evaluate(
                `(()=>{const rows=[...document.querySelectorAll(${jsHook('examples.list', ' article')})],i=rows.findIndex(r=>r.querySelector('button')?.textContent==='Field Notes — four pages');if(i<0)throw Error('Missing exact gallery fixture');return ${jsHook('examples.list', ' article:nth-child(')}+(i+1)+') button';})()`,
            );
            await click(selector);
            await b.wait(async () => {
                const s = await state();
                return s.projection === row.source && s.trusted;
            });
            await ready();
        } else {
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => {
                const s = await state();
                return s.projection === row.source;
            });
            // A document with nothing to execute composes without an authorization grant.
            if (!(await state()).authorized) {
                await click(hook('scripts.trust'));
                await b.wait(async () => (await state()).authorized);
            }
            await ready();
        }
        const initial = await state();
        assert.equal(initial.source, Buffer.from(row.source).toString('base64'));
        assert(initial.authorized && initial.compositionView === 'Publication');
        await write({
            kind: 'cold-document',
            nodeAutomationMs: performance.now() - openStart,
            state: stateFields(initial),
            usage: initial.usage,
            liveBytes: initial.liveBytes,
            peakBytes: initial.peakBytes,
            effective: await b.evaluate(
                `(()=>{const d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return {fonts:d.fonts,policies:d.policies,protocols:d.protocols,worker:d.worker};})()`,
            ),
        });

        if (adoption) await b.evaluate(`(${installAdoptionObservation.toString()})()`);

        // The page's own record of each answer it read (`litrynExchangeObservations`, scalars only),
        // a command's carried render among them, kept while armed; other POSTs are timed here, and
        // the writer and page identity taken from the first command.
        await b.evaluate(
            `(()=>{const original=window.fetch.bind(window);let requests=[],armed=false;window.measurement={events:[],get requests(){return requests;},set requests(v){requests=v;if(armed)window.litrynExchangeObservations=v;},get armed(){return armed;},set armed(v){armed=v;window.litrynExchangeObservations=v?requests:undefined;if(!v&&requests.overflow)throw Error("Exchange observation bound");}};window.fetch=async(...args)=>{const m=window.measurement,route=String(args[0]),body=args[1]?.body&&['command','render'].includes(route)?JSON.parse(args[1].body):null,start=performance.now();if(body?.writer&&body?.page)m.owner={writer:body.writer,page:body.page};const r=await original(...args);if(!body&&m.armed&&m.secondary&&args[1]?.method==='POST'){if(m.secondary.length<256)m.secondary.push({route,start,end:performance.now(),status:r.status});else m.secondaryDropped=(m.secondaryDropped||0)+1;}return r;};const record=e=>{const m=window.measurement;if(m.armed){if(m.events.length>=(m.maximum||128)*2){m.droppedEvents=(m.droppedEvents||0)+1;return;}const row={type:e.type,trusted:e.isTrusted,at:performance.now(),inputType:e.inputType,data:e.data,key:e.key,target:e.target?.getAttribute?.('aria-label')||e.target?.id,notice:document.querySelector(${jsHook('status.notice')})?.textContent};m.events.push(row);queueMicrotask(()=>row.prevented=e.defaultPrevented);}};for(const d of [document,document.querySelector(${jsHook('preview.frame')}).contentDocument])for(const event of ['beforeinput','input','keydown','paste','focusin','focusout','pointerdown','pointermove','pointerup'])d.addEventListener(event,record,true);})()`,
        );

        const position = timed('position', async (paragraph, native) => {
            await openSourcePane(b);
            await click('.cm-content');
            if (live) {
                assert(positions.has(paragraph));
                await b.key('Home', ['Control']);
                await b.key('f', ['Control']);
                await b.key('a', ['Control']);
                await b.type(positions.get(paragraph));
                await b.key('Enter');
                await b.key('Escape');
                await b.key('ArrowLeft');
                assert.deepEqual(
                    await b.evaluate(
                        `(()=>{const s=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return[s.from,s.to];})()`,
                    ),
                    [offsetFor(paragraph), offsetFor(paragraph)],
                    'real Find sets exact source position',
                );
            } else {
                await b.key('Home', ['Control']);
                // Existing source-reveal route: semantic expected offset is only an oracle. Down to
                // the paragraph's own line, counted in the fixture's source (its head included).
                const line = row.source.slice(0, offsetFor(paragraph)).split('\n').length - 1;
                for (let i = 0; i < line; i++) await b.key('ArrowDown');
                await b.key('Home');
                assert.deepEqual(
                    await b.evaluate(
                        `(()=>{const s=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return[s.from,s.to];})()`,
                    ),
                    [offsetFor(paragraph), offsetFor(paragraph)],
                    'arrow keys reach the exact source position',
                );
            }
            if (native) {
                await click(hook('selection.reveal-document'));
                // The reveal has landed when the page holds the keyboard with its caret: a caret
                // alone may be the one an Undo left there while the keyboard stayed in Source.
                await b.wait(async () => {
                    if ((await lightState()).preview !== 'current') return false;
                    if (
                        !(await b.evaluate(
                            `(()=>{const f=document.querySelector(${jsHook('preview.frame')});return document.activeElement===f&&f.contentDocument.activeElement?.getAttribute('aria-label')==='Committed native text input';})()`,
                        ))
                    )
                        return false;
                    const s = await state();
                    return endpoints(await observation(s.projection), {
                        ...stateFields(s),
                        source: s.projection,
                    }).usable;
                });
            }
        });
        const undoTo = async (before, maximum = 16) => {
            let s = await state();
            for (let i = 0; s.cursor > before.cursor && i < maximum; i++) {
                await click(hook('edit.undo'));
                await b.wait(async () => (await lightState()).cursor === s.cursor - 1);
                await ready();
                s = await state();
            }
            assert.equal(s.cursor, before.cursor);
            assert.equal(s.source, before.source);
        };
        const marker = timed('marker', async () => {
            const before = await state();
            // Source measurements explicitly reveal before this point; visual edits
            // must already have a current caret. Never replace it with guessed geometry.
            // The caret steps away and back first, so Q is an Undo step of its own rather than
            // continuing the word the measured edit typed (EDITOR_APP "Typing and Undo").
            await b.key('ArrowLeft');
            await b.key('ArrowRight');
            await b.type('Q');
            await b.wait(async () => (await lightState()).revision !== before.revision);
            await ready();
            const after = await state();
            assert.equal(after.cursor, before.cursor + 1);
            assert.equal(after.projection.length, before.projection.length + 1);
            assert.equal(after.projection.replace('Q', ''), before.projection);
            await undoTo(before);
        });
        const reflow = timed('reflow', () =>
            b.evaluate(
                `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,snapshot=await ${snapshotExpression('w')};return await (${nativeReflow.toString()})(snapshot,w.litrynFlatPacket(snapshot.native));})()`,
                120000,
            ),
        );
        const coldParity = async (after) => {
            if (!coldOptions) return null;
            const current = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),r=await fetch('layout-facts',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({...measurement.owner,document:s.document,revision:s.revision,publication:s.artifact.publication})});if(!r.ok)throw Error('Current facts query');const q=await r.json(),t=await(await fetch('state')).json();if(q.status||q.factsPublication!==s.artifact.publication||q.document!==s.document||q.revision!==s.revision||t.source!==s.source||t.steps!==s.steps||t.highWater!==s.highWater)throw Error('Current facts association');return q.facts;})()`,
            );
            const dependencies = Object.fromEntries(
                ['fonts', 'licenses'].map((kind) => [
                    kind,
                    coldProject.manifest[kind].map((r) => coldProject.entries.get(r.path)),
                ]),
            );
            // The files the images name travel with their paths; a replaced image names the path
            // the editor gave its new bytes.
            const assets = coldProject.assets.map(({ path: p, bytes }) => ({ path: p, bytes }));
            if (after.projection.includes(`"${gradientPath}"`))
                assets.push({
                    path: gradientPath,
                    bytes: await fs.readFile('examples/resources/gradient.png'),
                });
            const project = await writeProjectEntries({
                source: Buffer.from(after.source, 'base64'),
                profile: coldProject.entries.get('profile.json'),
                ...dependencies,
                assets,
            });
            const engine = await createNativePublishing(coldOptions);
            try {
                let s = await engine.snapshot();
                s = await engine.openProject(nextCommand(s), await encodeProject(project));
                assert(!s.trusted);
                s = await engine.mutate(nextCommand(s), { kind: 'trust' });
                s = await engine.compose({ document: s.document, revision: s.revision });
                assert.equal(s.layout.state, 'current');
                const cold = await engine.facts(
                    { document: s.document, revision: s.revision },
                    s.layout.publication.publication,
                );
                assert.deepEqual(
                    cold.bytes,
                    Buffer.from(current, 'base64'),
                    'incremental settled complete canonical facts equal fresh independent owner',
                );
                return {
                    bytes: cold.bytes.length,
                    sha256: createHash('sha256').update(cold.bytes).digest('hex'),
                    coldHistory: s.history,
                };
            } finally {
                engine.close();
            }
        };
        let profiling = false,
            warming = false;
        const visualSamples = [];
        const run = async (operation, sample, paragraph = Math.floor(row.paragraphs / 2)) => {
            stage = `${operation}:${sample}`;
            checks = {};
            const sourceMode = operation === 'source' || operation === 'mixed-source';
            await position(paragraph, !sourceMode);
            const before = await state(),
                beforeReflow = editorial ? await reflow() : null,
                beforeObservation = await observation(),
                liveBurst = operation === 'live-burst';
            // Opt-in placement-changing visual edit: Enter at the paragraph start
            // inserts a persistent blank paragraph, moving every later line.
            const split =
                process.env.LITRYN_MEASURE_VISUAL_EDIT === 'split' && operation === 'visual';
            let text = operation === 'burst' ? 'xyzabcde' : split ? '\\blankline\n\n' : 'Z';
            if (liveBurst) {
                text = '';
                for (let i = 0; i < 80; i++)
                    text = i === 20 ? text.slice(0, -1) : text + (i === 40 ? 'river' : 'x');
            }
            const offset = offsetFor(paragraph);
            const expectedSource = row.source.slice(0, offset) + text + row.source.slice(offset);
            const recordStart = enabled ? (await serializationRecords()).length : 0;
            if (adoption) await b.evaluate('adoptionObservation.reset()');
            // Opt-in Chrome main-thread counters from before input to after the usable caret:
            // LITRYN_MEASURE_BROWSER_METRICS=1. Cumulative, so the difference is this sample's.
            const browserMetrics =
                !!process.env.LITRYN_MEASURE_BROWSER_METRICS && !b.firefox && !liveBurst;
            const metrics = async () => {
                if (!metricsEnabled) {
                    await b.call('Performance.enable');
                    metricsEnabled = true;
                }
                return Object.fromEntries(
                    (await b.call('Performance.getMetrics')).metrics.map((m) => [m.name, m.value]),
                );
            };
            const metricsBefore = browserMetrics ? await metrics() : null;
            // Opt-in Chrome CPU profile and trace of one visual keystroke through its usable
            // caret, begun before its start: LITRYN_MEASURE_CPU_PROFILE and LITRYN_MEASURE_TRACE
            // name output directories. The trace marks the start (`litryn-journey-start`).
            const observed = operation === 'visual' && !b.firefox && !liveBurst && !warming;
            profiling = !!process.env.LITRYN_MEASURE_CPU_PROFILE && observed;
            const tracing = !!process.env.LITRYN_MEASURE_TRACE && observed;
            if (profiling) {
                await b.call('Profiler.enable');
                await b.call('Profiler.setSamplingInterval', { interval: 100 });
                await b.call('Profiler.start');
            }
            const trace = [];
            let traced = null;
            if (tracing) {
                b.on('Tracing.dataCollected', (p) => trace.push(...p.value));
                traced = new Promise((resolve) => b.on('Tracing.tracingComplete', resolve));
                await b.call('Tracing.start', {
                    categories:
                        'devtools.timeline,disabled-by-default-devtools.timeline,blink.user_timing,v8.execute,toplevel',
                    transferMode: 'ReportEvents',
                });
            }
            const observerStart = await b.evaluate(
                `(()=>{${tracing ? "performance.mark('litryn-journey-start');" : ''}const m=window.measurement;m.requests=[];m.events=[];m.droppedEvents=0;if(${frameEndpoints}){m.secondary=[];m.secondaryDropped=0;window.litrynInstallationObservations=[];}m.maximum=${liveBurst ? 256 : 128};m.armed=${detail !== 'low'};m.frames=[];if(${live}){let previous=performance.now();const tick=at=>{if(!m.armed)return;if(m.frames.length>=2048)throw Error('Frame observation bound');m.frames.push({at,gap:at-previous});previous=at;requestAnimationFrame(tick);};requestAnimationFrame(tick);}return performance.now();})()`,
            );
            const start =
                frameEndpoints && !sourceMode && !liveBurst
                    ? await b.evaluate(
                          `(${armUsableFrame.toString()})(${JSON.stringify({ document: before.document, beforeRevision: before.revision, source: expectedSource })})`,
                      )
                    : observerStart;
            const deliveries = [];
            let lastInputDispatchAt = null;
            if (liveBurst) {
                const origin = performance.now();
                for (let i = 0; i < 80; i++) {
                    const due = origin + i * 125;
                    await pause(Math.max(0, due - performance.now()));
                    if (i === 79) lastInputDispatchAt = await b.evaluate('performance.now()');
                    const sent = performance.now();
                    if (i === 20) await b.key('Backspace');
                    else if (i === 40) await b.key('v', ['Control']);
                    else await b.type('x');
                    deliveries.push({
                        slot: i,
                        nodeDueMs: due,
                        nodeSendMs: sent,
                        nodeReturnedMs: performance.now(),
                        kind: i === 20 ? 'delete' : i === 40 ? 'paste' : 'type',
                    });
                }
                await pause(Math.max(0, origin + 10000 - performance.now()));
            } else {
                for (const character of split ? ['Enter'] : text) {
                    const sent = performance.now();
                    if (split) await b.key(character);
                    else await b.type(character);
                    deliveries.push({ nodeSendMs: sent, nodeReturnedMs: performance.now() });
                    if (operation === 'burst') await pause(32);
                }
            }
            const deliveryEnded = await b.evaluate('performance.now()');
            await write({
                kind: 'delivery',
                operation,
                sample,
                paragraph,
                start,
                deliveryEnded,
                lastInputDispatchAt,
                expectedSource,
                deliveries,
            });
            let acknowledgedAt,
                publicationAt,
                usableAt,
                drainedAt,
                final,
                expected,
                pollCalls = 0;
            const pollCosts = [];
            try {
                await b.wait(async () => {
                    const t = performance.now();
                    const o = await observation(expectedSource);
                    pollCosts.push(performance.now() - t);
                    pollCalls++;
                    // Source and diagnostic revision are browser-adopted, not just native ack.
                    const changed = o.revision !== before.revision;
                    if (!changed || o.model !== true) return false;
                    expected = {
                        document: before.document,
                        revision: o.revision,
                        source: expectedSource,
                        artifact: {
                            publication: o.timing.frame?.publication,
                            generation: o.timing.frame?.generation,
                        },
                    };
                    const e = endpoints(o, expected);
                    if (e.acknowledged) acknowledgedAt ??= o.at;
                    if (e.publication) publicationAt ??= o.at;
                    if (e.usable) usableAt ??= o.at;
                    if (e.drained) drainedAt ??= o.at;
                    final = o;
                    return e.publication && (sourceMode || e.usable) && e.drained;
                });
            } catch (error) {
                await write({
                    kind: 'attempt-failure',
                    operation,
                    sample,
                    error: String(error),
                    expectedSource,
                    deliveries,
                    lastInputDispatchAt,
                    observation: lastObservation,
                    details: await b
                        .evaluate(
                            `(()=>{const f=document.querySelector(${jsHook('preview.frame')});return{measurement,notice:document.querySelector(${jsHook('status.notice')})?.textContent,active:document.activeElement?.outerHTML?.slice(0,512),focused:document.hasFocus(),innerActive:f.contentDocument?.activeElement?.outerHTML?.slice(0,512),preview:f.contentWindow?.litrynPreview?.observe()};})()`,
                        )
                        .catch(() => null),
                });
                throw error;
            }
            // A source-pane edit does not promise automatic visual selection. Measure
            // the real explicit reveal separately instead of fabricating a native caret.
            let revealStart;
            let revealObserverStart;
            if (sourceMode) {
                revealObserverStart = await b.evaluate('performance.now()');
                revealStart = frameEndpoints
                    ? await b.evaluate(
                          `(${armUsableFrame.toString()})(${JSON.stringify({ reveal: true, document: before.document, revision: expected.revision, source: expectedSource })})`,
                      )
                    : revealObserverStart;
                await click(hook('selection.reveal-document'));
                // The reveal's usable time is its first usable observation; the sample then
                // waits for follow-up queries to drain, as its endpoints require.
                // Completion may publish the revision's pending pages meanwhile (PUBLISHING
                // "Pending pages"): the reveal stands in the revision's current publication.
                let revealUsable;
                await b.wait(async () => {
                    final = await observation(expected.source);
                    if (final.revision === expected.revision)
                        expected = {
                            ...expected,
                            artifact: {
                                publication: final.timing.frame?.publication,
                                generation: final.timing.frame?.generation,
                            },
                        };
                    const e = endpoints(final, expected);
                    if (e.usable) revealUsable ??= final.at;
                    return e.usable && e.drained;
                });
                usableAt = revealUsable;
            }
            if (frameEndpoints && !liveBurst)
                await b.wait(() => b.evaluate('!!measurement.usable'));
            let browserMetricsRecord = null;
            if (metricsBefore) {
                const metricsAfter = await metrics();
                browserMetricsRecord = Object.fromEntries(
                    [
                        'LayoutCount',
                        'RecalcStyleCount',
                        'LayoutDuration',
                        'RecalcStyleDuration',
                        'ScriptDuration',
                        'TaskDuration',
                    ].map((name) => [
                        name,
                        name.endsWith('Duration')
                            ? (metricsAfter[name] - metricsBefore[name]) * 1000
                            : metricsAfter[name] - metricsBefore[name],
                    ]),
                );
            }
            const telemetry = await b.evaluate(
                '(()=>{measurement.armed=false;return {requests:measurement.requests,events:measurement.events,droppedEvents:measurement.droppedEvents,frames:measurement.frames,secondary:measurement.secondary,secondaryDropped:measurement.secondaryDropped,installations:window.litrynInstallationObservations,usable:measurement.usable};})()',
            );
            const after = await state();
            let frameRecord;
            if (frameEndpoints) {
                const settled = {
                    document: after.document,
                    revision: after.revision,
                    publication: after.artifact.publication,
                    generation: after.artifact.generation,
                };
                const installations = telemetry.installations || [],
                    usable = telemetry.usable;
                assert(!usable?.overflow, 'Usable frame observation bound');
                // The acknowledgement: the command whose reply is the settled revision, whose
                // source is the expected one (checked below).
                const ack = telemetry.requests.find(
                    (r) =>
                        r.route === 'command' &&
                        r.document === settled.document &&
                        r.revision === settled.revision,
                );
                const preview = installations.find(
                    (i) =>
                        i.outcome === 'current' &&
                        ['document', 'revision', 'publication', 'generation'].every(
                            (k) => i[k] === settled[k],
                        ),
                );
                frameRecord = {
                    settled,
                    observerStart: liveBurst ? null : (revealObserverStart ?? observerStart),
                    observerSetupMs: liveBurst
                        ? null
                        : (revealStart ?? start) - (revealObserverStart ?? observerStart),
                    includingObserverMs: liveBurst
                        ? null
                        : usable.at - (revealObserverStart ?? observerStart),
                    usable: liveBurst ? null : usable,
                    acknowledgedAt: ack?.end ?? null,
                    previewAt: preview?.adopted ?? null,
                    installationOutcomes: installations.map((i) => i.outcome),
                    installationsSaturated: installations.length >= 64,
                    secondaryDropped: telemetry.secondaryDropped,
                    latencyMs: liveBurst
                        ? null
                        : sourceMode
                          ? {
                                acknowledgement: ack ? ack.end - start : null,
                                preview: preview ? preview.adopted - start : null,
                                reveal: usable.at - revealStart,
                            }
                          : { usable: usable.at - start },
                    partition:
                        sourceMode || liveBurst
                            ? null
                            : visualPartition(
                                  { start, telemetry, observation: final },
                                  installations,
                                  usable,
                                  settled,
                              ),
                };
                assert(liveBurst || !sourceMode || (ack && preview), 'Source endpoints observed');
            }
            expected = { ...stateFields(after), source: expectedSource };
            const command = telemetry.requests.filter((r) => r.route === 'command').at(-1);
            const receipt =
                detail !== 'low'
                    ? {
                          document: command?.document,
                          revision: command?.revision,
                          sequence: command?.sequence,
                      }
                    : {
                          document: after.document,
                          revision: after.revision,
                          sequence: after.highWater,
                      };
            assert.equal(after.source, Buffer.from(expectedSource).toString('base64'));
            assert(after.cursor > before.cursor && after.cursor <= before.cursor + text.length);
            const resources = await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.storage()`,
            );
            let serialization;
            if (breakdown) {
                if (enabled) {
                    await b.wait(async () =>
                        (await serializationRecords()).some(
                            (r) =>
                                r.document === after.document &&
                                r.revision === after.revision &&
                                r.publication === after.artifact.publication,
                        ),
                    );
                    serialization = currentSerialization(
                        (await serializationRecords()).slice(recordStart),
                        {
                            ...expected,
                            previousPublication: before.artifact.publication,
                        },
                        route,
                        after.usage.cpuUs[9],
                    );
                } else
                    assert.equal(
                        (await serializationRecords()).length,
                        0,
                        'OFF produces no records',
                    );
            }
            const adoptionRecords = adoption
                ? currentAdoption(await b.evaluate('adoptionObservation.read()'), expected)
                : undefined;
            if (adoptionMode && !adoption)
                assert.equal(
                    await b.evaluate('window.litrynInstallationObservations === undefined'),
                    true,
                );
            // Explicit byte-parity control, after endpoint clocks and before the marker.
            // This extra artifact request is not part of telemetry or primary sampling.
            let artifactHash;
            if (parity && sample === 0 && !warming) {
                const bytes = await b.evaluate(`(async()=>{
          const r=await fetch('artifact/'+${JSON.stringify(after.document)}+'/'+${JSON.stringify(after.artifact.generation)}+'/update.bin');
          if(!r.ok)throw Error('Parity artifact unavailable');
          const bytes=new Uint8Array(await r.arrayBuffer());let text='';
          for(let i=0;i<bytes.length;i+=16384)text+=String.fromCharCode(...bytes.subarray(i,i+16384));
          return btoa(text);
        })()`);
                const payload = Buffer.from(bytes, 'base64');
                artifactHash = createHash('sha256').update(payload).digest('hex');
                await fs.writeFile(output + '.' + operation + '.bin', payload, { flag: 'wx' });
            }
            const afterReflow = editorial ? await reflow() : null;
            if (editorial) {
                assert.equal(afterReflow.length, beforeReflow.length);
                for (const original of beforeReflow) {
                    const current = afterReflow.find((s) => s.id === original.id);
                    assert(current);
                    if (original.id !== Buffer.from('article').toString('hex'))
                        assert.deepEqual(
                            current,
                            original,
                            'unrelated story text/editable-cell geometry',
                        );
                }
            }
            if (tracing) {
                await b.call('Tracing.end');
                await traced;
                b.on('Tracing.dataCollected');
                b.on('Tracing.tracingComplete');
                await fs.writeFile(
                    path.join(
                        process.env.LITRYN_MEASURE_TRACE,
                        `${caseName}-${operation}-${sample}.trace.json`,
                    ),
                    JSON.stringify({ traceEvents: trace }),
                );
            }
            if (profiling) {
                const { profile } = await b.call('Profiler.stop');
                await fs.writeFile(
                    path.join(
                        process.env.LITRYN_MEASURE_CPU_PROFILE,
                        `${caseName}-${operation}-${sample}.cpuprofile`,
                    ),
                    JSON.stringify(profile),
                );
                profiling = false;
            }
            const coldReference = editorial && sample === 0 ? await coldParity(after) : null;
            // After a split the caret is in the new empty paragraph, where typing
            // replaces the blank marker; the one-byte marker check does not apply.
            if (!split) await marker();
            const result = {
                kind: 'sample',
                status: 'passed',
                operation,
                sample,
                paragraph,
                checks,
                unit: 'ms',
                clock: 'top-window-performance',
                start,
                acknowledgedAt,
                publicationAt,
                usableAt,
                drainedAt,
                revealStart,
                before: stateFields(before),
                expected,
                endpoints: endpoints(final, expected),
                observation: final,
                sourceExact: true,
                markerUndo: true,
                beforeObservation,
                beforeReflow,
                afterReflow,
                coldReference,
                artifactHash,
                serialization,
                adoption: adoptionRecords,
                receipt,
                telemetry,
                deliveries,
                deliveryEnded,
                lastInputDispatchAt,
                intendedCadenceMs: liveBurst ? 125 : operation === 'burst' ? 32 : null,
                pollCalls,
                pollCosts,
                usage: after.usage,
                liveBytes: after.liveBytes,
                peakBytes: after.peakBytes,
                inspectionStorage: resources,
                frameEndpoints: frameRecord,
                ...(browserMetricsRecord ? { browserMetrics: browserMetricsRecord } : {}),
            };
            validateSamples([result]);
            if (frameEndpoints) validateFrameEndpoints(result, frameRecord.settled);
            if (!warming) {
                await write(result);
                if (operation === 'visual') visualSamples.push(result);
            }
            await undoTo(before, liveBurst ? 81 : 16);
            assert.equal((await state()).source, Buffer.from(row.source).toString('base64'));
        };
        // Ten separately acknowledged visual characters, then ten Undo clicks, each
        // at least 125 ms after the previous and once Undo is enabled (frozen schedule). The caret
        // steps away and back before each key, so each is a typing run, an Undo step, of its own
        // (EDITOR_APP "Typing and Undo").
        const rapidUndo = async () => {
            stage = 'rapid-undo';
            await position(8, true);
            const before = await state(),
                offset = offsetFor(8);
            for (let i = 0; i < 10; i++) {
                const previous = await state();
                if (i) {
                    await b.key('ArrowLeft');
                    await b.key('ArrowRight');
                }
                await b.type('u');
                await b.wait(async () => (await lightState()).cursor === previous.cursor + 1);
                await b.wait(async () => {
                    const s = await state();
                    return (
                        s.preview === 'current' &&
                        endpoints(await observation(s.projection), {
                            ...stateFields(s),
                            source: s.projection,
                        }).usable
                    );
                });
            }
            const edited = await state();
            assert.equal(edited.cursor, before.cursor + 10, 'ten separate history steps');
            assert.equal(
                edited.projection,
                row.source.slice(0, offset) + 'u'.repeat(10) + row.source.slice(offset),
            );
            const armedAt = await b.evaluate(
                `(()=>{const m=window.measurement;m.requests=[];m.events=[];m.droppedEvents=0;m.secondary=[];m.secondaryDropped=0;window.litrynInstallationObservations=[];m.maximum=128;m.armed=true;return performance.now();})()`,
            );
            const clicks = [];
            let previousSend = -Infinity;
            for (let i = 0; i < 10; i++) {
                await pause(Math.max(0, previousSend + 125 - performance.now()));
                await b.wait(() =>
                    b.evaluate(`!document.querySelector(${jsHook('menu-bar.undo')}).disabled`),
                );
                // Undo is an Edit menu item: open the menu, as a person would, then press it.
                await b.reveal(hook('edit.undo'));
                const target = await point(hook('edit.undo'));
                const pageAt = await b.evaluate('performance.now()');
                previousSend = performance.now();
                await b.click(target.x, target.y);
                clicks.push({
                    nodeSendMs: previousSend,
                    nodeReturnedMs: performance.now(),
                    pageAt,
                });
            }
            const lastClickAt = clicks.at(-1).pageAt;
            let drainedAt, final;
            await b.wait(async () => {
                const s = await state();
                if (s.cursor !== before.cursor || s.source !== before.source) return false;
                final = await observation(s.projection);
                const e = endpoints(final, { ...stateFields(s), source: s.projection });
                if (!(e.publication && e.drained)) return false;
                drainedAt = final.at;
                return true;
            });
            const telemetry = await b.evaluate(
                `(()=>{measurement.armed=false;return {requests:measurement.requests,secondary:measurement.secondary,secondaryDropped:measurement.secondaryDropped,installations:window.litrynInstallationObservations,notice:document.querySelector(${jsHook('status.notice')})?.textContent};})()`,
            );
            const after = await state();
            assert.equal(after.source, before.source);
            assert.equal(after.cursor, before.cursor);
            const outcomes = telemetry.installations.map((i) => i.outcome);
            assert(!outcomes.includes('failed'), 'No failed installation during rapid Undo');
            assert(!/could not be shown/.test(telemetry.notice || ''), telemetry.notice);
            await write({
                kind: 'rapid-undo',
                status: 'passed',
                clock: 'top-window-performance',
                armedAt,
                clicks,
                lastClickAt,
                drainedAt,
                drainMs: drainedAt - lastClickAt,
                before: stateFields(before),
                edited: stateFields(edited),
                after: stateFields(after),
                outcomes,
                installationsSaturated: telemetry.installations.length >= 64,
                telemetry,
                observation: final,
                sourceHistoryExact: true,
            });
        };
        if (live && order !== 'layout-controls') {
            const operations =
                order === 'source-first'
                    ? ['source', 'visual']
                    : order === 'visual-first'
                      ? ['visual', 'source']
                      : ['visual'];
            for (let i = -warmups; i < samples; i++) {
                warming = i < 0;
                for (const operation of operations)
                    await run(
                        operation,
                        Math.max(i, 0),
                        editorial
                            ? [0, 8, 15][(i + 3 * warmups) % 3]
                            : mixedTypography
                              ? [0, 1, 3][(i + 3 * warmups) % 3]
                              : 0,
                    );
            }
            warming = false;
            if (frameEndpoints) await write(visualSummary(visualSamples));
            if (editorial && (!frameEndpoints || extras.includes('live-burst'))) {
                // Clipboard acquisition is an explicit trusted setup gesture before timing.
                await b.evaluate(
                    `(()=>{const e=document.createElement('button');e.id='measurement-clipboard';e.textContent='Set measurement clipboard';e.style='position:fixed;top:0;left:0;z-index:99';window.measurementClipboard=false;e.onclick=()=>navigator.clipboard.writeText('river').then(()=>window.measurementClipboard=true);document.body.append(e);})()`,
                );
                await click('#measurement-clipboard');
                await b.wait(() => b.evaluate('window.measurementClipboard'));
                await b.evaluate('document.querySelector("#measurement-clipboard").remove()');
                await run('live-burst', 0, 8);
            }
            if (extras.includes('rapid-undo')) await rapidUndo();
        } else if (order === 'layout-controls') {
            const fill = async (selector, text) => {
                await click(selector);
                await b.key('a', ['Control']);
                await b.type(text);
            };
            const choose = (selector, value) => chooseValue(b, selector, value);
            const action = async (name, expectedSource, delta, gesture) => {
                stage = name;
                const before = await state(),
                    beforeReflow = await reflow();
                const start = await b.evaluate(
                    `(()=>{measurement.requests=[];measurement.events=[];measurement.droppedEvents=0;measurement.maximum=128;measurement.armed=true;return performance.now();})()`,
                );
                await gesture();
                let final, acknowledgedAt, publicationAt, drainedAt;
                await b.wait(async () => {
                    final = await observation(expectedSource);
                    const current = {
                            document: before.document,
                            revision: final.revision,
                            source: expectedSource,
                            artifact: {
                                publication: final.timing.frame?.publication,
                                generation: final.timing.frame?.generation,
                            },
                        },
                        e = endpoints(final, current);
                    if (final.revision === before.revision) return false;
                    if (e.acknowledged) acknowledgedAt ??= final.at;
                    if (e.publication) publicationAt ??= final.at;
                    if (e.drained && e.publication) drainedAt ??= final.at;
                    return e.publication && e.drained;
                });
                const telemetry = await b.evaluate(
                        '(()=>{measurement.armed=false;return {requests:measurement.requests,events:measurement.events,droppedEvents:measurement.droppedEvents};})()',
                    ),
                    after = await state();
                assert.equal(after.projection, expectedSource);
                assert.equal(after.cursor, before.cursor + delta);
                const afterReflow = await reflow(),
                    coldReference = await coldParity(after);
                await write({
                    kind: 'layout-control',
                    name,
                    status: 'passed',
                    clock: 'top-window-performance',
                    start,
                    acknowledgedAt,
                    publicationAt,
                    drainedAt,
                    before: stateFields(before),
                    after: stateFields(after),
                    telemetry,
                    beforeReflow,
                    afterReflow,
                    coldReference,
                    usage: after.usage,
                    liveBytes: after.liveBytes,
                    peakBytes: after.peakBytes,
                    sourceHistoryExact: true,
                    caret: 'not required by source-only object/settings transaction',
                });
                return after;
            };
            // Actual numeric frame control, one native transaction; both history
            // directions are timed separately and retain their exact byte witnesses.
            await openProperties();
            await choose(hook('story.choice'), 'article');
            await selectObject(b, 'article-open');
            await fill(fieldControl('frame.width'), '6.5in');
            const narrowed = row.source.replace(
                'width: 6.7in, height: 3.6in',
                'width: 6.5in, height: 3.6in',
            );
            assert.notEqual(narrowed, row.source);
            await action('frame-width', narrowed, 1, () => b.key('Enter'));
            await click(hook('properties.toggle'));
            await action('width-undo', row.source, -1, () => click(hook('edit.undo')));
            await action('width-redo', narrowed, 1, () => click(hook('edit.redo')));
            await action('width-restore', row.source, -1, () => click(hook('edit.undo')));
            // One committed Edit Style field is one native transaction. Raw multi-character
            // typing may legitimately span several journal entries.
            const oldStyle = '\\style(body, font-size: 11pt,',
                newStyle = '\\style(body, font-size: 11.125pt,';
            await openEditStyle(b, 'body');
            await action('named-style', row.source.replace(oldStyle, newStyle), 1, () =>
                setStyleField(b, 'font-size', '11.125pt'),
            );
            await closeEditStyle(b);
            await action('style-undo', row.source, -1, () => click(hook('edit.undo')));
            await closeSourcePane(b);
            await click(hook('tool.select'));
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector("[data-publishing-frame=article-open]")`,
                ),
            );
            const gesture = await b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),g=f.contentDocument.querySelector('[data-publishing-frame=article-open]'),e=g.querySelector('rect'),svg=g.ownerSVGElement;e.scrollIntoView({block:'center'});const x=Number(e.getAttribute('x'))+.5,y=Number(e.getAttribute('y'))+.5,m=svg.getScreenCTM(),r=f.getBoundingClientRect(),p=(x,y)=>{const v=new f.contentWindow.DOMPoint(x,y).matrixTransform(m);return{x:r.x+v.x,y:r.y+v.y};};return{start:p(x,y),end:p(x+.25,y+.25)};})()`,
            );
            const moved = row.source.replace(
                'article-open, x: 0.65in, y: 1.9in',
                'article-open, x: 64.8pt, y: 154.8pt',
            );
            assert.notEqual(moved, row.source);
            await action('frame-drag', moved, 1, () => b.drag(gesture.start, gesture.end));
            await action('drag-undo', row.source, -1, () => click(hook('edit.undo')));
            // Resource replacement is a real File acquisition through Properties' Replace…, with
            // exact source restoration. The river image has no id: it is the cover's image, the
            // first on the page, keyed `#N`.
            const firstImage = `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object^="#"][aria-label^="Image"]')?.dataset.publishingObject`;
            await b.wait(() => b.evaluate(firstImage));
            const river = await b.evaluate(firstImage);
            assert.match(river, /^#[0-9]+$/);
            await selectObject(b, river);
            assert.equal((await state()).projection, row.source);
            // The planner names the path it gives the new bytes, and keeps the image's pin, of
            // them. A crop is the image's placement in its group's box, so there is no
            // source-pixel field to retarget. The workload is unchanged: one real File
            // acquisition, one checked image action and one exact Undo.
            const replaced = row.source.replace(
                '"resources/river.png", sha256: "29a7018abc5f0e74408871edfd56a50325dddab82f8aea8471f01075f64a87f7"',
                `"${gradientPath}", sha256: "${gradientDigest}"`,
            );
            assert.notEqual(replaced, row.source);
            await action('image-resource', replaced, 1, () =>
                b.files(hook('image.replace-file'), [
                    path.resolve('examples/resources/gradient.png'),
                ]),
            );
            await click(hook('properties.toggle'));
            await action('image-undo', row.source, -1, () => click(hook('edit.undo')));
            await click(hook('tool.text'));
            await position(0, true);
            await marker();
            await write({ kind: 'layout-controls-complete', sourceExact: true, markerUndo: true });
        } else {
            for (let i = 0; i < samples; i++) {
                await run('source', i);
                await run('visual', i);
                if (row.paragraphs === 100 && !breakdown && !adoptionMode) await run('burst', i);
            }
            for (let i = 0; i < (adoptionMode ? Math.min(2, samples) : samples); i++)
                await run('mixed-source', i);
            // Bounded positional correctness controls, excluded from middle latency stats.
            if (row.paragraphs === 100)
                for (const at of [0, 99]) {
                    await position(at, true);
                    await marker();
                    await write({ kind: 'spot-control', paragraph: at, markerUndo: true });
                }
        }
        if (breakdown)
            await write({ kind: 'serialization-records', records: await serializationRecords() });
        assert.equal(b.errors.length, 0, JSON.stringify(b.errors));
        await write({ kind: 'complete', status: 'passed', stage });
    });
} catch (error) {
    await write({
        kind: 'failure',
        status: 'failed',
        stage,
        error: String(error),
        stack: error.stack,
        observation: lastObservation,
    });
    throw error;
} finally {
    process.stderr.write = stderr;
    await app?.close();
    await fs.rm(scratch, { recursive: true, force: true });
    await log.close();
}
