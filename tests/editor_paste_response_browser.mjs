// Held Ctrl+V, with the same block or different blocks. Use an isolated test display and
// clipboard. See EDITOR_PERFORMANCE, Held paste. Run one case per fresh browser.
// node tests/editor_paste_response_browser.mjs WORKER BROWSER native|wasm repeated|varied|paragraph|plain
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitPublication,
    awaitShownPage,
    clickExample,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { armUsableFrame } from './editor_responsiveness_observation.mjs';

const [worker, browser, route, kind] = process.argv.slice(2);
assert(['native', 'wasm'].includes(route));
assert(['repeated', 'varied', 'paragraph', 'plain'].includes(kind));
const count = 330,
    period = 33;
const example = await fs.readFile('examples/copying.litryn', 'utf8');
const words =
    'Waves break by the shore. We count the birds and read our field notes again beneath the trees.';
const sample = 'Island';
const prefix = (i) =>
    kind === 'repeated' ? sample : sample + ' ' + i + ' ' + 'w'.repeat(1 + (i % 9));
const oneLine = kind === 'paragraph' || kind === 'plain';
const text = sample + ' ' + words + (oneLine ? '' : '\n' + words);
const copied = oneLine ? text : '\\strong{' + sample + '} ' + words + '\n\n' + words;
const clips = Array.from({ length: count }, (_, i) => prefix(i + 1));
const written = (n, after = '') =>
    example.replace(
        'Paste here.',
        'Paste here.' +
            clips
                .slice(0, n)
                .map((id) => copied.replace(sample, id))
                .join('') +
            after,
    );

// Runs in the editor window. The repeated case takes the actual clipboard every time.
// For the varying cases substitute a different identifier in both flavors at event receipt.
// All cases use the browser's real key, paste event, input sink and complete editor pipeline.
function observe(frame, seed, replacements) {
    window.measurement = { keys: [], pastes: [], bad: 0 };
    window.litrynExchangeObservations = [];
    const m = window.measurement,
        w = frame.contentWindow;
    // Keep every receipt's identity and time. Drain the transport log at
    // each press, dropping the bulky layout details before the next one.
    m.records = [];
    m.collect = () => {
        for (const {
            route,
            document,
            revision,
            artifact,
            cursor,
            end,
        } of window.litrynExchangeObservations.splice(0))
            m.records.push({ route, document, revision, artifact, cursor, end });
    };
    const time = (e) => w.performance.timeOrigin + e.timeStamp - performance.timeOrigin;
    w.addEventListener(
        'keydown',
        (e) => {
            if (e.ctrlKey && e.code === 'KeyV') m.keys.push(time(e));
        },
        true,
    );
    w.addEventListener(
        'paste',
        (e) => {
            m.collect();
            const i = m.pastes.length;
            m.pastes.push(time(e));
            const data = e.clipboardData;
            if (!e.isTrusted || e.target.id !== 'litryn-input' || !data) {
                m.bad++;
                return;
            }
            if (!replacements) return;
            const read = data.getData.bind(data);
            Object.defineProperty(data, 'getData', {
                value: (type) => read(type).replaceAll(seed, replacements[i]),
            });
        },
        true,
    );
}

function seedClipboard(plain, rich) {
    const button = document.createElement('button');
    button.id = 'seed-copy';
    button.style.cssText = 'position:fixed;top:0;left:0;z-index:99;width:40px;height:40px';
    const node = document.createElement('span');
    if (rich) node.setAttribute('data-litryn', rich);
    node.textContent = plain;
    button.onclick = () => {
        window.seeded = navigator.clipboard
            .write([
                new ClipboardItem({
                    'text/plain': new Blob([plain], { type: 'text/plain' }),
                    ...(rich && { 'text/html': new Blob([node.outerHTML], { type: 'text/html' }) }),
                }),
            ])
            .then(() => {
                button.remove();
                return true;
            });
    };
    document.body.append(button);
}

