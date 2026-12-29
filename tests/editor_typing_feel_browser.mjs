// How typing feels on the page (EDITOR_APP "The caret"): a letter key held for two seconds at a
// keyboard's autorepeat (a press every 33 ms), then Backspace held as long, after a page's first
// word: alone in its paragraph, in a short document and in one of over a hundred pages, and in a
// paragraph of two pages of EB Garamond, whose letters join, before a hundred more. Every animation
// frame it records where the page's caret is drawn and how opaque it is, and every key's press, and
// measures:
//
// - each key's latency to the caret: from the key's press to the first frame whose caret stands
//   at (or past) the place that key puts it;
// - the editor's own time before the engine hears of a key: ten single keys, each once the page
//   is idle again, from the key's press to the start of the command request it sends (the native
//   route's `command` fetch; reported, not budgeted);
// - the frames' intervals, and the long ones (over 50 ms);
// - that the caret only ever moves with the typing (never back against it), is drawn in every
//   frame, and is solid while the keys repeat and for 500 ms after the last;
// - that no key is lost (the text holds every letter, and Backspace removes them all);
// - that one Undo restores each burst whole: the deletions, then the letters.
//
// The latencies and long frames are held to budgets in apps/editor/typing-budget.json, as the
// load's are (tests/editor_load_browser.mjs): `--write` lowers a budget to the measured number
// with headroom (twice it, and at least 100 ms more, for times; twice and five more for long
// frames) and adds missing ones; it never raises one, so a raise is a visible edit by hand.
//
//   node tests/editor_typing_feel_browser.mjs <worker> <browser> [native|wasm] [--write]
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    withEditorBrowser,
    check,
    pause,
    openSourcePane,
    closeSourcePane,
    sourceTextPoint,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { joinedParagraph } from './editor_prose_fixtures.mjs';

const args = process.argv.slice(2).filter((arg) => !arg.startsWith('--'));
const write = process.argv.includes('--write');
const [worker, browser = 'google-chrome', route = 'native'] = args;
const budgetFile = path.join(
    path.dirname(fileURLToPath(import.meta.url)),
    '../apps/editor/typing-budget.json',
);
const lane = `${route}-${/firefox/.test(browser) ? 'firefox' : 'chrome'}`;
const KEYS = 60; // Two seconds of autorepeat.
const REPEAT_MS = 33;

const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
              inspectionAssets:
                  process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });

const paragraph = (i) =>
    (
        `Paragraph ${i} of the report sets a measured argument across a few lines of ordinary ` +
        'text, with enough words to wrap, and to give the line breaking a real choice of break ' +
        'points on each line. '
    ).repeat(2);
const documentOf = (style, first, texts) =>
    `\\style(body,${style},font-size:11pt,language:"en-us")\n` +
    '\\document(style:body)\n' +
    '\\paginate(text,width:8.5in,height:11in,margin:(top:1in,bottom:1in,left:1in,right:1in)){\n' +
    [first, ...texts].join('\n\n') +
    '\n}\n';
const plain = (paragraphs) =>
    documentOf(
        'font-family:"Tinos"',
        'Notes:',
        Array.from({ length: paragraphs }, (_, i) => paragraph(i)),
    );
const documents = {
    short: plain(2),
    long: plain(700),
    joined: documentOf(
        'font-family:"EB Garamond",align:justify,hyphenate:true,protrusion:true',
        `Notes: ${Array(24).fill(joinedParagraph).join(' ')}`,
        Array.from({ length: 1300 }, (_, i) => `Paragraph ${i}. ${joinedParagraph}`),
    ),
};

// Records each frame's caret and each key's press, in milliseconds since the epoch so the
// editor's and the page's clocks agree. `__feel.key` names the key counted.
const RECORD = `(()=>{
    const frame = () => document.querySelector(${jsHook('preview.frame')});
    const feel = { key: '', keys: [], samples: [], posts: [], on: true };
    window.__feel = feel;
    new PerformanceObserver((list) => {
        for (const e of list.getEntries())
            if (feel.on && e.name.endsWith('/command'))
                feel.posts.push({ start: performance.timeOrigin + e.startTime, end: performance.timeOrigin + e.responseEnd });
    }).observe({ type: 'resource', buffered: false });
    const seen = new WeakSet();
    const watch = (w) => {
        if (!w || seen.has(w)) return;
        seen.add(w);
        w.addEventListener('keydown', (e) => {
            if (e.key === feel.key) feel.keys.push(w.performance.timeOrigin + e.timeStamp);
        }, true);
    };
    watch(window);
    const tick = (t) => {
        if (!feel.on) return;
        const w = frame()?.contentWindow;
        watch(w);
        const c = w?.litrynCaret?.state();
        const el = w?.document.querySelector('[data-native-edit=caret-layer]');
        feel.samples.push({
            t: performance.timeOrigin + t,
            x: c ? c.x : null,
            o: c && el ? Number(w.getComputedStyle(el).opacity) : 0,
        });
        requestAnimationFrame(tick);
    };
    requestAnimationFrame(tick);
})()`;

