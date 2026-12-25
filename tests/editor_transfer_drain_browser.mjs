// Superseded publication transfers drain instead of aborting, while installation
// authority is retired immediately. One obsolete transfer drains beside the newest
// installation; a second keeps the serial owner, so at most two transfers exist.
// Deliberately delayed transfers interleave with real visual input, Undo/Redo and
// a genuine transport failure on either engine route.
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    pause,
    awaitEditorLoaded,
    examplesShown,
} from './editor_browser_driver.mjs';
import { archive } from './editor_archive_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { installExchangeHold } from './editor_exchange_hold.mjs';
const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
check(['native', 'wasm'].includes(route), 'Route is native or wasm');
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
                  (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
              ),
          });
// Test-only transport delay: a slow transfer's request reaches the host at once (while its
// publication is the host's) and its reply reaches the page late. It honors the production
// deadline signal exactly as a real slow fetch would, and never fabricates a response. A typed
// command's exchange ends before the update it carries (editor_exchange_hold.mjs), so every update
// is asked of `update.bin`.
const delayTransport = `(()=>{(${installExchangeHold.toString()})();window.__exchangeUpdate=()=>'drop';const original=window.fetch;const t=window.__transfer={mode:'pass',holds:[],held:0,inflight:0,maxInflight:0,delayed:0};window.fetch=async(...args)=>{if(!String(args[0]).endsWith('/update.bin'))return original(...args);t.inflight++;t.maxInflight=Math.max(t.maxInflight,t.inflight);try{const mode=t.mode;t.mode='pass';if(mode==='error'){t.delayed++;throw TypeError('injected transport failure');}const response=await original(...args);await response.clone().arrayBuffer();if(mode!=='pass'){t.delayed++;const signal=args[1]?.signal;t.held++;try{await new Promise((resolve,reject)=>{t.holds.push(resolve);if(signal?.aborted)reject(signal.reason);signal?.addEventListener('abort',()=>reject(signal.reason),{once:true});});}finally{t.held--;}}return response;}finally{t.inflight--;}};})()`;
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        // Not a wait for the current page: what the page shows, observed.
        const view = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),p=f?.contentWindow?.litrynPreview,caret=f?.contentDocument?.querySelector('[data-native-edit=caret]');return {active:p?.isActive()===true,identity:p?.identity,selection:!!p?.selectionState().nativeSelection,caret:!!caret&&caret.getBoundingClientRect().height>0,notice:document.querySelector(${jsHook('status.notice')}).textContent,staging:f?.contentWindow?.litrynPreviewInstallation?.observe().staging,installations:(window.litrynInstallationObservations||[]).map(i=>({revision:i.revision,outcome:i.outcome,entered:i.entered,transferred:i.transferred,committed:i.committed,finished:i.finished,drained:i.drained})),transfer:{held:window.__transfer?.held,delayed:window.__transfer?.delayed,maxInflight:window.__transfer?.maxInflight}};})()`,
            );
        const ready = async () => {
            let s;
            await b.wait(async () => {
                s = await state();
                const v = await view();
                return (
                    s.preview === 'current' &&
                    v.active &&
                    v.identity.revision === s.revision &&
                    v.identity.publication === s.artifact?.publication &&
                    (await b.evaluate(
                        `document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'`,
                    ))
                );
            });
            return s;
        };
        // The driver polls for 7.5 s; the transport deadline needs a longer bounded wait.
        const waitLong = async (predicate, seconds) => {
            for (const end = Date.now() + seconds * 1000; Date.now() < end; await pause(50))
                if (await predicate()) return;
            throw Error('Long browser condition timed out');
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.disabled&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector, { x: 40, y: 15 });
        };
        // Real Reveal from an exact source position; the offset is only the oracle.
        const reveal = async (offset) => {
            await click('.cm-content');
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${offset}}});v.focus();})()`,
            );
            const s = await state();
            await click(hook('selection.reveal-document'));
            await b.wait(async () => {
                const v = await view();
                return v.active && v.selection && v.caret && v.identity.revision === s.revision;
            });
        };
        const insert = (source, offset, text) =>
            source.slice(0, offset) + text + source.slice(offset);
        const projection = (value) => b.wait(async () => (await state()).projection === value);
        const resetObservations = () => b.evaluate('window.litrynInstallationObservations=[]');

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await openSourcePane(b);
        await ready();
        await b.evaluate('window.confirm=()=>true');
        await click(hook('file.examples'));
        await examplesShown(b);
        const selector = await b.evaluate(
            `(()=>{const rows=[...document.querySelectorAll(${jsHook('examples.list', ' article')})],i=rows.findIndex(r=>r.querySelector('button')?.textContent==='Archive prose');if(i<0)throw Error('Missing Archive prose example');return ${jsHook('examples.list', ' article:nth-child(')}+(i+1)+') button';})()`,
        );
        await click(selector);
        await b.wait(async () => {
            const s = await state();
            return s.projection === archive.source && s.authorized;
        });
        const base = await ready();
        const first = archive.source.indexOf('Mara began with the'),
            second = archive.source.indexOf('For a moment');
        check(first > 0 && second > first, 'Archive positions');
        await b.evaluate(delayTransport);

        const staleTyping = async (expected, message) => {
            const frame = await b.evaluate(
                `(()=>{const r=document.querySelector(${jsHook('preview.frame')}).getBoundingClientRect(),left=Math.max(0,r.left),right=Math.min(innerWidth,r.right),top=Math.max(0,r.top),bottom=Math.min(innerHeight,r.bottom);return{x:(left+right)/2,y:top+(bottom-top)/3};})()`,
            );
            await b.click(frame.x, frame.y);
            await b.type('B');
            await pause(750);
            check((await state()).projection === expected, message);
            // The press waits for an exact page and B waits behind it. Cancel that input
            // before Redo, which must otherwise wait for B while both transfers are held.
            await b.key('Escape');
            await b.wait(async () => /kept in Problems/.test((await view()).notice));
            check((await state()).projection === expected, message);
        };

        // 1. A visual edit's transfer is delayed and superseded by Undo. The obsolete
        // transfer drains detached; the newest installation becomes current without
        // waiting for it, and fresh visual input commits during the drain.
        await reveal(first);
        await resetObservations();
        await b.evaluate("window.__transfer.mode='hold'");
        await b.type('A');
        await projection(insert(archive.source, first, 'A'));
        await b.wait(async () => (await view()).transfer.held === 1);
        await click(hook('edit.undo'));
        await projection(archive.source);
        const undone = await ready();
        let v = await view();
        check(v.transfer.held === 1, 'The obsolete transfer is still held');
        check(
            await b.evaluate(
                `JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).queue.draining===true`,
            ),
            'Diagnostics report the detached drain',
        );
        check(
            v.installations.map((i) => i.outcome).join() === 'cancelled,current',
            'Obsolete installation refused, newest one current: ' + JSON.stringify(v.installations),
        );
        check(
            v.installations[0].committed === undefined && v.installations[0].drained === undefined,
            'The obsolete publication never commits and is still draining',
        );
        check(
            !/could not be shown/.test(v.notice),
            'An obsolete transfer is not a failure: ' + v.notice,
        );
        check(undone.projection === archive.source, 'Undo source exact');
        await reveal(second);
        await b.type('C');
        await projection(insert(archive.source, second, 'C'));
        let s = await ready();
        check(s.cursor === undone.cursor + 1, 'Fresh visual input is one history step');
        await click(hook('edit.undo'));
        await projection(archive.source);
        s = await ready();
        check(s.cursor === undone.cursor, 'Undo restores exact history position');
        await b.evaluate('window.__transfer.holds.shift()()');
        await b.wait(async () => (await view()).installations[0].drained !== undefined);
        v = await view();
        check(
            v.installations[0].outcome === 'cancelled' &&
                v.installations[0].committed === undefined,
            'A drained obsolete result is discarded',
        );
        check(v.active && v.identity.revision === s.revision, 'Current reader kept authority');
        check(v.staging === 0, 'No retained staging candidate');
        check((await state()).projection === archive.source, 'Drain changes no source');
        check(
            await b.evaluate(
                `JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent).queue.draining===false`,
            ),
            'Diagnostics clear after the drain',
        );

        // 2. While one obsolete transfer drains, a second obsolete transfer keeps the
        // owner: the newest installation waits for it, never for a third transfer.
        // Stale pages grant no input authority while every transfer is held.
        await reveal(first);
        await resetObservations();
        await b.evaluate('window.__transfer.maxInflight=0');
        await b.evaluate("window.__transfer.mode='hold'");
        await b.type('F');
        const withF = insert(archive.source, first, 'F');
        await projection(withF);
        await b.wait(async () => (await view()).transfer.held === 1);
        await b.evaluate("window.__transfer.mode='hold'");
        await click(hook('edit.undo'));
        await projection(archive.source);
        await b.wait(async () => (await view()).transfer.held === 2);
        check(!(await view()).active, 'No reader is current while both transfers are held');
        await staleTyping(archive.source, 'Typing on a stale page commits nothing');
        await click(hook('edit.redo'));
        await projection(withF);
        await b.wait(async () => (await view()).installations.length === 3);
        await pause(500);
        v = await view();
        check(
            v.installations[1].outcome === 'pending' &&
                v.installations[2].entered === undefined &&
                v.transfer.held === 2,
            'A second obsolete transfer is not detached: ' + JSON.stringify(v.installations),
        );
        await b.evaluate('window.__transfer.holds.pop()()');
        s = await ready();
        check(s.projection === withF, 'Redo source exact');
        v = await view();
        check(
            v.installations.map((i) => i.outcome).join() === 'cancelled,cancelled,current',
            'Both obsolete installations refused: ' + JSON.stringify(v.installations),
        );
        check(
            v.installations[2].entered >= v.installations[1].finished,
            'The newest installation followed the attached obsolete transfer',
        );
        await b.evaluate('window.__transfer.holds.shift()()');
        await b.wait(async () => (await view()).installations[0].drained !== undefined);
        v = await view();
        check(v.transfer.maxInflight === 2, 'At most two transfers: ' + v.transfer.maxInflight);
        check(v.staging === 0 && !/could not be shown/.test(v.notice), 'Bounded drain is quiet');
        // With the installation settled the shell can show the cancelled input.
        await click(hook('problems.toggle'));
        check(
            await b.evaluate(
                `document.querySelector(${jsHook('problems.unsent-text')}).value==='B'`,
            ),
            'Escape keeps the exact text typed on the stale page',
        );
        await click(hook('problems.unsent-dismiss'));
        await click(hook('problems.toggle'));
        await click(hook('edit.undo'));
        await projection(archive.source);
        await ready();

        // 3. An obsolete transfer that never responds is ended by the production
        // deadline while the newest installation is already current.
        await reveal(first);
        await resetObservations();
        await b.evaluate("window.__transfer.mode='hold'");
        await b.type('D');
        await projection(insert(archive.source, first, 'D'));
        await b.wait(async () => (await view()).transfer.held === 1);
        await click(hook('edit.undo'));
        await projection(archive.source);
        await ready();
        v = await view();
        check(
            v.installations.map((i) => i.outcome).join() === 'cancelled,current' &&
                v.installations[0].drained === undefined,
            'Newest installation current before the deadline: ' + JSON.stringify(v.installations),
        );
        await waitLong(async () => (await view()).installations[0].drained !== undefined, 30);
        v = await view();
        const drained = v.installations[0].drained - v.installations[0].entered;
        check(drained >= 14000 && drained < 20000, 'Bounded drain deadline: ' + drained);
        check(!/could not be shown/.test(v.notice), 'Obsolete deadline is not a failure');
        check(v.staging === 0 && v.transfer.held === 0, 'Nothing retained after the deadline');

        // 4. A genuine transport failure of the current publication stays visible;
        // source acknowledgement and history are independent and Retry does not recommit.
        await reveal(first);
        await resetObservations();
        const before = await state();
        await b.evaluate("window.__transfer.mode='error'");
        await b.type('E');
        await projection(insert(archive.source, first, 'E'));
        try {
            await b.wait(async () =>
                /could not be shown: choose Retry/.test((await view()).notice),
            );
        } catch (error) {
            console.error(
                JSON.stringify({ stage: 'current-transfer-failure', view: await view() }),
            );
            throw error;
        }
        v = await view();
        check(
            v.installations.length === 1 && v.installations[0].outcome === 'failed',
            'Current transport failure is a failed installation',
        );
        check(!v.active, 'Failed transfer installs nothing');
        const failed = await state();
        check(failed.cursor === before.cursor + 1, 'Source commitment survives derived failure');
        await click(hook('preview.retry'));
        const retried = await ready();
        check(
            retried.revision === failed.revision &&
                retried.steps === failed.steps &&
                retried.highWater === failed.highWater,
            'Retry neither recommits nor adds history',
        );
        await click(hook('edit.undo'));
        await projection(archive.source);
        s = await ready();
        check(s.cursor === before.cursor, 'Exact history after transport failure');
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                route,
                browser: b.version,
                detachedDrain: true,
                boundedTransfers: 2,
                visualDuringDrain: true,
                staleTypingCommitted: false,
                deadlineDrainMs: Math.round(drained),
                transportFailureVisible: true,
                retrySameRevision: true,
                sourceExact: true,
                base: base.revision,
            }),
        );
    });
} finally {
    await app.close();
}