const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
              ),
          });
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () => b.evaluate("(async()=>await (await fetch('state')).json())()");
        const matches = (s, expected) => s.source === Buffer.from(expected).toString('base64');
        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await awaitShownPage(b);
        await awaitPublication(b);
        // Opening the bundled fixture replaces the startup document.
        await b.evaluate('window.confirm=()=>true');
        for (const selector of [hook('menu.file'), hook('file.examples')]) {
            await b.reveal(selector);
            await b.clickElement(selector);
        }
        await clickExample(b, 'Copying and pasting');
        await b.wait(async () => matches(await state(), example));
        await awaitPublication(b);
        await b.evaluate(
            `(${seedClipboard})(${JSON.stringify(text)},${JSON.stringify(kind === 'plain' ? null : copied)})`,
        );
        await b.clickElement('#seed-copy');
        assert.equal(await b.evaluate('window.seeded'), true);
        const point = await b.evaluate(`(()=>{
            const f=${frame},r=f.getBoundingClientRect(),p=f.contentDocument.querySelector('svg.page').getBoundingClientRect();
            return [r.left+p.left+p.width*.3,r.top+p.top+p.height*.16];
        })()`);
        await b.click(...point);
        await b.wait(() =>
            b.evaluate(`!!${frame}.contentWindow.litrynPreview.selectionState().nativeSelection`),
        );
        await b.key('End', ['Control']);
        await awaitPublication(b);
        const before = await state();
        const expected = {
            document: before.document,
            beforeRevision: before.revision,
            source: written(count),
        };
        await b.evaluate(
            `(${observe})(${frame},${JSON.stringify(sample)},${kind === 'repeated' ? 'null' : JSON.stringify(clips)})`,
        );
        const start = await b.evaluate(`(${armUsableFrame})(${JSON.stringify(expected)})`);
        await b.repeat('v', count, period, true);
        const received = await b.evaluate(
            '({keys:measurement.keys,pastes:measurement.pastes,bad:measurement.bad})',
        );
        assert.equal(received.keys.length, count, 'key presses');
        assert.equal(received.pastes.length, count, 'paste events');
        assert.equal(received.bad, 0, 'trusted events at the input sink');
        await b.wait(() => b.evaluate('!!measurement.usable'), 4800);
        const after = await state();
        assert(matches(after, expected.source), 'every paste in order');
        assert.equal(after.cursor, before.cursor + count, 'one Undo per paste');
        const { usable, records, overflow } = await b.evaluate(
            `(measurement.collect(),{usable:measurement.usable,
                records:measurement.records,overflow:!!litrynExchangeObservations.overflow})`,
        );
        assert(!usable.overflow && !overflow, 'complete observation');
        // A completion can publish more pages between the usable frame and the state
        // read. Require both exact identities in order among this revision's receipts.
        const renders = records.filter(
            (r) =>
                r.route === 'render' &&
                r.document === after.document &&
                r.revision === after.revision &&
                r.cursor === after.cursor,
        );
        const installed = renders.findIndex(
            (r) =>
                r.end <= usable.at &&
                r.artifact?.publication === usable.identity.publication &&
                r.artifact.generation === usable.identity.generation,
        );
        assert(installed >= 0, 'exact render receipt before usable caret');
        assert.deepEqual(usable.identity, {
            document: after.document,
            revision: after.revision,
            ...renders[installed].artifact,
        });
        assert(
            renders
                .slice(installed)
                .some(
                    (r) =>
                        r.artifact?.publication === after.artifact.publication &&
                        r.artifact.generation === after.artifact.generation,
                ),
            'settled publication at same revision',
        );
        await awaitPublication(b);
        const timing = {
            browser,
            route,
            kind,
            count,
            period,
            dispatchMs: received.keys.at(-1) - start,
            eventMs: received.pastes.at(-1) - start,
            drainMs: usable.at - received.keys.at(-1),
            commands: records.filter((r) => r.route === 'command').length,
            renders: records.filter((r) => r.route === 'render').length,
            graphReads: records.filter((r) => r.route === 'publishing-state').length,
        };
        const check = async (expected) => {
            await b.wait(async () => matches(await state(), expected));
            await awaitPublication(b);
        };
        await b.type('Z');
        await check(written(count, 'Z'));
        await b.key('z', ['Control']);
        await check(expected.source);
        await b.key('z', ['Control']);
        await check(written(count - 1));
        console.log(JSON.stringify(timing));
    });
} finally {
    await app.close?.();
}
