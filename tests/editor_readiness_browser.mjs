// Deterministic transfer/import interleavings around acknowledged Source/Undo.
// Faults affect only derivation; every edit still uses trusted production input.
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    examplesShown,
    downloadCheck,
} from './editor_browser_driver.mjs';
import { installAdoptionObservation } from './editor_adoption_observation.mjs';
import { archive } from './editor_archive_fixture.mjs';
import { atStoryEnd, caretToStoryEnd } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { installExchangeHold } from './editor_exchange_hold.mjs';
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
            b
                .wait(() =>
                    b.evaluate(
                        `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)}&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                    ),
                )
                .catch(async (error) => {
                    console.error(
                        JSON.stringify({
                            stage: 'current-frame',
                            revision: app.snapshot().revision,
                            artifact: app.snapshot().artifact,
                            // Not a wait for the current page: what the page showed, reported.
                            view: await b.evaluate(
                                `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return {active:p?.isActive(),identity:p?.identity,notice:document.querySelector(${jsHook('status.notice')}).textContent,diagnostics:document.querySelector(${jsHook('problems.diagnostics')}).textContent.slice(0,12000)};})()`,
                            ),
                        }),
                    );
                    throw error;
                });
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)}),r=e?.getBoundingClientRect();return e&&!e.disabled&&r.width>0&&r.height>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        await ready();
        await b.evaluate('window.confirm=()=>true');
        await click(hook('file.examples'));
        await examplesShown(b);
        const archiveSelector = await b.evaluate(
            `(()=>{const rows=[...document.querySelectorAll(${jsHook('examples.list', ' article')})],matches=rows.map((r,i)=>({button:r.querySelector('button'),index:i})).filter(r=>r.button?.textContent==='Archive prose');if(matches.length!==1)throw Error('Expected one Archive prose example');return ${jsHook('examples.list', ' article:nth-child(')}+(matches[0].index+1)+') button';})()`,
        );
        await click(archiveSelector);
        await b.wait(
            () => app.snapshot().projection === archive.source && app.snapshot().authorized,
        );
        await ready();
        if (process.env.LITRYN_TEST_ADOPTION_OBSERVE === '1')
            await b.evaluate(`(${installAdoptionObservation.toString()})()`);
        await b.evaluate(
            `(()=>{(${installExchangeHold.toString()})();window.__exchangeUpdate=()=>'drop';const original=window.fetch;window.__releaseFetch=null;let held=false;window.fetch=async(...args)=>{const response=await original(...args);if(!held&&String(args[0]).endsWith('/update.bin')){held=true;await new Promise(resolve=>window.__releaseFetch=resolve);}return response;};window.__restoreFetch=()=>{window.__exchangeUpdate=null;window.fetch=original;};})()`,
        );
        await click(hook('source.editor'));
        await caretToStoryEnd(b, archive.source);
        await b.type('S');
        await b.wait(() => app.snapshot().projection === atStoryEnd(archive.source, 'S'));
        await b.wait(() => b.evaluate('!!window.__releaseFetch'));
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().projection === archive.source);
        // The ordered installation chain cannot adopt the superseded response. Release
        // the retained response and require progress through the queued current one.
        await b.evaluate(
            '(()=>{window.__releaseFetch();window.__restoreFetch();delete window.__releaseFetch;delete window.__restoreFetch;})()',
        );
        await ready();
        const restored = app.snapshot().revision;
        // Import rejection is a visible terminal derived failure. Retry must not add
        // another history entry or submit the accepted source edit a second time.
        await b.evaluate(
            `(()=>{const host=window.litrynEditorFrame,original=host.createInspectionEngine;host.createInspectionEngine=async()=>{throw Error('injected reader import failure');};window.__restoreEngine=()=>host.createInspectionEngine=original;})()`,
        );
        await click(hook('source.editor'));
        await caretToStoryEnd(b, archive.source);
        await b.type('S');
        await b.wait(() => app.snapshot().projection === atStoryEnd(archive.source, 'S'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('status.notice')}).textContent.startsWith('The pages could not be shown')&&JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).timing.publication?.error?.includes('injected reader import failure')&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'`,
            ),
        );
        const before = {
            revision: app.snapshot().revision,
            steps: app.snapshot().steps,
            highWater: app.snapshot().highWater,
        };
        // Not a wait for the current page: what the page showed, reported.
        const failure = await b.evaluate(
            `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return {active:p.isActive(),publication:d.timing.publication,queue:d.queue};})()`,
        );
        check(
            !failure.active && failure.publication.phase === 'failed',
            'Failure is terminal and old paint is inert',
        );
        await b.evaluate('(()=>{window.__restoreEngine();delete window.__restoreEngine;})()');
        await click(hook('preview.retry'));
        await ready();
        check(
            app.snapshot().revision === before.revision &&
                app.snapshot().steps === before.steps &&
                app.snapshot().highWater === before.highWater,
            'Retry neither recommits nor adds history',
        );
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().projection === archive.source);
        await ready();
        const downloads = new Set(await fs.readdir(b.downloadDir));
        await click(
            (await b.evaluate(`document.querySelector(${jsHook('file.download-source')}).hidden`))
                ? hook('file.save-source')
                : hook('file.download-source'),
        );
        const whole = downloadCheck(
            b.downloadDir,
            downloads,
            '.litryn',
            Buffer.byteLength(archive.source),
        );
        let file;
        await b.wait(async () => !!(file = await whole()));
        check(
            (await fs.readFile(file, 'utf8')) === archive.source,
            'Archive download preserves all supplied bytes',
        );
        await b.files(hook('file.open-input'), [file]);
        await b.wait(() => app.snapshot().projection === archive.source && !app.snapshot().trusted);
        if (!app.snapshot().authorized) await click(hook('scripts.trust'));
        await b.wait(() => app.snapshot().authorized);
        await ready();
        await b.screenshot(`/tmp/litryn-update-archive-${b.firefox ? 'firefox' : 'chrome'}.png`);
        // The injected failure is the editor's own fault: its detail goes to the console, once.
        const errors = b.errors.filter(
            (e) => !JSON.stringify(e).includes('injected reader import'),
        );
        check(!errors.length, JSON.stringify(errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                archive: archive.sha256,
                restoredRevision: restored,
                delayedCancelledTransfer: true,
                failedImport: failure,
                retrySameRevision: true,
                undoSourceExact: true,
                example: true,
                downloadReopenExact: true,
                currentFrame: true,
                osIme: 'UNRUN',
            }),
        );
        if (process.env.LITRYN_TEST_ADOPTION_OBSERVE === '1') {
            const r = await b.evaluate('adoptionObservation.read()');
            for (const outcome of ['cancelled', 'failed', 'current'])
                check(
                    r.installations.some((x) => x.outcome === outcome),
                    'Observed ' + outcome + ' independently',
                );
            console.log(JSON.stringify({ adoptionControls: r }));
        }
    });
} finally {
    await app.close();
}