const quantile = (values, q) => {
    const sorted = [...values].sort((a, b) => a - b);
    return sorted.length ? sorted[Math.min(sorted.length - 1, Math.floor(q * sorted.length))] : NaN;
};
const round = (v) => Math.round(v * 10) / 10;

/** One burst's measures, from its keys and the frames from its first key to `end`. Its keys are
 * the first KEYS presses after `start`, the ones the burst sent, in order: Firefox's WebDriver BiDi
 * now and then delivers one more trusted keydown after a burst (not repeating, the better part of
 * a second after its last press), which no key of the burst sent, and which is reported as
 * `extra`. */
function measure(feel, start, end, forward) {
    const pressed = feel.keys.filter((t) => t >= start && t <= end);
    const keys = pressed.slice(0, KEYS);
    const before = feel.samples.filter((s) => s.t < keys[0] && s.x !== null).at(-1);
    const frames = feel.samples.filter((s) => s.t >= keys[0] && s.t <= end);
    const drawn = frames.filter((s) => s.x !== null);
    const x0 = before.x,
        x1 = drawn.at(-1).x;
    // One key's step along the line: the typed letters are one glyph each, of one width.
    const step = (x1 - x0) / KEYS;
    const latencies = keys.map((t, i) => {
        const goal = x0 + (i + 0.5) * step;
        const at = frames.find(
            (s) => s.t >= t && s.x !== null && (forward ? s.x >= goal : s.x <= goal),
        );
        return at ? at.t - t : Infinity;
    });
    let reach = x0,
        backward = 0;
    for (const s of drawn) {
        if (forward ? s.x < reach - 0.5 : s.x > reach + 0.5) backward++;
        reach = forward ? Math.max(reach, s.x) : Math.min(reach, s.x);
    }
    const intervals = frames.slice(1).map((s, i) => s.t - frames[i].t);
    const solidUntil = keys.at(-1) + 500;
    return {
        keys: keys.length,
        extra: pressed.length - keys.length,
        stepPx: round(step),
        latencyP50Ms: round(quantile(latencies, 0.5)),
        latencyP95Ms: round(quantile(latencies, 0.95)),
        latencyMaxMs: round(Math.max(...latencies)),
        frameP50Ms: round(quantile(intervals, 0.5)),
        frameP95Ms: round(quantile(intervals, 0.95)),
        frameMaxMs: round(Math.max(...intervals)),
        longFrames: intervals.filter((d) => d > 50).length,
        backward,
        hidden: frames.length - drawn.length,
        faded: frames.filter((s) => s.t <= solidUntil && s.o < 0.99).length,
    };
}

/** Isolated keys' time to their request: from each key to the first request after it. */
function toPost(feel, start, end) {
    const keys = feel.keys.filter((t) => t >= start && t <= end);
    const delays = keys
        .map((t) => feel.posts.find((p) => p.start >= t)?.start - t)
        .filter((d) => Number.isFinite(d) && d < 500);
    return {
        keys: keys.length,
        requests: delays.length,
        keyToPostP50Ms: delays.length ? round(quantile(delays, 0.5)) : null,
        keyToPostMaxMs: delays.length ? round(Math.max(...delays)) : null,
    };
}

