// Editor action sequences by logical target (docs/VALIDATION.md "Editor model check"): the
// action format the editor's problem reports and the model check share, performing an action in
// the running editor through real input, observing what the person sees beside what the engine
// says, and the oracles that compare them.
//
// An action names its target logically, never by pixels: a caret stop by its place (the native
// target, logical position and side: `{ target, offset, after }`), resolved to the stop's caret
// line on the page shown when it is performed. A file holds the document's source at its first
// action and the actions in order:
//
//   { format: 'litryn-actions', version: 1, document: { name, example? }, source: <base64>,
//     revision, actions: [...], end?: { revision, source?: <base64> }, failure?: {...} }
//
// Help › Report a Problem saves this format (apps/editor/src/core/action_log.ts), its end the
// source when it was saved; tests/editor_action_sequences_browser.mjs --replay FILE replays one.
//
// Actions:
//   { key: 'ArrowRight', with: ['Shift', 'Control'] }   a key on the page, with its modifiers
//   { type: 'text' }                                     text typed at the caret
//   { paste: 'text' }                                    text pasted at the caret (Ctrl+V)
//   { click: place, count: 1|2|3, with: [...] }          a press at a stop (2 a double click)
//   { drag: [place, place] }                             a press at one stop, released at another
//   { command: id, menu?, test?, keys? }                 a command from its menu item, else
//                                                        by its key chord
//   { scroll: place }                                    the view scrolled to show a stop
//   { probe: 'char' }                                    (model check) a character typed at the
//                                                        caret and deleted again
//   { walk: n }                                          (model check) Right n times, then Left
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { hook, jsHook } from './editor_hooks.mjs';
import { pause } from './editor_browser_driver.mjs';

export const FORMAT = 'litryn-actions';
export const VERSION = 1;
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

// ---------------------------------------------------------------------------------------------
// The format

const MODIFIERS = ['Shift', 'Control', 'Alt', 'Meta'];
const KEYS = new Set([
    'ArrowLeft',
    'ArrowRight',
    'ArrowUp',
    'ArrowDown',
    'Home',
    'End',
    'PageUp',
    'PageDown',
    'Enter',
    'Backspace',
    'Delete',
    'Escape',
    'Tab',
]);
const isPlace = (p) =>
    p !== null &&
    typeof p === 'object' &&
    Number.isSafeInteger(p.target) &&
    Number.isSafeInteger(p.offset) &&
    typeof p.after === 'boolean';

/** Throws unless `action` is one action of the format. */
export function checkAction(a) {
    const fail = (why) => {
        throw Error(`Not an action (${why}): ${JSON.stringify(a)}`);
    };
    if (a === null || typeof a !== 'object') fail('not an object');
    const kinds = ['key', 'type', 'paste', 'click', 'drag', 'command', 'scroll', 'probe', 'walk'];
    const kind = kinds.filter((k) => k in a);
    if (kind.length !== 1) fail('one kind');
    const mods = a.with ?? [];
    if (!Array.isArray(mods) || mods.some((m) => !MODIFIERS.includes(m))) fail('modifiers');
    switch (kind[0]) {
        case 'key':
            if (!KEYS.has(a.key) && !/^[a-z]$/.test(a.key)) fail('key');
            if (/^[a-z]$/.test(a.key) && !mods.includes('Control') && !mods.includes('Meta'))
                fail('a letter key is a shortcut');
            break;
        case 'type':
        case 'paste':
        case 'probe':
            if (typeof a[kind[0]] !== 'string' || !a[kind[0]]) fail('text');
            break;
        case 'click':
            if (!isPlace(a.click)) fail('place');
            if (![1, 2, 3].includes(a.count ?? 1)) fail('count');
            break;
        case 'drag':
            if (!Array.isArray(a.drag) || a.drag.length !== 2 || !a.drag.every(isPlace))
                fail('places');
            break;
        case 'command':
            if (typeof a.command !== 'string') fail('command');
            break;
        case 'scroll':
            if (!isPlace(a.scroll)) fail('place');
            break;
        case 'walk':
            if (!Number.isSafeInteger(a.walk) || a.walk < 1 || a.walk > 64) fail('count');
            break;
    }
    return kind[0];
}

/** Throws unless `file` is an action file; returns its source bytes. */
export function checkFile(file) {
    assert.equal(file?.format, FORMAT, 'An action file');
    assert.equal(file.version, VERSION, 'Its version');
    assert(typeof file.document?.name === 'string', 'It names its document');
    assert(typeof file.source === 'string', 'It holds the source at its first action');
    assert(typeof file.revision === 'string', 'It names the source revision');
    assert(Array.isArray(file.actions), 'It lists actions');
    file.actions.forEach(checkAction);
    const source = Buffer.from(file.source, 'base64');
    if (file.sha256)
        assert.equal(sha256(source), file.sha256, 'The source is the one the file names');
    return source;
}

