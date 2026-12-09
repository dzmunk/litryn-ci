import { commitChoice } from './editor_browser_driver.mjs';
import { headingJourney } from './editor_heading_journey.mjs';
// The production controllers with a browser-owned C session, no edit server.
import { recoveryStorageControls } from './editor_recovery_browser_controls.mjs';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { redactBrowserText } from './editor_browser_diagnostics.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import { atStoryEnd, caretToStoryEnd, storySource } from './story_fixture.mjs';
const [assets, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchBrowserEditor(assets),
    scratch = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-local-browser-'));
assert.equal((await fetch(new URL('state', app.url))).status, 404);
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.disabled&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector, { x: 40, y: 15 });
        };
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector('#native-frame'),p=f?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const projection = async (value) => {
            await b.wait(async () => (await state()).projection === value);
            await ready();
        };
        const inStory = (text) => storySource('', text);
        const replace = async (text) => {
            await click('.cm-content');
            await b.key('a', ['Control']);
            await b.type(inStory(text));
            await projection(inStory(text));
        };
        let stage = 'startup';
        const mark = (name) => {
            stage = name;
            console.log(JSON.stringify({ stage, browser: b.version }));
        };
        try {
            if (!b.firefox)
                await b.call('Page.addScriptToEvaluateOnNewDocument', {
                    source: 'Object.defineProperty(window,"showSaveFilePicker",{value:undefined});',
                });
            await b.viewport(1440, 1000);
            await b.navigate(app.url);
            // The first load redirects once to a tokenized page; an evaluation can
            // land during that navigation. Only the readiness probe tolerates it.
            await b.wait(async () => {
                try {
                    return await b.evaluate('!!document.querySelector(".cm-content")');
                } catch {
                    return false;
                }
            });
            await ready();
            mark('live-startup');
            // The browser-owned engine starts the blank starter's empty story on its canvas with
            // one composition.
            const live = await state();
            assert(live.trusted);
            assert.equal(live.compositionView, 'Publication');
            assert.equal(
                await b.evaluate('document.querySelector("#workspace").dataset.mode'),
                'document',
            );
            assert.equal(
                await b.evaluate('document.querySelector("[data-command=optimize]")'),
                null,
            );
            assert.equal(
                await b.evaluate('document.querySelector("[data-command=new-legacy]")'),
                null,
            );
            // The supplied starter is unsaved; accept replacing it only for this step.
            await b.evaluate(
                '(()=>{window.liveConfirm=window.confirm;window.confirm=()=>true;return true;})()',
            );
            await click('[data-command=new]');
            await click('[data-command=new-publication]');
            await b.wait(async () => (await state()).document !== live.document);
            await b.evaluate(
                '(()=>{window.confirm=window.liveConfirm;delete window.liveConfirm;return true;})()',
            );
            await ready();
            assert.equal((await state()).source, live.source);
            await click('[data-mode=split]');
            assert.equal(
                await b.evaluate('document.querySelector("#workspace").dataset.mode'),
                'split',
            );
            mark('recovery-storage');
            await recoveryStorageControls(b);
            mark('malformed-envelope');
            assert.equal(
                await b.evaluate(
                    '(async()=> (await fetch("command", {method:"POST",headers:{"Content-Type":"application/json"},body:new Uint8Array([255])})).status)()',
                ),
                400,
            );
            assert.equal(
                await b.evaluate(
                    '(async()=> (await fetch("command", {method:"POST",body:"{}"})).status)()',
                ),
                403,
            );
            // No size ceiling: a large command reaches decoding and is refused only as malformed.
            assert.equal(
                await b.evaluate(
                    '(async()=> (await fetch("command", {method:"POST",headers:{"Content-Type":"application/json"},body:new Blob([new Uint8Array(8*1048576+1)])})).status)()',
                ),
                400,
            );
            mark('input-history');
            const starter = await state();
            assert(starter.projection.includes('\\paginate(text){}'));
            // F6 alternates Source and the page; New left the page active, so cycle
            // until the native page holds focus with its blank-paragraph caret.
            for (let i = 0; i < 2; i++) {
                await b.key('F6');
                if (
                    await b.evaluate(
                        'document.activeElement?.id==="native-frame"&&!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                    )
                )
                    break;
            }
            await b.type('Local');
            await b.wait(async () => (await state()).projection.includes('{Local}'));
            await ready();
            assert(
                await b.evaluate(
                    '!!document.querySelector("#native-frame").contentWindow.litrynPreview.selectionState().nativeSelection',
                ),
            );
            let typed = await state();
            assert(typed.cursor > 0);
            while ((await state()).cursor > 0) {
                const before = await state();
                await click('[data-command=undo]');
                await b.wait(async () => (await state()).cursor === before.cursor - 1);
                await ready();
            }
            assert.equal((await state()).source, starter.source);
            while ((await state()).cursor < typed.cursor) {
                const before = await state();
                await click('[data-command=redo]');
                await b.wait(async () => (await state()).cursor === before.cursor + 1);
                await ready();
            }
            assert.equal((await state()).source, typed.source);
            await replace('Hello world.');
            await b.key('Home', ['Control']);
            await b.key('ArrowDown');
            await b.key('Home');
            for (let i = 0; i < 6; i++) await b.key('ArrowRight');
            for (let i = 0; i < 5; i++) await b.key('ArrowRight', ['Shift']);
            await click('[data-command=bold]');
            await projection(inStory('Hello \\strong{world}.'));
            const formatted = await state();
            await click('[data-command=undo]');
            await projection(inStory('Hello world.'));
            await click('[data-command=redo]');
            await projection(formatted.projection);
            const optimized = await state();
            assert(optimized.usage.optimized, 'The one composition is optimized');
            // The existing transport must replay exactly one lost command receipt.
            await b.evaluate(
                `(()=>{const original=window.fetch.bind(window);window.localCommands=[];let lost=false;window.fetch=async(...args)=>{const command=String(args[0])==='command'?JSON.parse(args[1].body):null;if(command?.kind==='source')window.localCommands.push(args[1].body);const response=await original(...args);if(command?.kind==='source'&&!lost){lost=true;throw Error('controlled lost local response');}return response;};})()`,
            );
            await click('.cm-content');
            await caretToStoryEnd(b, formatted.projection);
            await b.type('X');
            await projection(atStoryEnd(formatted.projection, 'X'));
            const replayed = await state(),
                commands = await b.evaluate('window.localCommands');
            assert.equal(commands.length, 2);
            assert.equal(commands[0], commands[1]);
            assert.equal(replayed.cursor, optimized.cursor + 1);
            // Existing input/publication owners still work with no network connection.
            if (!b.firefox) {
                await b.call('Network.enable');
                await b.call('Network.emulateNetworkConditions', {
                    offline: true,
                    latency: 0,
                    downloadThroughput: -1,
                    uploadThroughput: -1,
                });
            }
            await click('.cm-content');
            await caretToStoryEnd(b, formatted.projection);
            await b.type('Y');
            await projection(atStoryEnd(formatted.projection, 'XY'));
            await click('[data-command=undo]');
            await projection(atStoryEnd(formatted.projection, 'X'));
            await click('[data-command=redo]');
            await projection(atStoryEnd(formatted.projection, 'XY'));
            if (!b.firefox)
                await b.call('Network.emulateNetworkConditions', {
                    offline: false,
                    latency: 0,
                    downloadThroughput: -1,
                    uploadThroughput: -1,
                });
            // Real Open/trust, settings, and exact BOM/CRLF download/reopen.
            const bytes = Buffer.from(
                '\ufeff' +
                    (await fs.readFile('examples/editor-hyphenation.litryn', 'utf8')).replace(
                        /\n/g,
                        '\r\n',
                    ) +
                    '\r\n-- retained comment\r\n',
            );
            const filename = path.join(scratch, 'Exact.litryn');
            await fs.writeFile(filename, bytes);
            await b.evaluate('window.confirm=()=>true');
            await b.files('#open-file', [filename]);
            await b.wait(async () => !(await state()).trusted);
            assert.equal((await state()).source, bytes.toString('base64'));
            if (!(await state()).authorized) await click('[data-command=trust]');
            await ready();
            await click('[aria-controls=typography-panel]');
            await b.wait(() =>
                b.evaluate('!document.querySelector("#composition-hyphenation").disabled'),
            );
            const beforeSetting = await state();
            await b.evaluate('document.querySelector("#composition-hyphenation").value="0"');
            await commitChoice(b, '#composition-hyphenation');
            await b.wait(async () => (await state()).revision !== beforeSetting.revision);
            await ready();
            assert.equal((await state()).cursor, beforeSetting.cursor + 1);
            assert((await state()).projection.includes('hyphenate: false'));
            await click('[aria-controls=typography-panel]');
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === bytes.toString('base64'));
            await ready();
            await click('[data-command=save]');
            await b.wait(async () => {
                try {
                    return (await fs.readFile(path.join(b.downloadDir, 'Exact.litryn'))).equals(
                        bytes,
                    );
                } catch {
                    return false;
                }
            });
            // A completed download is not yet the native exported-checkpoint reply.
            await b.wait(
                async () =>
                    (await state()).exported &&
                    (await b.evaluate('!document.querySelector("[data-command=open]").disabled')),
            );
            await b.files('#open-file', [path.join(b.downloadDir, 'Exact.litryn')]);
            await b.wait(async () => (await state()).document !== beforeSetting.document);
            assert.equal((await state()).source, bytes.toString('base64'));
            assert(!(await state()).trusted);
            await b.files('#open-file', [path.resolve('examples/editor-authority.litryn')]);
            await b.wait(async () => (await state()).name === 'editor-authority.litryn');
            if (!(await state()).authorized) await click('[data-command=trust]');
            await ready();
            const snapshot = await b.evaluate(
                `(async()=>{const w=document.querySelector('#native-frame').contentWindow;return ${snapshotExpression('w')};})()`,
            );
            assert(
                // Every document is a publication: story text is scoped per story.
                Buffer.from(snapshot.stories.map((story) => story.text).join(''), 'hex')
                    .toString()
                    .includes('Generated text is read-only.'),
            );
            const bad = storySource(
                String.raw`\command(x){ return doc.text("\x41") }
`,
                String.raw`\x`,
            );
            await click('.cm-content');
            await b.key('a', ['Control']);
            await b.type(bad);
            // Its Lua is new bytes: untrusted, the call stands as a Needs trust block and nothing
            // runs (LANGUAGE_12 §9a); granted, the refusal shows.
            await b.wait(async () => (await state()).projection === bad);
            await b.wait(async () => !(await state()).authorized);
            await click('[data-command=trust]');
            await b.wait(async () => {
                const s = await state();
                return s.projection === bad && s.preview === 'outdated' && s.documentOutcome !== 0;
            });
            assert.equal(Buffer.from((await state()).source, 'base64').toString(), bad);
            await replace('Repaired source.');
            // The service worker owns no source/history. Its restart must preserve both.
            mark('service-worker-restart');
            const beforeRestart = await state();
            if (!b.firefox) {
                await b.call('ServiceWorker.enable');
                await b.call('ServiceWorker.stopAllWorkers');
                assert.deepEqual(await state(), beforeRestart);
                await click('.cm-content');
                await caretToStoryEnd(b, inStory('Repaired source.'));
                await b.type('Z');
                await projection(inStory('Repaired source.Z'));
            }
            // A copied URL must start a separate tab, never attach to this journal.
            mark('independent-tab');
            const ownerUrl = await b.evaluate('location.href');
            assert(await b.evaluate('!!(window.localOther = window.open(location.href))'));
            try {
                await b.wait(() =>
                    b.evaluate('!!window.localOther?.document.querySelector(".cm-content")'),
                );
                const other = await b.evaluate(
                    '(async()=>({url:localOther.location.href,state:await(await localOther.fetch("state")).json()}))()',
                );
                assert.notEqual(other.url, ownerUrl);
                // A new tab owns its own fresh default starter, not this tab's state.
                assert.equal(other.state.source, live.source);
                assert.equal((await state()).document, beforeRestart.document);
                assert.equal(
                    (await state()).projection,
                    inStory(b.firefox ? 'Repaired source.' : 'Repaired source.Z'),
                );
            } finally {
                await b.evaluate('localOther.close()');
            }
            mark('new-document');
            await click('[data-command=new]');
            await click('[data-command=new-publication]');
            await b.wait(async () => (await state()).document !== beforeRestart.document);
            await ready();
            assert.equal((await state()).source, starter.source);
            mark('local-checkpoint');
            await click('#local-recovery summary');
            await click('#recovery-enabled');
            const recoveryFile = path.join(scratch, 'Recovery.litryn');
            const recoveryBytes = Buffer.from(
                '\ufeff' +
                    (await fs.readFile('examples/headings.litryn', 'utf8')).replaceAll(
                        '\n',
                        '\r\n',
                    ) +
                    '-- exact 😀 comment\r\n',
            );
            await fs.writeFile(recoveryFile, recoveryBytes);
            await b.files('#open-file', [recoveryFile]);
            await b.wait(async () => (await state()).source === recoveryBytes.toString('base64'));
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#recovery-status").textContent.startsWith("Recovery checkpoint")',
                ),
            );
            const beforeCheckpoint = await state();
            assert(!beforeCheckpoint.trusted);
            assert(!beforeCheckpoint.saved);
            assert(!beforeCheckpoint.exported);
            const recordId = await b.evaluate(
                'Array.from(document.querySelectorAll("[data-recovery-id]")).find(e=>e.textContent.startsWith("Recovery.litryn")).dataset.recoveryId',
            );
            // A second tab uses the same origin/store but owns a different record.
            assert(await b.evaluate('!!(window.recoveryOther=window.open(location.href))'));
            try {
                await b.wait(() =>
                    b.evaluate(
                        '!!window.recoveryOther?.document.querySelector(".cm-content") && !recoveryOther.document.querySelector("#local-recovery").hidden',
                    ),
                );
                await b.evaluate(
                    '(()=>{const e=recoveryOther.document.querySelector("#recovery-enabled");e.checked=true;e.dispatchEvent(new recoveryOther.Event("change"));})()',
                );
                await b.wait(() =>
                    b.evaluate(
                        'recoveryOther.document.querySelector("#recovery-status").textContent.startsWith("Recovery checkpoint")',
                    ),
                );
                await click('#recovery-refresh');
                await b.wait(() =>
                    b.evaluate('document.querySelectorAll("[data-recovery-id]").length===3'),
                );
                assert.equal((await state()).source, recoveryBytes.toString('base64'));
            } finally {
                await b.evaluate('recoveryOther.close()');
            }
            const oldUrl = await b.evaluate('location.href');
            await b.navigate(oldUrl, { acceptBeforeUnload: true });
            await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
            await ready();
            await b.evaluate('window.confirm=()=>true');
            await click('#local-recovery summary');
            await b.wait(() =>
                b.evaluate(`!!document.querySelector('[data-recovery-id="${recordId}"]')`),
            );
            await click(`[data-recovery-id="${recordId}"] button`);
            await b.wait(async () => (await state()).source === recoveryBytes.toString('base64'));
            const restored = await state();
            assert(!restored.trusted);
            assert.equal(restored.cursor, 0);
            assert.equal(restored.steps, 0);
            assert(!restored.saved);
            assert(!restored.exported);
            await click('#local-recovery summary');
            // A document with nothing to execute composes without an authorization grant.
            if (!(await state()).authorized) await click('[data-command=trust]');
            try {
                await ready();
            } catch (error) {
                console.error(
                    JSON.stringify({
                        recoveryState: await state(),
                        notice: await b.evaluate('document.querySelector("#notice").textContent'),
                    }),
                );
                throw error;
            }
            // A reloaded page started on the Live canvas; choose Split to edit source.
            if ((await b.evaluate('document.querySelector("#workspace").dataset.mode')) !== 'split')
                await click('[data-mode=split]');
            await click('.cm-content');
            await caretToStoryEnd(b, recoveryBytes.toString());
            await b.type('Z');
            await b.wait(async () => /Z\r?\n\}/.test((await state()).projection));
            await ready();
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).source === recoveryBytes.toString('base64'));
            await ready();
            // Checkpointing includes exact acknowledged invalid source; it neither
            // evaluates it nor requires a successful render. Source repair is ordinary Undo.
            await click('#local-recovery summary');
            await click('#recovery-enabled');
            await click('#local-recovery summary');
            await click('.cm-content');
            await b.key('End', ['Control']);
            await b.type('\\notRegistered{}');
            await b.wait(async () => (await state()).projection.endsWith('\\notRegistered{}'));
            await b.wait(async () => (await state()).preview === 'outdated');
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#recovery-status").textContent.startsWith("Recovery checkpoint")',
                ),
            );
            const invalid = await state();
            assert(invalid.authorized);
            assert(!invalid.saved);
            for (let remaining = invalid.cursor; remaining > 0; ) {
                await click('[data-command=undo]');
                await b.wait(async () => (await state()).cursor < remaining);
                remaining = (await state()).cursor;
            }
            assert.equal((await state()).source, recoveryBytes.toString('base64'));
            await ready();
            console.log(
                JSON.stringify({
                    browser: b.version,
                    recoveryReload: true,
                    exactBytes: true,
                    freshHistory: true,
                    trustRequired: true,
                    notSaved: true,
                }),
            );
            mark('native-heading');
            await headingJourney(b, state, click, ready);
            assert.equal(b.errors.length, 0, JSON.stringify(b.errors));
            console.log(
                JSON.stringify({
                    browser: b.version,
                    localEngine: true,
                    nativeVisualTyping: true,
                    sharedHistory: true,
                    strong: true,
                    oneComposition: true,
                    identicalReplay: true,
                    offlineChrome: !b.firefox,
                    settings: true,
                    exactDownloadReopen: true,
                    generatedContent: true,
                    dialectRefusal: true,
                    sourceRepair: true,
                    independentTabs: true,
                    serviceWorkerRestartChrome: !b.firefox,
                }),
            );
        } catch (error) {
            console.error(
                JSON.stringify({
                    error: redactBrowserText(error),
                    stage,
                    browserErrorMethods: b.errors.slice(-16).map((entry) => entry.method),
                    // The shared driver records bounded transport/HTTP observations.
                    // Do not send more 30-second CDP calls after transport failure or
                    // dump document text and source state into shared diagnostics.
                }),
            );
            throw error;
        }
    });
    // Matching files alone are insufficient: the compiled engine pins its Wasm.
    const mismatch = path.join(scratch, 'mismatch');
    await fs.cp(assets, mismatch, { recursive: true });
    const binary = await fs.readFile(path.join(mismatch, 'litryn_editor_worker.wasm'));
    binary[binary.length - 1] ^= 1;
    await fs.writeFile(path.join(mismatch, 'litryn_editor_worker.wasm'), binary);
    const manifest = JSON.parse(await fs.readFile(path.join(mismatch, 'manifest.json'), 'utf8'));
    manifest.files['litryn_editor_worker.wasm'] = createHash('sha256').update(binary).digest('hex');
    await fs.writeFile(path.join(mismatch, 'manifest.json'), JSON.stringify(manifest));
    const badApp = await launchBrowserEditor(mismatch);
    try {
        await withEditorBrowser(browser, async (b) => {
            await b.navigate(badApp.url);
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#notice")?.textContent.includes("Browser Wasm asset mismatch")',
                ),
            );
            assert.equal(await b.evaluate('!!document.querySelector(".cm-content")'), false);

            console.log(JSON.stringify({ browser: b.version, assetMismatchRefusal: true }));
        });
    } finally {
        await badApp.close();
    }
} finally {
    await app.close();
    await fs.rm(scratch, { recursive: true, force: true });
}
