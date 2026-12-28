import {
    chooseValue,
    compositionAt,
    compositionReady,
    examplesShown,
    openComposition,
    openSourcePane,
} from './editor_browser_driver.mjs';
import { headingJourney } from './editor_heading_journey.mjs';
// The production controllers with a browser-owned C session, no edit server.
import { recoveryStorageControls } from './editor_recovery_browser_controls.mjs';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { writeServedForm } from '../apps/editor/served_form.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { redactBrowserText } from './editor_browser_diagnostics.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import { atStoryEnd, caretToStoryEnd, storySource } from './story_fixture.mjs';
import { fieldControl, hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

// Each navigation redirects once to a page of its own token (apps/editor/browser/start.mjs).
// While the old document goes away an evaluation can lose its page. Only this probe retries it.
const waitForRedirect = (b, from, selector) =>
    b.wait(async () => {
        try {
            return await b.evaluate(
                `location.href!==${JSON.stringify(from)}&&!!document.querySelector(${JSON.stringify(selector)})`,
            );
        } catch {
            return false;
        }
    });

const [assets, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchBrowserEditor(assets),
    scratch = temporaryDirectory('litryn-local-browser-');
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
                    `(async()=>{const s=await(await fetch('state')).json(),f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const landed = (from) => waitForRedirect(b, from, '.cm-content');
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
            await landed(app.url);
            await ready();
            mark('live-startup');
            // The browser-owned engine starts the blank starter's empty story on its canvas with
            // one composition.
            const live = await state();
            assert(live.trusted);
            assert.equal(live.compositionView, 'Publication');
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane`,
                ),
                'closed',
            );
            // The supplied starter is unsaved; accept replacing it only for this step.
            await b.evaluate(
                '(()=>{window.liveConfirm=window.confirm;window.confirm=()=>true;return true;})()',
            );
            await click(hook('file.new'));
            await click(hook('new.create'));
            await b.wait(async () => (await state()).document !== live.document);
            await b.evaluate(
                '(()=>{window.confirm=window.liveConfirm;delete window.liveConfirm;return true;})()',
            );
            await ready();
            assert.equal((await state()).source, live.source);
            await openSourcePane(b);
            assert.equal(
                await b.evaluate(
                    `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane`,
                ),
                'open',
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
            assert(starter.projection.includes(storySource('', '')));
            // F6 alternates Source and the page; New left the page active, so cycle
            // until the native page holds focus with its blank-paragraph caret.
            for (let i = 0; i < 2; i++) {
                await b.key('F6');
                if (
                    await b.evaluate(
                        `document.activeElement?.matches(${jsHook('preview.frame')})&&!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                    )
                )
                    break;
            }
            await b.type('Local');
            await b.wait(async () => (await state()).projection.includes('{\nLocal\n}'));
            await ready();
            assert(
                await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection`,
                ),
            );
            let typed = await state();
            assert(typed.cursor > 0);
            while ((await state()).cursor > 0) {
                const before = await state();
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).cursor === before.cursor - 1);
                await ready();
            }
            assert.equal((await state()).source, starter.source);
            while ((await state()).cursor < typed.cursor) {
                const before = await state();
                await click(hook('edit.redo'));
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
            await click(hook('format.strong'));
            await projection(inStory('Hello \\strong{world}.'));
            const formatted = await state();
            await click(hook('edit.undo'));
            await projection(inStory('Hello world.'));
            await click(hook('edit.redo'));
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
            await click(hook('edit.undo'));
            await projection(atStoryEnd(formatted.projection, 'X'));
            await click(hook('edit.redo'));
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
            await b.files(hook('file.open-input'), [filename]);
            await b.wait(async () => !(await state()).trusted);
            assert.equal((await state()).source, bytes.toString('base64'));
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            await openComposition(b);
            const beforeSetting = await state();
            await compositionAt(b, `${beforeSetting.document}:${beforeSetting.revision}`);
            const hyphenation = fieldControl('typography.hyphenation');
            await compositionReady(b, hyphenation);
            await chooseValue(b, hyphenation, '0');
            await b.wait(async () => (await state()).revision !== beforeSetting.revision);
            await ready();
            assert.equal((await state()).cursor, beforeSetting.cursor + 1);
            assert((await state()).projection.includes('hyphenate: false'));
            await click(hook('properties.toggle'));
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === bytes.toString('base64'));
            await ready();
            await click(hook('file.save-source'));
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
                    (await b.evaluate(`!document.querySelector(${jsHook('file.open')}).disabled`)),
            );
            await b.files(hook('file.open-input'), [path.join(b.downloadDir, 'Exact.litryn')]);
            await b.wait(async () => (await state()).document !== beforeSetting.document);
            assert.equal((await state()).source, bytes.toString('base64'));
            assert(!(await state()).trusted);
            await b.files(hook('file.open-input'), [
                path.resolve('examples/editor-authority.litryn'),
            ]);
            await b.wait(async () => (await state()).name === 'editor-authority.litryn');
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            const snapshot = await b.evaluate(
                `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return ${snapshotExpression('w')};})()`,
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
            // The new Lua bytes require trust. The forbidden escape is refused at the call,
            // whose exact text stays on the page (LANGUAGE, Problems and their stand-ins).
            await b.wait(async () => (await state()).projection === bad);
            await b.wait(async () => !(await state()).authorized);
            await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            const refused = await state();
            assert.equal(refused.projection, bad);
            assert.equal(Buffer.from(refused.source, 'base64').toString(), bad);
            assert.equal(refused.documentOutcome, 0);
            const call = String.raw`\x`;
            const from = bad.lastIndexOf(call);
            assert.deepEqual(
                refused.problems.map(({ code, from, to }) => ({ code, from, to })),
                [{ code: 3199, from, to: from + call.length }],
            );
            assert.match(refused.problems[0].note, /portable Lua 5\.1/);
            assert.deepEqual(
                await b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().paragraphs`,
                ),
                [call],
            );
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
            await click(hook('file.new'));
            await click(hook('new.create'));
            await b.wait(async () => (await state()).document !== beforeRestart.document);
            await ready();
            assert.equal((await state()).source, starter.source);
            mark('local-checkpoint');
            await click(hook('recovery.item'));
            await click(hook('recovery.enabled'));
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
            await b.files(hook('file.open-input'), [recoveryFile]);
            await b.wait(async () => (await state()).source === recoveryBytes.toString('base64'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('recovery.status')}).textContent.startsWith("Recovery checkpoint")`,
                ),
            );
            const beforeCheckpoint = await state();
            assert(!beforeCheckpoint.trusted);
            assert(!beforeCheckpoint.saved);
            assert(!beforeCheckpoint.exported);
            // The status reports the checkpoint before the list, refreshed after it, shows it.
            const recoveryRow =
                'Array.from(document.querySelectorAll("[data-recovery-id]")).find(e=>e.textContent.startsWith("Recovery.litryn"))';
            await b.wait(() => b.evaluate(`!!${recoveryRow}`));
            const recordId = await b.evaluate(`${recoveryRow}.dataset.recoveryId`);
            // A second tab uses the same origin/store but owns a different record.
            assert(await b.evaluate('!!(window.recoveryOther=window.open(location.href))'));
            try {
                await b.wait(() =>
                    b.evaluate(
                        `!!window.recoveryOther?.document.querySelector(".cm-content") && !!recoveryOther.document.querySelector(${jsHook('recovery.item')})`,
                    ),
                );
                // Its panel loads when its item first opens it.
                await b.evaluate(
                    `recoveryOther.document.querySelector(${jsHook('recovery.item')}).click()`,
                );
                await b.wait(() =>
                    b.evaluate(
                        `!!recoveryOther.document.querySelector(${jsHook('recovery.enabled')})`,
                    ),
                );
                await b.evaluate(
                    `(()=>{const e=recoveryOther.document.querySelector(${jsHook('recovery.enabled')});e.checked=true;e.dispatchEvent(new recoveryOther.Event("change"));})()`,
                );
                await b.wait(() =>
                    b.evaluate(
                        `recoveryOther.document.querySelector(${jsHook('recovery.status')}).textContent.startsWith("Recovery checkpoint")`,
                    ),
                );
                await click(hook('recovery.refresh'));
                await b.wait(() =>
                    b.evaluate('document.querySelectorAll("[data-recovery-id]").length===3'),
                );
                assert.equal((await state()).source, recoveryBytes.toString('base64'));
            } finally {
                await b.evaluate('recoveryOther.close()');
            }
            const oldUrl = await b.evaluate('location.href');
            await b.navigate(oldUrl, { acceptBeforeUnload: true });
            await landed(oldUrl);
            await ready();
            await b.evaluate('window.confirm=()=>true');
            await click(hook('recovery.item'));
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
            await click(hook('recovery.item'));
            // A document with nothing to execute composes without an authorization grant.
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            try {
                await ready();
            } catch (error) {
                console.error(
                    JSON.stringify({
                        recoveryState: await state(),
                        notice: await b.evaluate(
                            `document.querySelector(${jsHook('status.notice')}).textContent`,
                        ),
                    }),
                );
                throw error;
            }
            // A reloaded page started on the canvas; open the source pane to edit source.
            await openSourcePane(b);
            await click('.cm-content');
            await caretToStoryEnd(b, recoveryBytes.toString());
            await b.type('Z');
            await b.wait(async () => /Z\r?\n\}/.test((await state()).projection));
            await ready();
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).source === recoveryBytes.toString('base64'));
            await ready();
            // Checkpointing keeps exact source with a problem in it: a call at the file root,
            // which stands in left out (LANGUAGE "Problems and their stand-ins"), so the page stays
            // current with the problem listed. Source repair is ordinary Undo.
            await click(hook('recovery.item'));
            await click(hook('recovery.enabled'));
            await click(hook('recovery.item'));
            await click('.cm-content');
            await b.key('End', ['Control']);
            await b.type('\\notRegistered{}');
            await b.wait(async () => (await state()).projection.endsWith('\\notRegistered{}'));
            await b.wait(async () => {
                const now = await state();
                return now.preview === 'current' && now.problems.some((p) => p.code < 4000);
            });
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('recovery.status')}).textContent.startsWith("Recovery checkpoint")`,
                ),
            );
            const withProblem = await state();
            assert(withProblem.authorized);
            assert(!withProblem.saved);
            for (let remaining = withProblem.cursor; remaining > 0; ) {
                await click(hook('edit.undo'));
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
            mark('library-recovery');
            // The next complete checkpoint; on a timeout, the status that stood instead.
            const persisted = async () => {
                try {
                    await b.wait(() =>
                        b.evaluate(
                            `document.querySelector(${jsHook('recovery.status')}).textContent==='Recovery checkpoint kept in this browser. It is not a saved file.'`,
                        ),
                    );
                } catch (error) {
                    throw Error(
                        `${error.message}: recovery status ${JSON.stringify(await b.evaluate(`document.querySelector(${jsHook('recovery.status')}).textContent`))}`,
                    );
                }
            };
            // A library edited through Dependencies is kept by the checkpoint with the document's
            // other files, and a restore after a reload returns its edited bytes as the library.
            const recoveryOn = () =>
                b.evaluate(`document.querySelector(${jsHook('recovery.enabled')}).checked`);
            await click(hook('file.examples'));
            await examplesShown(b);
            await b.evaluate(
                `[...document.querySelectorAll(${jsHook('examples.list', ' button')})].find(e=>e.textContent==='House style: report').click()`,
            );
            await b.wait(async () => (await state()).name === 'House report.litryn');
            await ready();
            const house = await state();
            if (!(await recoveryOn())) {
                await click(hook('recovery.item'));
                await click(hook('recovery.enabled'));
                await click(hook('recovery.item'));
            }
            const dependency = (label) =>
                `[...document.querySelectorAll(${jsHook('dependencies.list', ' button')})].find(e=>e.textContent===${JSON.stringify(label)})`;
            const libraryText = async () => {
                await click(hook('file.dependencies'));
                await b.wait(() => b.evaluate(`!!${dependency('Edit')}`));
                await b.evaluate(`${dependency('Edit')}.click()`);
                await b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('dependencies.text')}).value.includes('font-size:')`,
                    ),
                );
                return b.evaluate(`document.querySelector(${jsHook('dependencies.text')}).value`);
            };
            assert.match(await libraryText(), /font-size: 11pt/);
            // The status is cleared first, so the next complete checkpoint is the edited files'.
            await b.evaluate(`document.querySelector(${jsHook('recovery.status')}).textContent=''`);
            await b.evaluate(
                `(()=>{const t=document.querySelector(${jsHook('dependencies.text')});t.value=t.value.replace('font-size: 11pt','font-size: 16pt');document.querySelector(${jsHook('dependencies.editor')}).requestSubmit();})()`,
            );
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('dependencies.message')}).textContent.startsWith('Applied')`,
                ),
            );
            await click(hook('dependencies.close'));
            await ready();
            await persisted();
            const houseRow =
                'Array.from(document.querySelectorAll("[data-recovery-id]")).find(e=>e.textContent.startsWith("House report.litryn — checkpoint with files"))';
            await click(hook('recovery.item'));
            await click(hook('recovery.refresh'));
            // The list is drawn again as checkpoints land: the id is read where the row is found.
            let houseId = '';
            await b.wait(
                async () =>
                    (houseId = await b.evaluate(`${houseRow}?.dataset.recoveryId ?? ''`)) !== '',
            );
            const houseUrl = await b.evaluate('location.href');
            await b.navigate(houseUrl, { acceptBeforeUnload: true });
            await landed(houseUrl);
            await ready();
            await b.evaluate('window.confirm=()=>true');
            await click(hook('recovery.item'));
            await b.wait(() =>
                b.evaluate(`!!document.querySelector('[data-recovery-id="${houseId}"] button')`),
            );
            await click(`[data-recovery-id="${houseId}"] button`);
            await b.wait(async () => (await state()).source === house.source);
            await click(hook('recovery.item'));
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            assert.match(await libraryText(), /font-size: 16pt/);
            await click(hook('dependencies.cancel'));

            // The library in its own session (EDITOR_APP "Library sessions"): its checkpoint keeps
            // the library as the document, the report among its files and the book context, so a
            // restore after a reload is the library session again, Back to document its way back.
            mark('library-session-recovery');
            const libraryContext = { main: 'main.litryn', path: 'styles/house.litryn' };
            const ownSource = async () => Buffer.from((await state()).source, 'base64').toString();
            await b.wait(() => b.evaluate(`!!${dependency('Open in Source')}`));
            await b.evaluate(`${dependency('Open in Source')}.click()`);
            await b.wait(async () => (await state()).book?.path === libraryContext.path);
            assert.deepEqual((await state()).book, libraryContext);
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            assert.match(await ownSource(), /font-size: 16pt/);
            // Recovery is off again after the reload above: on, as at the stage's start.
            if (!(await recoveryOn())) {
                await click(hook('recovery.item'));
                await click(hook('recovery.enabled'));
                await click(hook('recovery.item'));
            }
            await b.evaluate(`document.querySelector(${jsHook('recovery.status')}).textContent=''`);
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;const at=v.state.doc.toString().indexOf('font-size: 16pt');v.dispatch({changes:{from:at+11,to:at+13,insert:'18'},userEvent:'input.type'})})()`,
            );
            await b.wait(async () => (await ownSource()).includes('font-size: 18pt'));
            await ready();
            await persisted();
            const libraryRow =
                'Array.from(document.querySelectorAll("[data-recovery-id]")).find(e=>e.textContent.startsWith("house.litryn — checkpoint with files"))';
            await click(hook('recovery.item'));
            await click(hook('recovery.refresh'));
            // The list is drawn again as checkpoints land: the id is read where the row is found.
            let libraryId = '';
            await b.wait(
                async () =>
                    (libraryId = await b.evaluate(`${libraryRow}?.dataset.recoveryId ?? ''`)) !==
                    '',
            );
            const libraryUrl = await b.evaluate('location.href');
            await b.navigate(libraryUrl, { acceptBeforeUnload: true });
            await landed(libraryUrl);
            await ready();
            await b.evaluate('window.confirm=()=>true');
            await click(hook('recovery.item'));
            await b.wait(() =>
                b.evaluate(`!!document.querySelector('[data-recovery-id="${libraryId}"] button')`),
            );
            await click(`[data-recovery-id="${libraryId}"] button`);
            await b.wait(async () => (await ownSource()).includes('font-size: 18pt'));
            await click(hook('recovery.item'));
            assert.deepEqual((await state()).book, libraryContext);
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            await click(hook('file.dependencies'));
            await b.wait(() => b.evaluate(`!!${dependency('Back to document')}`));
            await b.evaluate(`${dependency('Back to document')}.click()`);
            await b.wait(async () => (await state()).source === house.source);
            assert.equal((await state()).book ?? null, null);
            if (!(await state()).authorized) await click(hook('scripts.trust'));
            await b.wait(async () => (await state()).authorized);
            await ready();
            assert.match(await libraryText(), /font-size: 18pt/);
            await click(hook('dependencies.cancel'));
            await click(hook('dependencies.close'));
            await openSourcePane(b);
            mark('native-heading');
            await headingJourney(b, state, click, ready);
            // The engine fetches the release's maths face when a document first holds maths (it
            // is not among the files a start loads): the formula is set, with no problem.
            mark('maths-face-on-first-use');
            await replace('Lead \\(a^2 + b^2 = c^2\\) tail.');
            await ready();
            assert.deepEqual((await state()).problems, []);
            assert.equal(b.errors.length, 0, JSON.stringify(b.errors));
            // Once the service worker holds the whole release, the app starts with no server.
            mark('offline-start');
            assert(
                await b.evaluate(`new Promise((resolve) => {
                    navigator.serviceWorker.addEventListener('message', (event) => {
                        if (event.data?.kind === 'litryn-filled') resolve(true);
                    });
                    navigator.serviceWorker.controller.postMessage({ kind: 'litryn-fill' });
                })`),
            );
            await app.close();
            // The maths document is unsaved: leave it.
            await b.navigate(app.url, { acceptBeforeUnload: true });
            await landed(app.url);
            await ready();
            assert.equal((await state()).source, starter.source);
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
                    mathsFaceOnFirstUse: true,
                    offlineStart: true,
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
    // A coherent release of those files: hashed copies, compressed copies and its service worker.
    await writeServedForm(mismatch, process.cwd(), manifest);
    const badApp = await launchBrowserEditor(mismatch);
    try {
        await withEditorBrowser(browser, async (b) => {
            await b.navigate(badApp.url);
            await waitForRedirect(b, badApp.url, hook('status.notice'));
            // The person reads it: the shell shows, and its message line says it.
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const n=document.querySelector(${jsHook('status.notice')});return !document.documentElement.hasAttribute('data-starting')&&!!n?.checkVisibility()&&n.textContent==="This copy of the editor is damaged or incomplete, so it cannot start. Reload the page to fetch it again."})()`,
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