export const sha256 = (bytes) => crypto.createHash('sha256').update(bytes).digest('hex');

/** A short text for an action, as a repro lists it. */
export function describe(a) {
    const mods = (a.with ?? []).map((m) => m + '+').join('');
    const at = (p) => `${p.target}:${p.offset}${p.after ? '>' : '<'}`;
    if ('key' in a) return mods + a.key;
    if ('type' in a) return `type ${JSON.stringify(a.type)}`;
    if ('paste' in a) return `paste ${JSON.stringify(a.paste)}`;
    if ('click' in a)
        return `${mods}${['', 'click', 'double-click', 'triple-click'][a.count ?? 1]} ${at(a.click)}`;
    if ('drag' in a) return `drag ${at(a.drag[0])} to ${at(a.drag[1])}`;
    if ('command' in a) return `command ${a.command}`;
    if ('scroll' in a) return `scroll to ${at(a.scroll)}`;
    if ('probe' in a) return `probe ${JSON.stringify(a.probe)}`;
    if ('walk' in a) return `Right ${a.walk}, then Left ${a.walk}`;
    return JSON.stringify(a);
}

// ---------------------------------------------------------------------------------------------
// Seeded choices

/** A seeded generator of numbers in [0, 1) (mulberry32). */
export function random(seed) {
    let s = seed >>> 0;
    const next = () => {
        s = (s + 0x6d2b79f5) >>> 0;
        let t = s;
        t = Math.imul(t ^ (t >>> 15), t | 1);
        t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
        return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
    return {
        next,
        int: (n) => Math.floor(next() * n),
        pick: (list) => list[Math.floor(next() * list.length)],
        chance: (p) => next() < p,
        weighted(table) {
            const total = table.reduce((n, [w]) => n + w, 0);
            let r = next() * total;
            for (const [w, value] of table) if ((r -= w) < 0) return value;
            return table.at(-1)[1];
        },
    };
}

// ---------------------------------------------------------------------------------------------
// Messages: which notices are refusals, by their catalogue key

/** The editor's message catalogue: key and a pattern for its text (placeholders match any). */
export function messageCatalogue() {
    const dir = path.join(root, 'apps/editor/messages');
    const entries = [];
    for (const file of fs.readdirSync(dir).filter((f) => f.endsWith('.txt')))
        for (const line of fs.readFileSync(path.join(dir, file), 'utf8').split('\n')) {
            const m = /^([a-z][a-z0-9.-]*) (.+)$/.exec(line);
            if (!m) continue;
            const pattern = m[2]
                .split(/\{[a-z]+\}/)
                .map((part) => part.replace(/[.*+?^$()|[\]\\{}]/g, '\\$&'))
                .join('.+');
            entries.push({ key: m[1], pattern: new RegExp(`^${pattern}$`, 's') });
        }
    return entries;
}

// Refusals that say no reason: the catch-all of each refusal kind.
const UNNAMED = new Set([
    'refusals.edit',
    'refusals.tree',
    'refusals.fit',
    'session.change-refused',
    'format.refused',
]);
// A missing edit, not a rule (remaining edits of text with no source are named otherwise).
const MISSING = new Set(['refusals.edit-structure']);

/** A notice the editor showed: a confirmation, a named refusal, an unnamed one (no reason, or
 * text the catalogue does not hold) or a missing edit; `key` its catalogue key. */
export function classifyNotice(catalogue, notice) {
    // A notice that refuses nothing: a confirmation, or Find's count of matches.
    if (notice.kind && notice.kind !== 'refusal') return { ...notice, class: 'confirmation' };
    const found = catalogue.find((e) => e.pattern.test(notice.text));
    const key = found?.key ?? null;
    if (key === 'find.at') return { ...notice, key, class: 'confirmation' };
    return {
        ...notice,
        key,
        class: !key || UNNAMED.has(key) ? 'unnamed' : MISSING.has(key) ? 'missing' : 'named',
    };
}

// ---------------------------------------------------------------------------------------------
// Source structure: where a source offset stands, for the refusal table

const LITERAL = new Set(['verb', 'verbatim']);
/** The command bodies open at each offset of `text`: a list of spans { name, start, end, depth,
 * parent } from a light scan (commands, their options and bodies, bare groups, escapes, literal
 * groups and bodies, line comments). Enough to name where a selection's ends stand. */
export function sourceSpans(text) {
    const spans = [],
        stack = [];
    let i = 0;
    const open = (name) => {
        const span = { name, start: i, end: text.length, parent: stack.at(-1) ?? null };
        spans.push(span);
        stack.push(span);
    };
    const skipOptions = () => {
        // A balanced option list, its strings and escapes kept whole.
        let depth = 0;
        do {
            const c = text[i];
            if (c === '"') {
                i++;
                while (i < text.length && text[i] !== '"') i += text[i] === '\\' ? 2 : 1;
            } else if (c === '(') depth++;
            else if (c === ')') depth--;
            i++;
        } while (i < text.length && depth > 0);
    };
    while (i < text.length) {
        const c = text[i];
        if (
            c === '-' &&
            text[i + 1] === '-' &&
            /(^|\n)[ \t]*$/.test(text.slice(Math.max(0, i - 80), i))
        ) {
            while (i < text.length && text[i] !== '\n') i++;
        } else if (c === '[' && text[i + 1] === '[') {
            const end = text.indexOf(']]', i + 2);
            i = end < 0 ? text.length : end + 2;
        } else if (c === '\\') {
            const m = /^\\([A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*)/.exec(text.slice(i, i + 80));
            if (!m) {
                i += 2;
                continue;
            }
            const name = m[1];
            i += m[0].length;
            if (text[i] === '(') skipOptions();
            if (text[i] === '{') {
                if (LITERAL.has(name)) {
                    let depth = 0;
                    const start = i;
                    do {
                        if (text[i] === '{') depth++;
                        else if (text[i] === '}') depth--;
                        i++;
                    } while (i < text.length && depth > 0);
                    spans.push({ name, start, end: i, parent: stack.at(-1) ?? null });
                    continue;
                }
                i++;
                open(name);
            }
        } else if (c === '{') {
            i++;
            open('{');
        } else if (c === '}') {
            const span = stack.pop();
            if (span) span.end = i;
            i++;
        } else i++;
    }
    return spans;
}

/** The spans holding `offset`, outermost first. */
function enclosing(spans, offset) {
    return spans
        .filter((s) => s.start <= offset && offset <= s.end)
        .sort((a, b) => a.start - b.start);
}

/** The structure pair a range of the source crosses: the element each end stands in below the
 * one holding both, `paragraph` for text directly in it; ends in one element across a blank line
 * are `paragraph → paragraph`, within one paragraph `within`. */
export function structurePair(text, from, to) {
    const spans = sourceSpans(text);
    const a = enclosing(spans, from),
        b = enclosing(spans, to);
    let k = 0;
    while (k < a.length && k < b.length && a[k] === b[k]) k++;
    const label = (list) => (k < list.length ? list[k].name : 'paragraph');
    const left = label(a),
        right = label(b);
    if (left === 'paragraph' && right === 'paragraph')
        return /\n[ \t]*\n/.test(text.slice(from, to)) ? 'paragraph → paragraph' : 'within';
    return `${left} → ${right}`;
}

/** The text position next to `offset` across markup and white space, backward or forward: the
 * other end of a Backspace or Delete at a caret. */
export function neighbour(text, offset, forward) {
    let i = offset;
    if (forward) {
        while (i < text.length) {
            const m = /^(\s+|\}|\\[A-Za-z][A-Za-z0-9-]*(\([^)]*\))?\{)/.exec(
                text.slice(i, i + 200),
            );
            if (!m) break;
            i += m[0].length;
        }
        return i;
    }
    while (i > 0 && /[\s}{]/.test(text[i - 1])) i--;
    return Math.max(0, i - 1);
}

// ---------------------------------------------------------------------------------------------
// The editor in the browser

const FRAME = `document.querySelector(${jsHook('preview.frame')})`;

/** The editor's own observations, once a page is loaded: what each notice said. */
export async function watchNotices(b) {
    await b.evaluate(
        `(()=>{if(window.litrynSeenNotices)return;window.litrynSeenNotices=[];const n=document.querySelector(${jsHook('status.notice')});new MutationObserver(()=>{const t=n.textContent;if(!n.hidden&&t)window.litrynSeenNotices.push({text:t,kind:n.dataset.kind||''})}).observe(n,{childList:true,characterData:true,subtree:true,attributes:true});})()`,
    );
}

/** One observation of the editor: the host's state, whether the page shows it, the page's
 * selection by place, the caret drawn and the engine's caret line (both in the page window's
 * client coordinates), the view, Undo and Redo, and the notices since the last observation. */
export function observe(b, { source = false } = {}) {
    return b.evaluate(
        `(async()=>{const f=${FRAME},w=f?.contentWindow,p=w?.litrynPreview,r=await fetch('state');if(!r.ok)throw Error(await r.text());const s=await r.json();const active=!!p?.isActive();const place=(id)=>{try{return p.stops.place(id)}catch{return null}};const sel=active?p.selectionState().nativeSelection:null;const d=w?.litrynCaret?.state(),doc=f?.contentDocument,box=f?.getBoundingClientRect();const item=(h)=>{const e=document.querySelector(h);return e?!e.disabled&&e.getAttribute('aria-disabled')!=='true':null};return{revision:s.revision,cursor:s.cursor,steps:s.steps,preview:s.preview,publication:s.artifact?.publication??null,problems:(s.problems||[]).length,source:${source}?s.source:undefined,active,shown:active?p.identity.publication:null,busy:document.querySelector(${jsHook('preview.pane')})?.getAttribute('aria-busy')!=='false',pending:active?!!p.pendingPages?.():false,selection:sel?{a:sel.anchor,f:sel.focus,collapsed:sel.collapsed,anchor:place(sel.anchor),focus:place(sel.focus)}:null,drawn:d&&w?{x:d.x-w.scrollX,y:d.y-w.scrollY,height:d.height}:null,view:w?{x:w.scrollX,y:w.scrollY,width:doc.documentElement.clientWidth,height:doc.documentElement.clientHeight,left:box.left,top:box.top}:null,onPage:!!doc&&document.activeElement===f&&doc.hasFocus(),undo:item(${JSON.stringify(hook('edit.undo'))}),redo:item(${JSON.stringify(hook('edit.redo'))}),notices:(window.litrynSeenNotices||[]).splice(0),stops:active?p.stops.count():0}})()`,
    );
}

const ready = (o) => o.preview === 'current' && o.active && o.shown === o.publication && !o.busy;

/** Observes until the editor has settled: the host's publication shown, nothing in flight, and
 * the same revision, selection and caret at two looks 80 ms apart. `during` sees each look. */
export async function settle(b, during = () => {}, deadline = 20000) {
    const started = Date.now();
    let last = null,
        notices = [];
    for (;;) {
        const o = await observe(b);
        notices = notices.concat(o.notices);
        during(o);
        if (ready(o)) {
            const key = JSON.stringify([o.revision, o.publication, o.selection, o.drawn, o.view]);
            if (last === key) return { ...o, notices };
            last = key;
        } else last = null;
        if (Date.now() - started > deadline) return { ...o, notices, unsettled: true };
        await pause(80);
    }
}

/** The stop at a place in the page shown, with its caret line, or null. */
export async function locate(b, place) {
    return b.evaluate(
        `(()=>{const f=${FRAME},w=f.contentWindow,p=w.litrynPreview;const id=p.stops.at(${place.target},${place.offset},${place.after});if(id===null)return null;const pl=p.stops.place(id),box=f.getBoundingClientRect(),doc=f.contentDocument.documentElement;if(!pl.caret)return{id,place:pl,visible:false,left:box.left,top:box.top};const [x0,y0,x1,y1]=pl.caret;return{id,place:pl,x:(x0+x1)/2,y:(y0+y1)/2,visible:x0>=0&&x0<=doc.clientWidth&&y0>=0&&y1<=doc.clientHeight&&!pl.pending,left:box.left,top:box.top}})()`,
    );
}

/** Places of the stops `ids` of the page shown, each with whether its caret is in view. */
export async function places(b, ids) {
    return b.evaluate(
        `(()=>{const f=${FRAME},p=f.contentWindow.litrynPreview,doc=f.contentDocument.documentElement;return ${JSON.stringify(ids)}.map(id=>{try{const pl=p.stops.place(id);if(!pl.caret)return{id,...pl,visible:false};const [x0,y0,x1,y1]=pl.caret;return{id,...pl,visible:x0>=2&&x0<=doc.clientWidth-2&&y0>=2&&y1<=doc.clientHeight-2&&!pl.pending}}catch{return null}})})()`,
    );
}

/** A stop after `id` in another target: the first stop whose target differs, `extra` stops on
 * (within that target): a range from inside one element into the next. */
export async function acrossFrom(b, id, extra) {
    return b.evaluate(
        `(()=>{const p=${FRAME}.contentWindow.litrynPreview,n=p.stops.count(),t=p.stops.place(${id}).target;for(let i=${id}+1;i<n;i++){let s;try{s=p.stops.place(i)}catch{continue}if(s.target!==t){let k=i,e=${extra};for(let j=i+1;j<n&&e>0;j++){let q;try{q=p.stops.place(j)}catch{continue}if(q.target!==s.target)break;k=j;e--}return k}}return null})()`,
    );
}

const place = (p) => ({ target: p.target, offset: p.offset, after: p.after });
const placeKey = (p) => (p ? `${p.target}:${p.offset}:${p.after}` : 'none');
export { place as placeOf, placeKey };

/** Seeds the clipboard with `text` through a press that keeps the keyboard where it is. */
async function seedClipboard(b, text) {
    await b.evaluate(
        `(()=>{const e=document.createElement('button');e.textContent='clipboard';e.style='position:fixed;left:0;top:0;width:24px;height:24px;z-index:2147483647';window.litrynClipboardSeeded=false;e.addEventListener('pointerdown',ev=>ev.preventDefault());e.addEventListener('mousedown',ev=>ev.preventDefault());e.onclick=()=>navigator.clipboard.writeText(${JSON.stringify(text)}).then(()=>window.litrynClipboardSeeded=true,()=>window.litrynClipboardSeeded='denied');window.litrynClipboardButton=e;document.body.append(e)})()`,
    );
    await b.click(12, 12);
    await b.wait(() => b.evaluate('window.litrynClipboardSeeded!==false'));
    const seeded = await b.evaluate(
        'window.litrynClipboardButton.remove(),window.litrynClipboardSeeded',
    );
    if (seeded !== true) throw Error('The clipboard was not seeded');
}

/** Clicks at a place's caret line in the page: true when it was in view and pressed. */
async function pressAt(b, p, options = {}, reveal = false) {
    let at = await locate(b, p);
    if (at && !at.visible && reveal) {
        await scrollTo(b, at);
        at = await locate(b, p);
    }
    if (!at || !at.visible) return false;
    await b.clicks(at.left + at.x, at.top + at.y, options);
    return true;
}

// Scrolls the page so that a located stop stands in the middle of the view.
// A stop on a page not placed now is brought into view by its page; the reader waits for it.
const scrollTo = async (b, at) => {
    await b.evaluate(
        at.place?.caret
            ? `(()=>{const w=${FRAME}.contentWindow;w.scrollBy(${at.x}-w.innerWidth/2,${at.y}-w.innerHeight/2)})()`
            : `${FRAME}.contentDocument.querySelector('section[data-page="${at.place.page}"]')?.scrollIntoView({block:'center'})`,
    );
    if (!at.place?.caret) await pause(400);
};

/** Performs one action through real input. Returns false when its target is not to be had
 * (a place with no stop, or one out of view unless `reveal` scrolls it into view first, as a
 * person would), having done nothing. */
export async function perform(b, a, reveal = false) {
    const mods = a.with ?? [];
    if ('key' in a) await b.key(a.key, mods);
    else if ('type' in a) await b.type(a.type);
    else if ('paste' in a) {
        await seedClipboard(b, a.paste);
        await b.key('v', ['Control']);
    } else if ('click' in a) {
        if (!(await pressAt(b, a.click, { count: a.count ?? 1, modifiers: mods }, reveal)))
            return false;
    } else if ('drag' in a) {
        let from = await locate(b, a.drag[0]);
        if (from && !from.visible && reveal) {
            await scrollTo(b, from);
            from = await locate(b, a.drag[0]);
        }
        const to = await locate(b, a.drag[1]);
        if (!from?.visible || !to?.visible) return false;
        await b.clicks(from.left + from.x, from.top + from.y, {
            to: { x: to.left + to.x, y: to.top + to.y },
        });
    } else if ('command' in a) {
        if ((!a.menu || !a.test) && a.keys) {
            // A chord as the command lists it: Ctrl+Shift+1.
            const parts = a.keys.split('+'),
                names = { Ctrl: 'Control', Shift: 'Shift', Alt: 'Alt', Meta: 'Meta' };
            const key = parts.pop();
            await b.key(
                key.length === 1 ? key.toLowerCase() : key,
                parts.map((m) => names[m] ?? m),
            );
            return true;
        }
        if (!a.menu || !a.test) return false;
        await b.clickElement(hook(a.menu));
        await b.reveal(hook(a.test));
        await b.clickElement(hook(a.test));
    } else if ('scroll' in a) {
        const at = await locate(b, a.scroll);
        if (!at) return false;
        await scrollTo(b, at);
    } else throw Error(`Not performed here: ${describe(a)}`);
    return true;
}
