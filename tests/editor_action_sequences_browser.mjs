// The editor's model check (docs/VALIDATION.md "Editor model check"): seeded random action
// sequences on bundled examples, through real keys, presses and the clipboard, with what the
// person sees checked against what the engine says after every action:
//
// - the caret drawn stands on the engine's caret line for the selection's moving end;
// - a probe character typed at the caret appears where the caret was drawn;
// - after a move of the caret it is in view, and the view never scrolls without one;
// - deleting a selection leaves the caret at its start;
// - Right n times then Left n times returns to the start, visiting each stop once;
// - Undo and Redo are enabled as the history says, and never disabled while work lands;
// - no internal error, no refusal without a reason, and no missing edit (a STRUCTURE refusal);
// - at the end, Undo of the whole sequence restores the exact source, Redo the end state and its
//   publication, which equals a cold open of the end source (the native route composes under
//   LITRYN_PUBLICATION_REUSE=verify as well).
//
// A failure is shrunk to the shortest sequence that still fails the same check and written as an
// action file (tests/editor_actions.mjs), which --replay FILE replays with every check, as it
// replays Help › Report a Problem's files (tests/editor_problem_report_browser.mjs).
// Every refused edit is tabulated by its refusal and the structure pair its selection crosses
// (heading → paragraph, item → item, ...), read through Show in Source.
//
// argv: worker browser route [--seed N] [--actions N] [--examples a,b] [--out DIR] [--minutes M]
//       (--examples all: every bundled example) [--sweep [--edges N]] [--shrink-seconds S] [--missing-edits fail|table] [--replay FILE]
// --minutes runs seeds one after another until the time is spent (the long run); --sweep selects
// across the boundaries between two texts of each example (at most --edges, default 30, spread
// through it) and deletes, for the refusal table, within --minutes when given;
// --missing-edits table lists STRUCTURE refusals in the table without failing the run.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { pause, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import {
    FORMAT,
    VERSION,
    acrossFrom,
    checkFile,
    classifyNotice,
    describe,
    locate,
    messageCatalogue,
    neighbour,
    observe,
    perform,
    placeKey,
    placeOf,
    places,
    random,
    settle,
    sha256,
    structurePair,
    watchNotices,
} from './editor_actions.mjs';

const [worker, browser = 'google-chrome', route = 'native', ...rest] = process.argv.slice(2);
const option = (name, fallback) => {
    const at = rest.indexOf(`--${name}`);
    return at < 0 ? fallback : rest[at + 1];
};
const flag = (name) => rest.includes(`--${name}`);
const seed0 = Number(option('seed', '1'));
const perExample = Number(option('actions', '60'));
const named = option('examples', 'column-balance,footnotes,editor-book');
// `all`: every bundled example.
const examples =
    named === 'all'
        ? (await fs.readdir('examples'))
              .filter((n) => n.endsWith('.litryn'))
              .map((n) => n.slice(0, -'.litryn'.length))
              .sort()
        : named.split(',');
const out = option('out', null);
const minutes = Number(option('minutes', '0'));
const sweep = flag('sweep');
const shrinkSeconds = Number(option('shrink-seconds', '90'));
const missingFails = option('missing-edits', 'fail') === 'fail';
// A saved action file (a problem report or a repro) to replay, with every check, in place of
// generated sequences: its clicks scroll their stops into view first, as a person would.
const replayFile = option('replay', null);
const maxEdges = Number(option('edges', '30'));
const replaying = !!replayFile;
if (out) await fs.mkdir(out, { recursive: true });

if (route === 'native') process.env.LITRYN_PUBLICATION_REUSE = 'verify';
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
const catalogue = messageCatalogue();
const findings = [];
const refusals = new Map(); // `${key}|${pair}` → { key, pair, class, count, examples }
const started = Date.now();
const seeds = new Set();
const skipped = new Set();
let untargeted = 0; // sweep actions whose stop was not to be had // examples with no caret stops (no pages)
let actionsRun = 0,
    probes = { decided: 0, undecided: 0 };

const TEXTS = ['a', 'the ', 'Word', ' ', '. ', ', ', 'é', '—', 'x', 'fi', '1', '{', '\\'];
const PASTES = ['pasted', 'two words', 'line\nbreak', '{braces}', 'é'];
const EDITS = new Set(['Backspace', 'Delete', 'Enter']);

const failure = (oracle, message, detail = {}) => ({ oracle, message, ...detail });
const isEdit = (a) =>
    ('key' in a && (EDITS.has(a.key) || (a.with?.includes('Control') && 'xbiu'.includes(a.key)))) ||
    'type' in a ||
    'paste' in a;

