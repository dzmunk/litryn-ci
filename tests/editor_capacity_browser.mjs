// Open-and-edit measurement of the two large workloads through the running editor: a report of over
// a hundred pages and the bundled mixed publication. Every edit must leave exact source and a current
// preview; a refusal is recorded as a refusal, with its diagnostic, never as a timing.
// argv: worker, browser, route (native or wasm), browser assets, output JSONL. Report size: LITRYN_CAPACITY_PARAGRAPHS.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { pause, withEditorBrowser, openSourcePane } from './editor_browser_driver.mjs';
import { processMemory } from './editor_process_memory.mjs';
import { caretAtOffset } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, browser, route, browserAssets, output] = process.argv.slice(2);
const paragraphs = Number(process.env.LITRYN_CAPACITY_PARAGRAPHS || 660);
const samples = 3;
const paragraph = (i) =>
    (
        `Paragraph ${i} of the report sets a measured argument across a few lines of ordinary ` +
        'text, with enough words to wrap, and to give the line breaking a real choice of break ' +
        'points on each line. '
    ).repeat(2);
const report = `\\paginate(r, width: 6in, height: 9in){\n${Array.from({ length: paragraphs }, (_, i) => paragraph(i)).join('\n\n')}\n}\n`;
const directory = temporaryDirectory('litryn-capacity-');
// The record is written beside the output and takes its name only once the run completes: a
// failed run leaves no record, so a rerun writes afresh, and a completed one is never overwritten
// (the link refuses an existing name).
const partial = `${output}.partial`;
const out = await fs.open(partial, 'w');
let complete = false;
const write = (row) => out.write(JSON.stringify(row) + '\n');
const app =
    route === 'wasm'
        ? await launchBrowserEditor(browserAssets)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
const LIMIT_MS = 120000;
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const notice = () =>
            b.evaluate(`document.querySelector(${jsHook('status.notice')})?.textContent||''`);
        const settle = async (test) => {
            const end = Date.now() + LIMIT_MS;
            while (Date.now() < end) {
                const s = await state();
                if (await test(s)) return s;
                await pause(25);
            }
            return null;
        };
        const current = (s) =>
            s.preview === 'current' &&
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;return p?.isActive()===true&&p.identity.publication===${JSON.stringify(s.artifact?.publication)}})()`,
            );
        const measureEdits = async (workload, text) => {
            for (let i = 0; i < samples; i++) {
                const before = await source(),
                    offset = before.indexOf(text) + text.length;
                assert(offset >= text.length);
                await caretAtOffset(b, offset);
                const start = performance.now();
                await b.type('x');
                const expected = before.slice(0, offset) + 'x' + before.slice(offset);
                const acked = await settle(async () => (await source()) === expected);
                const ackMs = performance.now() - start;
                assert(acked, 'source acknowledged');
                const shown = await settle(current);
                assert(shown, `${workload} edit reached a current preview`);
                write({
                    kind: 'edit',
                    workload,
                    sample: i,
                    ackMs,
                    previewMs: shown ? performance.now() - start : null,
                    preview: shown?.preview ?? (await state()).preview,
                    renderStatus: (await state()).renderStatus,
                    notice: await notice(),
                });
            }
        };
        const memory = async (workload) =>
            write({ kind: 'memory', workload, rows: await processMemory().catch(String) });

        await b.navigate(app.url);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
            ),
        );
        await b.evaluate('window.confirm=()=>true');
        await openSourcePane(b);

        const at = path.join(directory, 'report.litryn');
        await fs.writeFile(at, report);
        let start = performance.now();
        await b.files(hook('file.open-input'), [at]);
        const opened = await settle(async (s) => (await source()) === report);
        const shown = opened && (await settle(async (s) => s.preview !== 'stale' && current(s)));
        const state1 = await state();
        write({
            kind: 'open',
            workload: 'report',
            bytes: report.length,
            paragraphs,
            openMs: shown ? performance.now() - start : null,
            preview: state1.preview,
            renderStatus: state1.renderStatus,
            diagnostic: state1.diagnostic,
            notice: await notice(),
            connection: await b.evaluate(
                `document.querySelector(${jsHook('session.state')})?.textContent||''`,
            ),
            state: Object.fromEntries(
                Object.entries(state1).filter(([k, v]) => typeof v !== 'string' || v.length < 200),
            ),
        });
        await memory('report');
        // The native route must hold the report; the browser route's producer heap may refuse it,
        // and then says so without losing the connection or the source.
        if (route === 'native') assert(shown, 'the native route opens the report');
        if (shown) await measureEdits('report', 'Paragraph 300 of the report');
        else assert.notEqual(state1.renderStatus, 0, 'a report not shown is a stated refusal');

        const before = (await state()).document;
        await b.evaluate(`document.querySelector(${jsHook('file.examples')}).click()`);
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        start = performance.now();
        await b.evaluate(
            `[...document.querySelectorAll(${jsHook('examples.list', ' button')})].find((e)=>e.textContent==='Mixed publication and its closure').click()`,
        );
        await b.wait(async () => (await state()).document !== before);
        const mixed = await settle(current);
        assert(mixed, 'the mixed publication opens');
        write({
            kind: 'open',
            workload: 'mixed-publication',
            openMs: mixed ? performance.now() - start : null,
            preview: (await state()).preview,
            renderStatus: (await state()).renderStatus,
            notice: await notice(),
        });
        await memory('mixed-publication');
        await measureEdits('mixed-publication', 'The shingle bars');
        assert(!b.errors.length, JSON.stringify(b.errors));
        write({ kind: 'complete' });
        complete = true;
    });
} finally {
    await out.close();
    if (complete) {
        await fs.link(partial, output);
        await fs.rm(partial);
    }
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