const measured = {};
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await b.evaluate('window.confirm=()=>true');
        let last = '';
        const read = async () => {
            const s = await b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
            last = Buffer.from(s.source, 'base64').toString();
            return { source: last, preview: s.preview, artifact: s.artifact };
        };
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        // Shown current with `text` (a long document may take longer than the driver's wait).
        const shows = async (text) => {
            const end = Date.now() + 120000;
            while (Date.now() < end) {
                try {
                    const s = await read();
                    if (
                        s.source === text &&
                        s.preview === 'current' &&
                        (await b.evaluate(
                            `(()=>{const p=${frame}.contentWindow.litrynPreview;return p?.isActive()===true&&p.identity.publication===${JSON.stringify(s.artifact?.publication)}})()`,
                        ))
                    )
                        return;
                } catch {
                    /* Read again. */
                }
                await pause(25);
            }
            throw Error('not shown');
        };
        const undo = async () => {
            await b.reveal(hook('edit.undo'));
            await b.clickElement(hook('edit.undo'));
        };
        const now = () => b.evaluate('performance.timeOrigin+performance.now()');
        for (const [name, source] of Object.entries(documents)) {
            stage = `${name}: open`;
            const file = path.join(b.downloadDir, `typing-feel-${name}.litryn`);
            fs.writeFileSync(file, source);
            await b.files(hook('file.open-input'), [file]);
            await shows(source);

            stage = `${name}: the caret after "Notes:" on the page`;
            await openSourcePane(b);
            await b.clickAt(sourceTextPoint('Notes:', 5, true));
            await b.reveal(hook('selection.reveal-document'));
            await b.clickElement(hook('selection.reveal-document'));
            await b.wait(() =>
                b.evaluate(
                    `!!${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection`,
                ),
            );
            await closeSourcePane(b);
            await b.wait(() => b.evaluate(`!!${frame}.contentWindow.litrynCaret?.state()`));
            await b.evaluate(RECORD);
            await pause(300);

            stage = `${name}: a letter held`;
            const typed = source.replace('Notes:', `Notes:${'x'.repeat(KEYS)}`);
            await b.evaluate(`window.__feel.key='x'`);
            const letters = await now();
            await b.repeat('x', KEYS, REPEAT_MS);
            await shows(typed).catch(async () => {
                const got = (last.match(/Notes:(x*)/)?.[1] ?? '').length;
                const seen = await b.evaluate('window.__feel.keys.length');
                throw Error(
                    `${stage}: ${KEYS - got} of ${KEYS} letters lost (${seen} presses seen)`,
                );
            });
            await pause(700);
            const lettersEnd = await now();

            stage = `${name}: Backspace held`;
            await b.evaluate(`window.__feel.key='Backspace'`);
            const deletions = await now();
            await b.repeat('Backspace', KEYS, REPEAT_MS);
            await shows(source).catch(() => {
                const left = (last.match(/Notes:(x*)/)?.[1] ?? '').length;
                throw Error(`${stage}: ${left} letters left, a Backspace lost or refused`);
            });
            await pause(700);
            const deletionsEnd = await now();

            stage = `${name}: single keys, each once the page is idle`;
            await b.evaluate(`window.__feel.key='y'`);
            const singles = await now();
            for (let i = 0; i < 10; ++i) {
                await b.repeat('y', 1, REPEAT_MS);
                await pause(600);
            }
            const singled = source.replace('Notes:', `Notes:${'y'.repeat(10)}`);
            await shows(singled);
            const singlesEnd = await now();
            const feel = await b.evaluate('(window.__feel.on=false, window.__feel)');
            measured[name] = {
                insert: measure(feel, letters, lettersEnd, true),
                delete: measure(feel, deletions, deletionsEnd, false),
            };
            const isolated = toPost(feel, singles, singlesEnd);
            console.log(JSON.stringify({ lane, document: name, ...measured[name], isolated }));

            stage = `${name}: one Undo restores each burst`;
            await undo();
            await shows(source).catch(() => {
                throw Error(
                    `${stage}: one Undo after the single keys left ${JSON.stringify(last.match(/Notes:[xy]*/)?.[0])}`,
                );
            });
            await undo();
            await shows(typed).catch(() => {
                throw Error(
                    `${stage}: one Undo after Backspace held left ${JSON.stringify(last.match(/Notes:x*/)?.[0])}`,
                );
            });
            await undo();
            await shows(source).catch(() => {
                throw Error(
                    `${stage}: one Undo after the letters left ${JSON.stringify(last.match(/Notes:x*/)?.[0])}`,
                );
            });
            for (const [burst, m] of Object.entries(measured[name])) {
                check(m.keys === KEYS, `${name} ${burst}: ${m.keys} of ${KEYS} presses seen`);
                check(
                    m.backward === 0,
                    `${name} ${burst}: the caret stepped back ${m.backward} times`,
                );
                check(
                    m.hidden === 0,
                    `${name} ${burst}: the caret was missing from ${m.hidden} frames`,
                );
                check(
                    m.faded === 0,
                    `${name} ${burst}: the caret faded in ${m.faded} frames while typing`,
                );
            }
            console.log(
                `PASS ${name}: no key lost, the caret steady and monotonic, one Undo a burst`,
            );
        }
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}

const budget = fs.existsSync(budgetFile) ? JSON.parse(fs.readFileSync(budgetFile, 'utf8')) : {};
const failures = [];
const headroom = (name, value) =>
    name === 'longFrames' ? value * 2 + 5 : Math.ceil(Math.max(value * 2, value + 100) / 10) * 10;
for (const [name, bursts] of Object.entries(measured))
    for (const [burst, m] of Object.entries(bursts))
        for (const field of ['latencyP50Ms', 'latencyP95Ms', 'longFrames']) {
            const group = `${lane}-${name}`,
                key = `${burst}-${field}`;
            const value = m[field],
                limit = budget[group]?.[key];
            if (write) {
                const next = headroom(field, value);
                if (limit === undefined || next < limit) (budget[group] ??= {})[key] = next;
            } else if (limit === undefined)
                failures.push(`${group} ${key}: no budget (measured ${value})`);
            else if (!(value <= limit))
                failures.push(`${group} ${key}: ${value} exceeds its budget ${limit}`);
        }
if (write) fs.writeFileSync(budgetFile, JSON.stringify(budget, null, 4) + '\n');
assert.deepEqual(failures, [], 'Typing stays within its budget');
console.log(`PASS editor typing feel (${lane}${write ? ', budget written' : ''})`);