try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1280, 800);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `!!document.querySelector(".cm-content")&&!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await watchNotices(b);
        let errorsSeen = 0;

        // Opens a document's bytes as a file; settled with the page showing it.
        const open = async (name, bytes) => {
            const file = path.join(b.downloadDir, name);
            await fs.writeFile(file, bytes);
            await b.files(hook('file.open-input'), [file]);
            const want = Buffer.from(bytes).toString('base64');
            // A document with no pages shows no page: it has no stops to act on.
            const shown = await b
                .wait(async () => {
                    const o = await observe(b, { source: true });
                    return o.source === want && o.preview === 'current' && o.active;
                }, 1200)
                .then(
                    () => true,
                    () => false,
                );
            if (!shown) return null;
            const o = await settle(b);
            errorsSeen = b.errors.length;
            return o;
        };
        const sourceNow = async () =>
            Buffer.from((await observe(b, { source: true })).source, 'base64');

        // The publication's glyphs as a fingerprint: every page's, once no page is pending.
        const fingerprint = async () => {
            await b.wait(async () => !(await observe(b)).pending, 400).catch(() => {});
            return b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication)||[];let h=2166136261;for(const x of g){const s=x.page+' '+x.outline+' '+x.matrix.map(v=>Math.round(v*1e4)).join(',')+';';for(let i=0;i<s.length;i++)h=Math.imul(h^s.charCodeAt(i),16777619)>>>0}return g.length+':'+h})()`,
            );
        };

        // The glyphs near a page, each inked one's box in the page window's client coordinates.
        const glyphsNear = (page) =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,s=w.document.querySelectorAll('svg.page'),g=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication)||[];return g.filter(g=>g.ink&&Math.abs(g.page-${page})<=1).map(g=>{const m=s[g.page].getScreenCTM(),a=new w.DOMPoint(g.ink[0],g.ink[1]).matrixTransform(m),c=new w.DOMPoint(g.ink[2],g.ink[3]).matrixTransform(m);return{page:g.page,o:g.outline,l:Math.min(a.x,c.x),r:Math.max(a.x,c.x),t:Math.min(a.y,c.y),b:Math.max(a.y,c.y)}})})()`,
            );

        // Where the selection stands in the source (Show in Source), and the structure pair a
        // refused edit there crosses; the page takes the keyboard again (Show on Page).
        const structureOf = async (o, a) => {
            const view = `document.querySelector('.cm-content').cmTile.root.view`;
            try {
                await b.evaluate(`${view}.dispatch({selection:{anchor:0}})`);
                await b.reveal(hook('selection.show-in-source'));
                await b.clickElement(hook('selection.show-in-source'));
                await b.wait(() => b.evaluate(`${view}.hasFocus`), 120);
                const s = await b.evaluate(
                    `(()=>{const v=${view},m=v.state.selection.main;return{from:m.from,to:m.to,text:v.state.doc.toString()}})()`,
                );
                let { from, to } = s;
                if (from === to && 'key' in a)
                    a.key === 'Delete'
                        ? (to = neighbour(s.text, from, true))
                        : (from = neighbour(s.text, from, false));
                return structurePair(s.text, from, to);
            } catch {
                return 'unknown';
            } finally {
                try {
                    await b.clickElement(hook('selection.reveal-document'), { y: 10 });
                    await b.wait(async () => (await observe(b)).onPage, 120);
                } catch {
                    /* The next action places its own caret. */
                }
                await settle(b);
            }
        };

        // The checks after one performed action, `o` before it and `n` after it settled.
        const checks = async (example, a, o, n, record) => {
            if (n.unsettled)
                return failure('the editor settles', `still busy 20 s after ${describe(a)}`, {
                    state: { preview: n.preview, busy: n.busy, active: n.active },
                });
            if (b.errors.length > errorsSeen) {
                const e = b.errors.slice(errorsSeen);
                errorsSeen = b.errors.length;
                return failure('no internal error', JSON.stringify(e[0]).slice(0, 600));
            }
            for (const notice of n.notices.map((x) => classifyNotice(catalogue, x))) {
                if (notice.class === 'confirmation') continue;
                // Every refused edit is tabulated first, a refusal without a reason too.
                if (isEdit(a) && record) {
                    const pair = o.selection ? await structureOf(o, a) : 'no caret';
                    const key = notice.key ?? notice.text;
                    const k = `${key}|${pair}`;
                    const row = refusals.get(k) ?? {
                        key,
                        pair,
                        class: notice.class,
                        count: 0,
                        examples: new Set(),
                        action: describe(a),
                    };
                    row.count++;
                    row.examples.add(example);
                    refusals.set(k, row);
                    if (notice.class === 'unnamed')
                        return failure('no refusal without a reason', `${notice.text} (${pair})`);
                    if (notice.class === 'missing' && missingFails)
                        return failure(
                            'no missing edit',
                            `${notice.key} (${pair}): ${notice.text}`,
                        );
                }
            }
            const unnamed = n.notices
                .map((x) => classifyNotice(catalogue, x))
                .find((x) => x.class === 'unnamed');
            if (unnamed) return failure('no refusal without a reason', unnamed.text);
            // The caret drawn stands on the engine's caret line for the selection's end.
            if (n.selection?.focus && n.onPage) {
                let m = n;
                for (let k = 0; k < 20 && !caretAgrees(m); k++) {
                    await pause(80);
                    m = await observe(b);
                }
                if (!caretAgrees(m))
                    return failure(
                        "the caret is drawn on the engine's caret line",
                        `after ${describe(a)}`,
                        { drawn: m.drawn, engine: m.selection?.focus?.caret },
                    );
            }
            const moved =
                placeKey(o.selection?.focus) !== placeKey(n.selection?.focus) ||
                o.revision !== n.revision;
            if (moved && n.selection?.focus && n.onPage) {
                // A caret on a page not placed now is not in view.
                const [x0, y0, , y1] = n.selection.focus.caret ?? [NaN, NaN, NaN, NaN];
                if (!(x0 >= -1 && x0 <= n.view.width + 1 && y0 >= -1 && y1 <= n.view.height + 1))
                    return failure('the caret is in view after it moves', `after ${describe(a)}`, {
                        caret: n.selection.focus.caret,
                        view: n.view,
                    });
            }
            if (!moved && !('scroll' in a) && o.view && n.view)
                if (Math.abs(o.view.x - n.view.x) > 1 || Math.abs(o.view.y - n.view.y) > 1)
                    return failure('the view scrolls only with the caret', `after ${describe(a)}`, {
                        from: [o.view.x, o.view.y],
                        to: [n.view.x, n.view.y],
                    });
            const deletes =
                'key' in a &&
                ((['Backspace', 'Delete'].includes(a.key) && !a.with?.length) ||
                    (a.key === 'x' && a.with?.includes('Control')));
            if (deletes && o.selection && !o.selection.collapsed && o.revision !== n.revision) {
                const [s] = [o.selection.anchor, o.selection.focus].sort(
                    (p, q) => p.target - q.target || p.offset - q.offset,
                );
                const f = n.selection?.focus;
                // A join renumbers the texts after it: the logical position is what must hold.
                if (!n.selection?.collapsed || !f || f.offset !== s.offset)
                    return failure(
                        'deleting a selection leaves the caret at its start',
                        `after ${describe(a)}`,
                        { start: placeOf(s), caret: f && placeOf(f) },
                    );
            }
            if (n.undo !== null && n.undo !== n.cursor > 0)
                return failure('Undo is enabled as the history says', `after ${describe(a)}`, {
                    undo: n.undo,
                    cursor: n.cursor,
                });
            if (n.redo !== null && n.redo !== n.cursor < n.steps)
                return failure('Redo is enabled as the history says', `after ${describe(a)}`, {
                    redo: n.redo,
                    cursor: n.cursor,
                    steps: n.steps,
                });
            return null;
        };
        const caretAgrees = (m) => {
            const e = m.selection?.focus?.caret,
                d = m.drawn;
            if (!e || !d) return !!e === !!d || !m.onPage;
            const h = Math.hypot(e[2] - e[0], e[3] - e[1]);
            return (
                Math.abs(d.x - e[0]) <= 0.75 &&
                Math.abs(d.y - e[1]) <= 0.75 &&
                Math.abs(d.height - h) <= 0.75
            );
        };

        // Settles after an action, watching Undo meanwhile: disabled for 400 ms while the
        // history holds a step is a failure even if it is enabled once all has landed.
        const settleWatching = async () => {
            let since = null,
                held = null;
            const n = await settle(b, (s) => {
                if (s.undo === false && s.cursor > 0) {
                    since ??= Date.now();
                    if (Date.now() - since > 400) held ??= { cursor: s.cursor };
                } else since = null;
            });
            return { n, held };
        };

        // One action and its checks; the walk and the probe are several. Returns
        // { failure, performed } with the actions as performed.
        const step = async (example, a, o, record = true) => {
            if ('walk' in a) {
                if (!o.selection?.collapsed) return { o, performed: [] };
                const start = o.selection.focus,
                    seen = new Set([placeKey(start)]),
                    performed = [];
                let cur = o,
                    moves = 0;
                for (let k = 0; k < a.walk; k++) {
                    const r = await step(example, { key: 'ArrowRight' }, cur, record);
                    performed.push(...r.performed);
                    if (r.failure) return { ...r, performed };
                    const key = placeKey(r.o.selection?.focus);
                    if (key === placeKey(cur.selection?.focus)) break;
                    if (seen.has(key))
                        return {
                            failure: failure('Right visits each stop once', `stop ${key} twice`),
                            o: r.o,
                            performed,
                        };
                    seen.add(key);
                    moves++;
                    cur = r.o;
                }
                for (let k = 0; k < moves; k++) {
                    const r = await step(example, { key: 'ArrowLeft' }, cur, record);
                    performed.push(...r.performed);
                    if (r.failure) return { ...r, performed };
                    cur = r.o;
                }
                // The same logical position: a line's end and the next line's start are one
                // position, and Left may come back to either (the probe checks which is drawn).
                const logical = (p) => (p ? `${p.target}:${p.offset}` : 'none');
                if (logical(cur.selection?.focus) !== logical(start))
                    return {
                        failure: failure(
                            'Right then Left as often returns to the start',
                            `${moves} moves from ${placeKey(start)} came back to ${placeKey(cur.selection?.focus)}`,
                        ),
                        o: cur,
                        performed,
                    };
                return { o: cur, performed };
            }
            if ('probe' in a) {
                if (!o.selection?.collapsed || !o.drawn || !o.onPage) return { o, performed: [] };
                const page = o.selection.focus.page,
                    before = await glyphsNear(page),
                    bytes = await sourceNow();
                const typed = await step(example, { type: a.probe }, o, record);
                if (typed.failure || typed.o.revision === o.revision) return typed;
                const after = await glyphsNear(page);
                const count = (list) => {
                    const c = new Map();
                    for (const g of list) c.set(g.o, (c.get(g.o) ?? 0) + 1);
                    return c;
                };
                const cb = count(before),
                    ca = count(after);
                const grown = [...ca].filter(([k, v]) => v === (cb.get(k) ?? 0) + 1 && !cb.has(k));
                let verdict = null;
                if (grown.length === 1) {
                    const g = after.find((x) => x.o === grown[0][0]);
                    const d = o.drawn,
                        h = d.height;
                    const onLine =
                        (g.t + g.b) / 2 >= d.y - h * 0.25 && (g.t + g.b) / 2 <= d.y + h * 1.25;
                    const near = d.x >= g.l - h && d.x <= g.r + h;
                    if (onLine && near) probes.decided++;
                    else {
                        // A word that moved to another line takes the probe with it: only a
                        // probe that starts its line, typed at a caret drawn elsewhere, fails.
                        const first = !after.some(
                            (x) =>
                                x !== g &&
                                x.page === g.page &&
                                Math.abs((x.t + x.b) / 2 - (g.t + g.b) / 2) < h * 0.3 &&
                                x.r <= g.l + 0.5 &&
                                x.r >= g.l - h * 0.6,
                        );
                        if (first) {
                            probes.decided++;
                            verdict = failure(
                                'a character typed at the caret appears at the drawn caret',
                                `typed at a caret drawn at (${d.x.toFixed(1)}, ${d.y.toFixed(1)}), it appears at (${g.l.toFixed(1)}, ${g.t.toFixed(1)})`,
                                { drawn: d, glyph: g },
                            );
                        } else probes.undecided++;
                    }
                } else probes.undecided++;
                const removed = await step(example, { key: 'Backspace' }, typed.o, record);
                const performed = [...typed.performed, ...removed.performed];
                if (verdict) return { failure: verdict, o: removed.o, performed };
                if (removed.failure) return { ...removed, performed };
                if (!(await sourceNow()).equals(bytes))
                    return {
                        failure: failure(
                            'Backspace after typing a character restores the source',
                            `probe ${JSON.stringify(a.probe)}`,
                        ),
                        o: removed.o,
                        performed,
                    };
                return { o: removed.o, performed };
            }
            if (!(await perform(b, a, replaying || sweep))) return { o, performed: [] };
            actionsRun++;
            const { n, held } = await settleWatching();
            if (held)
                return {
                    failure: failure(
                        'Undo stays enabled while work lands',
                        `disabled after ${describe(a)} with the history at ${held.cursor}`,
                    ),
                    o: n,
                    performed: [a],
                };
            const f = await checks(example, a, o, n, record);
            return { failure: f, o: f ? n : await observe(b), performed: [a] };
        };

        // A random action at the observed state; a list when it takes several.
        const generate = async (rng, o) => {
            const sel = o.selection;
            if (!o.stops) return [];
            const visibleStops = async (k = 24) => {
                const ids = Array.from({ length: k }, () => rng.int(o.stops));
                return (await places(b, ids)).filter((p) => p?.visible);
            };
            if (!sel) {
                const v = await visibleStops(48);
                if (v.length) return [{ click: placeOf(rng.pick(v)), count: 1 }];
                const [p] = await places(b, [rng.int(o.stops)]);
                return p ? [{ scroll: placeOf(p) }] : [];
            }
            const kind = rng.weighted([
                [24, 'arrow'],
                [5, 'edge'],
                [2, 'page'],
                [9, 'click'],
                [9, 'across'],
                [2, 'drag'],
                [12, 'type'],
                [3, 'enter'],
                [6, 'backspace'],
                [4, 'delete'],
                [1, 'word-delete'],
                [1, 'cut'],
                [1, 'copy'],
                [2, 'paste'],
                [3, 'format'],
                [5, 'undo'],
                [2, 'redo'],
                [1, 'menu-undo'],
                [3, 'walk'],
                [4, 'probe'],
                [1, 'scroll'],
            ]);
            const mods = (shift, ctrl) => [
                ...(rng.chance(shift) ? ['Shift'] : []),
                ...(rng.chance(ctrl) ? ['Control'] : []),
            ];
            switch (kind) {
                case 'arrow':
                    return [
                        {
                            key: rng.pick(['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown']),
                            with: mods(0.25, 0.15),
                        },
                    ];
                case 'edge':
                    return [{ key: rng.pick(['Home', 'End']), with: mods(0.3, 0.2) }];
                case 'page':
                    return [{ key: rng.pick(['PageUp', 'PageDown']), with: mods(0.2, 0) }];
                case 'click': {
                    const v = await visibleStops();
                    if (!v.length) return [{ key: 'ArrowDown' }];
                    const count = rng.weighted([
                        [75, 1],
                        [20, 2],
                        [5, 3],
                    ]);
                    return [
                        {
                            click: placeOf(rng.pick(v)),
                            count,
                            ...(count === 1 && rng.chance(0.15) ? { with: ['Shift'] } : {}),
                        },
                    ];
                }
                case 'across': {
                    // From inside one text into the next: a heading into its paragraph, an item
                    // into the next, a note's text out to the story's, a cell into the next.
                    const v = await visibleStops(32);
                    for (const a of v) {
                        const id = await acrossFrom(b, a.id, rng.int(6));
                        if (id === null) continue;
                        const [z] = await places(b, [id]);
                        if (!z?.visible) continue;
                        const edit = rng.weighted([
                            [4, { key: 'Delete' }],
                            [3, { key: 'Backspace' }],
                            [2, { type: rng.pick(TEXTS) }],
                            [1, { key: 'Enter' }],
                            [1, { key: 'x', with: ['Control'] }],
                            [1, { paste: rng.pick(PASTES) }],
                            [1, { key: 'b', with: ['Control'] }],
                        ]);
                        return [
                            { click: placeOf(a), count: 1 },
                            { click: placeOf(z), count: 1, with: ['Shift'] },
                            edit,
                        ];
                    }
                    return [{ key: 'ArrowRight', with: ['Shift'] }];
                }
                case 'drag': {
                    const v = await visibleStops();
                    if (v.length < 2) return [{ key: 'ArrowLeft', with: ['Shift'] }];
                    return [{ drag: [placeOf(v[0]), placeOf(v[1])] }];
                }
                case 'type':
                    return [
                        {
                            type: Array.from({ length: 1 + rng.int(3) }, () =>
                                rng.pick(TEXTS),
                            ).join(''),
                        },
                    ];
                case 'enter':
                    return [{ key: 'Enter' }];
                case 'backspace':
                    return [{ key: 'Backspace' }];
                case 'delete':
                    return [{ key: 'Delete' }];
                case 'word-delete':
                    return [{ key: rng.pick(['Backspace', 'Delete']), with: ['Control'] }];
                case 'cut':
                    return [{ key: 'x', with: ['Control'] }];
                case 'copy':
                    return [{ key: 'c', with: ['Control'] }];
                case 'paste':
                    return [{ paste: rng.pick(PASTES) }];
                case 'format':
                    return [{ key: rng.pick(['b', 'i', 'u']), with: ['Control'] }];
                case 'undo':
                    return [{ key: 'z', with: ['Control'] }];
                case 'redo':
                    return [{ key: 'y', with: ['Control'] }];
                case 'menu-undo':
                    return [{ command: 'edit.undo', menu: 'menu.edit', test: 'edit.undo' }];
                case 'walk':
                    return [{ walk: 1 + rng.int(8) }];
                case 'probe':
                    return [{ probe: '¤' }];
                case 'scroll': {
                    const [p] = await places(b, [rng.int(o.stops)]);
                    return p ? [{ scroll: placeOf(p) }] : [];
                }
            }
            return [];
        };

        // Undo the whole sequence, then Redo it, then open the end source cold.
        const endChecks = async (example, original, record) => {
            const end = await sourceNow();
            const endPrint = await fingerprint();
            let o = await observe(b);
            for (let k = 0; o.cursor > 0 && k < o.steps + 4; k++) {
                const r = await step(example, { key: 'z', with: ['Control'] }, o, record);
                if (r.failure) return r.failure;
                o = r.o;
            }
            if (!(await sourceNow()).equals(original))
                return failure(
                    'Undo of the whole sequence restores the source',
                    `${o.cursor} steps left`,
                );
            for (let k = 0; o.cursor < o.steps && k < o.steps + 4; k++) {
                const r = await step(example, { key: 'y', with: ['Control'] }, o, record);
                if (r.failure) return r.failure;
                o = r.o;
            }
            if (!(await sourceNow()).equals(end))
                return failure('Redo of the whole sequence restores the end source', '');
            if ((await fingerprint()) !== endPrint)
                return failure('Redo of the whole sequence restores the end publication', '');
            await open(`cold-${example}.litryn`, end);
            if ((await fingerprint()) !== endPrint)
                return failure('the edited publication equals a cold open of its source', '');
            return null;
        };

        // Replays `actions` on a fresh open: the first failure, and the actions performed.
        const replay = async (example, original, actions, withEnd) => {
            let o = await open(`${example}.litryn`, original);
            const performed = [];
            if (!o) return { failure: null, performed };
            for (const a of actions) {
                const r = await step(example, a, o, false);
                performed.push(...r.performed);
                if (r.failure) return { failure: r.failure, performed };
                o = r.o;
            }
            if (withEnd) {
                const f = await endChecks(example, original, false);
                if (f) return { failure: f, performed };
            }
            return { failure: null, performed };
        };

        // The shortest sequence found that fails the same check: a failing prefix, then chunks
        // taken away while the check still fails (delta debugging), within the time given.
        const shrink = async (example, original, actions, f, end) => {
            const until = Date.now() + shrinkSeconds * 1000;
            const fails = async (list) => {
                const r = await replay(example, original, list, end);
                return r.failure?.oracle === f.oracle ? r.performed : null;
            };
            let best = actions,
                n = 2,
                tries = 0;
            while (best.length > 1 && Date.now() < until) {
                const size = Math.ceil(best.length / n);
                let reduced = false;
                for (let at = 0; at < best.length && Date.now() < until; at += size) {
                    const candidate = [...best.slice(0, at), ...best.slice(at + size)];
                    tries++;
                    const got = await fails(candidate);
                    if (got) {
                        best = got;
                        n = Math.max(n - 1, 2);
                        reduced = true;
                        break;
                    }
                }
                if (!reduced) {
                    if (n >= best.length) break;
                    n = Math.min(best.length, n * 2);
                }
            }
            const confirmed = !!(await fails(best));
            return { actions: best, tries, confirmed };
        };

        const report = async (example, original, seed, actions, f, end) => {
            const shrunk = await shrink(example, original, actions, f, end);
            const entry = {
                format: FORMAT,
                version: VERSION,
                document: { name: `${example}.litryn`, example },
                source: original.toString('base64'),
                sha256: sha256(original),
                revision: 'opened',
                route,
                browser,
                seed,
                failure: f,
                reproduced: shrunk.confirmed,
                actions: shrunk.actions,
            };
            findings.push(entry);
            console.log(
                `FINDING ${f.oracle} (${example}, seed ${seed}, ${browser}, ${route}): ${f.message}\n  ${actions.length} actions shrunk to ${shrunk.actions.length} in ${shrunk.tries} tries${shrunk.confirmed ? '' : ' (not reproduced on its last replay)'}; ${JSON.stringify(f)}\n` +
                    shrunk.actions.map((a, k) => `  ${k + 1}. ${describe(a)}`).join('\n'),
            );
            if (out) {
                await fs.mkdir(out, { recursive: true });
                const slug = f.oracle
                    .replace(/[^a-z]+/gi, '-')
                    .toLowerCase()
                    .slice(0, 48);
                await fs.writeFile(
                    path.join(out, `${browser}-${route}-${example}-${seed}-${slug}.json`),
                    JSON.stringify(entry, null, 1) + '\n',
                );
            }
        };

        // One seeded sequence on one example.
        const sequence = async (example, seed) => {
            const original = await fs.readFile(`examples/${example}.litryn`);
            const rng = random(seed * 7919 + example.length);
            let o = await open(`${example}.litryn`, original);
            if (!o?.stops) {
                skipped.add(example);
                return;
            }
            const actions = [];
            for (let turns = 0; actions.length < perExample && turns < perExample * 4; turns++) {
                for (const a of await generate(rng, o)) {
                    const r = await step(example, a, o, true);
                    actions.push(...r.performed);
                    if (r.failure) {
                        await report(example, original, seed, actions, r.failure, false);
                        return;
                    }
                    o = r.o;
                }
            }
            const f = await endChecks(example, original, true);
            if (f) await report(example, original, seed, actions, f, true);
        };

        // Every boundary between two texts of an example: a selection from inside one into the
        // next, Delete, then Undo when it took; and Backspace at the later one's start.
        const spent = () => minutes && Date.now() - started > minutes * 60000;
        const boundaries = async (example) => {
            const original = await fs.readFile(`examples/${example}.litryn`);
            let o = await open(`${example}.litryn`, original);
            if (!o?.stops) {
                skipped.add(example);
                return;
            }
            const edges = await b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview,n=p.stops.count(),e=[];let last=null;for(let i=0;i<n;i++){let s;try{s=p.stops.place(i)}catch{continue}if(last&&s.target!==last.place.target)e.push([last.id,i]);last={id:i,place:s}}return e})()`,
            );
            // At most --edges boundaries an example, spread evenly through it.
            const step_ = Math.max(1, edges.length / maxEdges);
            const chosen = [];
            for (let k = 0; k < edges.length && chosen.length < maxEdges; k += step_)
                chosen.push(edges[Math.floor(k)]);
            for (const [endId, startId] of chosen) {
                if (spent()) return;
                const [a0, z0] = await places(b, [Math.max(0, endId - 2), startId + 2]);
                if (flag('trace')) console.log(`  boundary ${endId}|${startId}: ${!!a0} ${!!z0}`);
                if (!a0 || !z0) continue;
                for (const edit of [
                    [
                        { click: placeOf(a0) },
                        { click: placeOf(z0), with: ['Shift'] },
                        { key: 'Delete' },
                    ],
                    [{ click: placeOf((await places(b, [startId]))[0]) }, { key: 'Backspace' }],
                ]) {
                    o = await settle(b);
                    if (edit[0].click && !(await locate(b, edit[0].click))?.visible)
                        await perform(b, { scroll: edit[0].click });
                    const done = [];
                    for (const a of edit) {
                        const r = await step(example, a, await settle(b), true);
                        done.push(...r.performed);
                        if (flag('trace'))
                            console.log(
                                `    ${describe(a)}: ${r.performed.length ? 'done' : 'no stop'} ${r.failure?.oracle ?? ''}`,
                            );
                        if (!r.performed.length) untargeted++;
                        if (r.failure && r.failure.oracle !== 'no missing edit')
                            await report(example, original, 0, done, r.failure, false);
                        if (r.failure) break;
                    }
                    // Back to the opened source, settled, before the next boundary is read.
                    for (let k = (await settle(b)).cursor; k > 0; k--) {
                        await perform(b, { key: 'z', with: ['Control'] });
                        await settle(b);
                    }
                }
            }
            // Where a text continues on its next line: first where it continues in the next column
            // or on the next page, then other line breaks spread through it; the caret brought to
            // the start of the continuing line from either side, then a probe typed there.
            const breaks = await b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview,n=p.stops.count(),cols=[],lines=[];let last=null;for(let i=0;i<n;i++){let s;try{s=p.stops.place(i)}catch{continue}if(last&&s.target===last.target&&(s.page!==last.page||s.line!==last.line)){if(s.page!==last.page||(s.caret&&last.caret&&s.caret[1]<last.caret[1]-20))cols.push(i);else lines.push(i)}last=s}const k=${maxEdges},step=Math.max(1,lines.length/k),pick=[];for(let j=0;j<lines.length&&pick.length<k;j+=step)pick.push(lines[Math.floor(j)]);return [...cols.slice(0,k),...pick].slice(0,k)})()`,
            );
            console.log(
                `sweep ${example}: ${edges.length} boundaries, ${chosen.length} tried, ${breaks.length} continuations`,
            );
            if (flag('trace'))
                console.log(
                    await b.evaluate(
                        `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview,n=p.stops.count(),out=[];for(let i=0;i<n;i+=Math.max(1,Math.floor(n/12))){try{const s=p.stops.place(i);out.push(i+':'+s.target+'/'+s.page+'/'+(s.caret?s.caret.map(Math.round).join(','):'none'))}catch(e){out.push(i+':'+e)}}return n+' stops '+out.join(' ')})()`,
                    ),
                );
            for (const id of breaks) {
                if (spent()) return;
                const [at] = await places(b, [id]);
                if (!at) continue;
                for (const arrive of [
                    [{ key: 'ArrowLeft' }, { key: 'ArrowRight' }],
                    [{ key: 'ArrowRight' }, { key: 'ArrowLeft' }],
                ]) {
                    await perform(b, { scroll: placeOf(at) });
                    const edit = [{ click: placeOf(at) }, ...arrive, { probe: '¤' }];
                    let cur = await settle(b);
                    const done = [];
                    for (const a of edit) {
                        const r = await step(example, a, cur, true);
                        if (!r.performed.length) untargeted++;
                        done.push(...r.performed);
                        if (r.failure) {
                            await report(example, original, 0, done, r.failure, false);
                            break;
                        }
                        cur = r.o;
                    }
                    for (let k = (await settle(b)).cursor; k > 0; k--) {
                        await perform(b, { key: 'z', with: ['Control'] });
                        await settle(b);
                    }
                }
            }
        };

        // A saved file replayed: the checks after each action, and its end source where it names
        // one (a problem report's), exactly; a failure is reported shrunk like a generated one.
        const replayReport = async (file) => {
            const saved = JSON.parse(await fs.readFile(file, 'utf8'));
            const original = checkFile(saved);
            const name = saved.document.example ?? path.basename(saved.document.name, '.litryn');
            const r = await replay(name, original, saved.actions, false);
            actionsRun += r.performed.length;
            if (r.failure) return report(name, original, 0, saved.actions, r.failure, false);
            const skipped = saved.actions.length - r.performed.length;
            if (skipped)
                return report(
                    name,
                    original,
                    0,
                    saved.actions,
                    failure(
                        'every action replays',
                        `${skipped} of ${saved.actions.length} actions had no target`,
                    ),
                    false,
                );
            if (saved.end?.source !== undefined) {
                const now = (await sourceNow()).toString('base64');
                if (now !== saved.end.source)
                    findings.push({
                        failure: failure('the replay ends at the saved source', file),
                    });
            }
            console.log(`replayed ${r.performed.length} actions of ${file}`);
        };

        // One pass over the examples per seed; the long run (--minutes) takes them in an order
        // its seed shuffles and stops starting sequences once its time is spent.
        // An example the check cannot drive (it never shows its page, or the browser stops
        // answering) is a finding of its own; the run goes on with the next.
        const guarded = async (example, run) => {
            try {
                await run();
            } catch (e) {
                const f = failure(
                    'the check drives the example',
                    String(e?.message ?? e).slice(0, 300),
                );
                findings.push({ document: { example }, failure: f });
                console.log(`FINDING ${f.oracle} (${example}, ${browser}, ${route}): ${f.message}`);
            }
        };
        if (replayFile) await replayReport(replayFile);
        else if (sweep) {
            for (const example of examples)
                if (!spent()) await guarded(example, () => boundaries(example));
        } else
            for (let seed = seed0; ; seed++) {
                const order = examples.slice();
                if (minutes) {
                    const r = random(seed);
                    for (let k = order.length - 1; k > 0; k--) {
                        const j = r.int(k + 1);
                        [order[k], order[j]] = [order[j], order[k]];
                    }
                }
                for (const example of order) {
                    if (spent()) break;
                    await guarded(example, () => sequence(example, seed));
                    seeds.add(seed);
                }
                if (!minutes || spent()) break;
            }
    });
} finally {
    await app.close();
}

const table = [...refusals.values()].sort((a, b) => b.count - a.count);
const summary = {
    browser,
    route,
    seeds: [...seeds],
    skipped: [...skipped],
    actions: actionsRun,
    seconds: Math.round((Date.now() - started) / 1000),
    probes,
    findings: findings.map((f) => ({
        oracle: f.failure.oracle,
        message: f.failure.message,
        example: f.document.example,
        seed: f.seed,
        actions: f.actions.map(describe),
    })),
    refusals: table.map((r) => ({ ...r, examples: [...r.examples] })),
};
console.log(
    `Refused edits by refusal and structure pair (${browser}, ${route}):\n| Refusal | Structure pair | Kind | Count | Examples | First action |\n| --- | --- | --- | --- | --- | --- |\n` +
        table
            .map(
                (r) =>
                    `| ${r.key} | ${r.pair} | ${r.class} | ${r.count} | ${[...r.examples].join(', ')} | ${r.action} |`,
            )
            .join('\n'),
);
if (out) {
    await fs.mkdir(out, { recursive: true });
    await fs.writeFile(
        path.join(
            out,
            `summary-${browser}-${route}-${sweep ? 'sweep' : replaying ? 'replay' : seed0}.json`,
        ),
        JSON.stringify(summary, null, 1) + '\n',
    );
}
console.log(
    `${findings.length ? 'FAIL' : 'PASS'} ${actionsRun} actions on ${examples.length > 4 ? `${examples.length} examples` : examples.join(', ')} (${browser}, ${route}) in ${summary.seconds} s: ${findings.length} findings, ${table.length} refusal rows, probes decided ${probes.decided}, undecided ${probes.undecided}${untargeted ? `; ${untargeted} sweep actions without their stop` : ''}${skipped.size ? `; no caret stops in ${[...skipped].join(', ')}` : ''}`,
);
assert.equal(findings.length, 0, 'The editor model check finds nothing');
