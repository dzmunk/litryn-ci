'use strict';
const litrynPreviewLifetime = { retired: false, geometry: null, listeners: new AbortController() };
window.litrynPreviewLifecycle = Object.freeze({
    retire: () => {
        litrynPreviewLifetime.retired = true;
        litrynPreviewLifetime.listeners.abort();
        litrynPreviewLifetime.geometry?.release();
        litrynPreviewLifetime.geometry = null;
        litrynPreviewLifetime.adoptRoot = null;
        window.litrynPreview?.retire(window.litrynPreview.publication);
    },
});
addEventListener('pagehide', () => window.litrynPreviewLifecycle.retire(), { once: true });
// The page's one keyboard owner (EDITOR_APP "One keyboard owner"): one hidden input field and
// one input adapter for the window's life. Every publication adopted in place binds its
// callbacks to them, so the field keeps focus across each edit landing and a phone's on-screen
// keyboard stays open; it is never disabled. The adapter answers for the publication shown now
// (window.litrynPreview); a publication made but not yet shown, or retired, has no say. Between a
// publication retired by its edit and the next one shown, what is typed goes to the editor's
// continuation, which applies it at the next page's exact caret.
// The caret keys: an arrow or Home/End, extending the selection with Shift, and an arrow with
// Ctrl (Option on a Mac) by word or by paragraph, as Word moves. Null for another key, false for
// a caret key with a modifier that moves nothing.
const CARET_ARROWS = ['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'];
const caretMove = (event) => {
    if (CARET_ARROWS.includes(event.key)) {
        const mac = /Mac|iPhone|iPad|iPod/.test(navigator.platform);
        const unit =
            !event.metaKey &&
            (mac ? event.altKey && !event.ctrlKey : event.ctrlKey && !event.altKey);
        if (!unit && (event.ctrlKey || event.altKey || event.metaKey)) return false;
        return { key: event.key, shift: event.shiftKey, unit };
    }
    if (event.key === 'PageUp' || event.key === 'PageDown') {
        if (event.ctrlKey || event.altKey || event.metaKey) return false;
        return { key: event.key, shift: event.shiftKey, unit: false };
    }
    if (event.key !== 'Home' && event.key !== 'End') return null;
    // Ctrl+Home and Ctrl+End (Cmd on a Mac) go to the story's start and end, as Word does.
    const mac = /Mac|iPhone|iPad|iPod/.test(navigator.platform);
    const unit = mac ? event.metaKey && !event.ctrlKey : event.ctrlKey && !event.metaKey;
    if (event.altKey || (!unit && (event.ctrlKey || event.metaKey))) return false;
    return { key: event.key, shift: event.shiftKey, unit };
};
// The letter pressed with Ctrl alone (Cmd on a Mac), in lower case, or ''.
const controlLetter = (event) => {
    const mac = /Mac|iPhone|iPad|iPod/.test(navigator.platform);
    const unit = mac ? event.metaKey && !event.ctrlKey : event.ctrlKey && !event.metaKey;
    return unit && !event.altKey && !event.shiftKey ? event.key.toLowerCase() : '';
};
// Ctrl+A selects the caret's story: carried in its turn as a caret key's move is.
const STORY_MOVE = Object.freeze({ key: 'a', shift: false, unit: true });
// Whether Backspace or Delete deletes by word, as Word does: with Ctrl (Option on a Mac).
const deletesWord = (event) =>
    !event.metaKey &&
    (/Mac|iPhone|iPad|iPod/.test(navigator.platform)
        ? event.altKey && !event.ctrlKey
        : event.ctrlKey && !event.altKey);
// The press waiting for its page, in its turn before the keys pressed after it.
const HISTORY_INPUT = ['historyUndo', 'historyRedo'];
const litrynKeyboard = (() => {
    let sink = null,
        transport = null;
    const bindings = new Map();
    const bound = () => bindings.get(window.litrynPreview?.publication) ?? null;
    const host = () =>
        document.documentElement.dataset.litrynEditor === 'true' && window.parent !== window
            ? window.parent.litrynEditorFrame
            : null;
    // Keys no shown publication takes, in the editor: the continuation's, as on the page.
    const ACTIONS = { Enter: 1, Backspace: 2, Delete: 3 };
    const between = (event) => {
        const editor = host();
        if (bound() || !editor) return;
        const kind = litrynCaretKey(event);
        if (kind) editor.typed?.(window, kind);
        if (transport.keydown(event) || editor.keydown?.(window, event)) return;
        const action = ACTIONS[event.key];
        const move = caretMove(event);
        if (move !== null) {
            event.preventDefault();
            if (move && event.isTrusted && !event.isComposing)
                editor.pending?.(window, 'move', move);
        } else if (event.key === 'Escape') {
            event.preventDefault();
            editor.pending?.(window, 'cancel');
        } else if (action) {
            event.preventDefault();
            if (!event.isTrusted || event.isComposing) return;
            const plain = !event.ctrlKey && !event.altKey && !event.metaKey;
            if (action !== 1 && deletesWord(event)) editor.pending?.(window, 'word', action);
            else if (plain && action === 1 && event.shiftKey) editor.pending?.(window, 'break');
            else if (plain) editor.pending?.(window, 'action', action);
        } else if (['a', 'c', 'x'].includes(controlLetter(event))) {
            event.preventDefault();
            if (!event.isTrusted || event.isComposing) return;
            const letter = controlLetter(event);
            if (letter === 'a') editor.pending?.(window, 'move', STORY_MOVE);
            else void editor.clipboard?.(window, letter === 'x');
        }
    };
    // A phone's or the browser's own Undo and Redo, as the keys' (`between`).
    const historyBetween = (event) => {
        const editor = host();
        if (bound() || !editor || !HISTORY_INPUT.includes(event.inputType)) return;
        event.preventDefault();
        if (event.isTrusted && !event.isComposing)
            editor.history?.(window, event.inputType === 'historyRedo');
    };
    // A press on a page replaced under it, which no shown publication takes: it waits its turn
    // after what is typed, as the page's own does (`litrynPress`). A finger's press is where it
    // lifts, unless it moved to scroll.
    let finger = null;
    const pressBetween = (event) => {
        const editor = host();
        if (!editor || !event.isTrusted) return;
        const token = window.litrynPreview?.publication ?? null;
        if (event.type === 'pointerdown') {
            finger = null;
            if (event.button !== 0) return;
            if (event.pointerType === 'touch') {
                finger = { id: event.pointerId, x: event.clientX, y: event.clientY, token };
                finger.bound = !!bound();
                finger.until = event.timeStamp + 500;
                return;
            }
            if (bound() || window.litrynPreview?.isActive()) return;
        } else {
            const down = finger;
            finger = null;
            if (
                event.type !== 'pointerup' ||
                down?.id !== event.pointerId ||
                (down.bound && down.token === token && bound()) ||
                event.timeStamp > down.until ||
                Math.hypot(event.clientX - down.x, event.clientY - down.y) > 10
            )
                return;
        }
        const press = litrynPress(event, 1, window.litrynPreview?.pressed(event));
        if (!press) return;
        event.preventDefault();
        editor.pointer?.(window);
        sink.focus({ preventScroll: true });
        editor.pending?.(window, 'move', press);
    };
    const create = () => {
        sink = document.createElement(typeof EditContext === 'function' ? 'div' : 'textarea');
        if (typeof EditContext === 'function') {
            sink.tabIndex = 0;
            sink.setAttribute('role', 'textbox');
            sink.editContext = new EditContext();
        }
        sink.id = 'litryn-input';
        sink.setAttribute('aria-label', 'Committed native text input');
        sink.style.cssText =
            'position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0;pointer-events:none';
        // Outside the body, which an install replaces.
        document.documentElement.append(sink);
        // The keyboard gone from the page hides its caret, a retired page's too, whose own
        // listeners have ended while what was typed on it still lands; the active page shows it
        // again as the keyboard comes back.
        window.addEventListener('blur', () => {
            for (const pane of document.querySelectorAll('#document'))
                pane.dataset.inputFocused = 'false';
        });
        transport = window.litrynNativeInput({
            sink,
            eligible: () => !!bound()?.eligible(),
            selection: () => bound()?.selection() ?? null,
            submit: (...args) => bound()?.submit(...args),
            report: (...args) => bound()?.report(...args),
            caretBounds: () => bound()?.caretBounds() ?? null,
            pending: () => {
                const b = bound();
                return b ? b.pending() : !!host();
            },
            forward: (kind, value) => {
                const b = bound();
                if (b) b.forward?.(kind, value);
                else host()?.pending?.(window, kind, value);
            },
            owner: () => window.litrynPreview?.publication ?? null,
            remove: (forward, word) => {
                const b = bound();
                if (b) b.remove?.(forward, word);
                else host()?.pending?.(window, word ? 'word' : 'action', forward ? 3 : 2);
            },
        });
        sink.addEventListener('keydown', between);
        sink.addEventListener('beforeinput', historyBetween, { capture: true });
        // A kept object handle or drawing surface still owns its press while the page
        // changes. Let it stop the event before picking up unclaimed presses in text.
        for (const type of ['pointerdown', 'pointerup', 'pointercancel'])
            document.addEventListener(type, pressBetween);
    };
    return Object.freeze({
        /** The field and its adapter, made once. */
        get sink() {
            if (!sink) create();
            return sink;
        },
        get transport() {
            if (!sink) create();
            return transport;
        },
        /** Binds a publication's callbacks until `signal` aborts. */
        bind(token, binding, signal) {
            bindings.set(token, binding);
            signal.addEventListener(
                'abort',
                () => {
                    if (bindings.get(token) === binding) bindings.delete(token);
                },
                { once: true },
            );
        },
    });
})();
// What a key does to the caret (native_caret.js): types text, deletes, moves it, or nothing.
const litrynCaretKey = (event) =>
    event.isComposing || event.altKey || event.ctrlKey || event.metaKey
        ? /^(Arrow|Home|End|Page)/.test(event.key)
            ? 'move'
            : null
        : event.key === 'Backspace' || event.key === 'Delete'
          ? 'delete'
          : event.key.length === 1 || event.key === 'Enter'
            ? 'insert'
            : /^(Arrow|Home|End|Page)/.test(event.key)
              ? 'move'
              : null;
// A press on a pending page (PUBLISHING "Update transport"), in that page's own
// coordinates: it waits for a publication in which the page is exact, which takes it as it is
// adopted, unless another press or Escape comes first; a key pressed meanwhile follows it.
let litrynHeldPress = null;
// Who placed the view last (EDITOR_APP "The caret"). What the person types, a caret key or a
// command's key, and from anywhere a command that changes content at the caret or shows a place
// (commands/registry.ts `shows`), ask for the caret in sight, however late its page lands; their
// wheel, scrollbar or touch scroll after it (from when it moves the view, though heard a frame
// later), or a zoom, ends that until they act again, as a caret they took away stays away
// (`litrynShownCaret`). A press asks for nothing: its caret stands where they look. One order
// counts both, the window's and its successor's.
window.litrynView = (() => {
    let order = 0,
        acted = 0,
        left = 0,
        wheel = 0, // the wheel whose scrolling goes on, which an act may follow
        turned = 0, // when it last turned or scrolled, in milliseconds
        own = null, // where the editor itself last put the view
        // Where the view stood when its last scroll was heard or the editor put it: a scroll is
        // heard only at the next frame, and one made before then has left already.
        heard = [window.scrollX, window.scrollY],
        // A scroll is heard at the next frame, after a key pressed meanwhile: one heard then was
        // made before the act, or by it, never a step away from what it asked.
        asking = false;
    const passive = { capture: true, passive: true };
    const act = () => {
        acted = ++order;
        if (asking) return;
        asking = true;
        requestAnimationFrame(() => {
            asking = false;
        });
    };
    addEventListener('keydown', (event) => litrynCaretKey(event) && act(), passive);
    for (const type of ['beforeinput', 'paste', 'drop']) addEventListener(type, act, passive);
    addEventListener(
        'wheel',
        () => {
            left = wheel = ++order;
            turned = performance.now();
        },
        passive,
    );
    addEventListener(
        'scroll',
        () => {
            heard = [window.scrollX, window.scrollY];
            if (own && window.scrollX === own[0] && window.scrollY === own[1]) return;
            own = null;
            // A wheel's scrolling runs on after it, past a key pressed meanwhile.
            const now = performance.now();
            if (wheel && now - turned < 500) turned = now;
            else if (!asking) {
                wheel = 0;
                left = ++order;
            }
        },
        passive,
    );
    return Object.freeze({
        act,
        // A zoom, which need not scroll.
        leave: () => {
            left = ++order;
        },
        left: () =>
            left > acted ||
            (!asking && (window.scrollX !== heard[0] || window.scrollY !== heard[1])),
        placed: () => {
            own = heard = [window.scrollX, window.scrollY];
        },
        // The window that takes another's place takes its order, and stands where the editor put
        // it: where the other stood.
        state: () => [order, acted, left],
        follow: (state) => {
            [order, acted, left] = state;
            own = heard = [window.scrollX, window.scrollY];
        },
    });
})();
// The caret shown, by its stops' places (null: the person took it away), the column it keeps going
// up and down, and the document and revision it stands in. A later publication of that same
// revision (pages left pending completed, PUBLISHING "Pending pages") takes it where it stands
// rather than the edit's relocation.
let litrynShownCaret = null;
// A press carried behind what is typed (a caret move the editor gives back in its turn): the place
// in the text under it (litrynTextPlaces), or with no text there the point on its page in that
// page's own coordinates; its keys, and how many presses in a row it makes.
const litrynPress = (event, count, place = null, drag = false) => {
    const svg =
        event.target?.closest?.('svg.page') ??
        document
            .elementsFromPoint(event.clientX, event.clientY)
            .map((element) => element.closest?.('svg.page'))
            .find(Boolean);
    const page = litrynCurrentPaint?.pages.findIndex((p) => p.svg === svg) ?? -1;
    const matrix = page < 0 ? null : svg.getScreenCTM();
    if (!matrix) return null;
    const at = new DOMPoint(event.clientX, event.clientY).matrixTransform(
        DOMMatrix.fromMatrix(matrix).inverse(),
    );
    if (!Number.isFinite(at.x) || !Number.isFinite(at.y)) return null;
    const { shiftKey, altKey, ctrlKey, metaKey } = event;
    const keys = { shiftKey, altKey, ctrlKey, metaKey };
    // Its pointer too, which the editor follows while the press waits (EDITOR_APP "A press that
    // meets pending work").
    const pointer = event.pointerId ?? 0,
        client = [event.clientX, event.clientY],
        down = event.type === 'pointerdown';
    const press = { place, page, x: at.x, y: at.y, count, keys, drag, pointer, client, down };
    return { key: 'press', shift: shiftKey, unit: false, press };
};
// Presses in a row: within half a second and 4 pixels of the one before, as a double click
// counts (a pointerdown's own `detail` is 0 in some browsers), in the same revision (`text`, its
// source and revision): the one before is kept across the publications of that revision this page
// installs, so a double click a completion of pending pages lands between still counts two, and an
// edit between two presses makes the second a press of its own.
let litrynLastPress = null;
const litrynPressCount = (event, text) => {
    const last = litrynLastPress;
    const near =
        last &&
        last.text === text &&
        event.timeStamp - last.time < 500 &&
        Math.abs(event.clientX - last.x) <= 4 &&
        Math.abs(event.clientY - last.y) <= 4;
    const count = Math.max(event.detail || 0, near ? last.count + 1 : 1);
    litrynLastPress = { text, time: event.timeStamp, x: event.clientX, y: event.clientY, count };
    return count;
};
const litrynHoldPress = (press) => {
    litrynHeldPress = press;
    if (press) document.documentElement.dataset.pressWaiting = '';
    else delete document.documentElement.dataset.pressWaiting;
};
const litrynBuildPreview = async (
    root,
    artifactUrl,
    litrynPreviewLifetime,
    suppliedData = null,
    // The supplied snapshot with every unit parsed (litrynSnapshotParts), when first asked.
    completeData = null,
) => {
    const rawEditorHost =
        document.documentElement.dataset.litrynEditor === 'true' && window.parent !== window
            ? window.parent.litrynEditorFrame
            : null;
    // A persistent realm no longer makes Window identity a publication token.
    // Bind every outgoing callback to this exact active publication instead.
    const associated = () => active && window.litrynPreview?.publication === pageToken;
    const editorHost = rawEditorHost
        ? Object.freeze({
              pointer: (win) => {
                  if (associated()) rawEditorHost.pointer?.(win);
              },
              report: (win, text) => {
                  if (associated()) rawEditorHost.report?.(win, text);
              },
              // False when the editor leaves the keyboard in a field the person went to.
              selection: (win, person) =>
                  associated() ? rawEditorHost.selection(win, person) : undefined,
              history: (win, redo) => {
                  if (associated()) rawEditorHost.history(win, redo);
              },
              clipboard: (win, cut) =>
                  associated() ? rawEditorHost.clipboard(win, cut) : Promise.resolve(),
              keydown: (win, event) => (associated() ? rawEditorHost.keydown(win, event) : false),
              typed: (win, kind) => {
                  if (associated()) rawEditorHost.typed?.(win, kind);
              },
              defer: (...deletion) => {
                  if (associated()) rawEditorHost.defer(...deletion);
              },
              ready: (win) => {
                  if (associated()) rawEditorHost.ready(win);
              },
              problem: (win, invocation, x, y) => {
                  if (associated()) rawEditorHost.problem?.(win, invocation, x, y);
              },
              // Whether the editor's continuation holds input typed meanwhile.
              continuing: (win) => associated() && !!rawEditorHost.continuing?.(win),
              // Whether the page's text stays as it is while the editor answers other work.
              settling: (win) => associated() && !!rawEditorHost.settling?.(win),
              // Input typed while an edit lands, for the continuation: text, a paste, an
              // action (Enter 1, Backspace 2, Delete 3) or a cancel.
              pending: (win, kind, value) => {
                  if (associated()) rawEditorHost.pending?.(win, kind, value);
              },
              // A caret key ('move', its page in it) or a deletion ('action', or 'word' by word,
              // and the page it reaches) that reaches a page still pending, made once that page
              // is exact.
              complete: (win, kind, value, ask) => {
                  if (associated()) rawEditorHost.complete?.(win, kind, value, ask);
              },
              submit: (...edit) =>
                  associated()
                      ? rawEditorHost.submit(...edit)
                      : Promise.resolve({ committed: false }),
              // A page's size and margins, inches, as the editor read them; null before then.
              margins: (win, page) => (associated() ? rawEditorHost.margins?.(win, page) : null),
              // Text typed on a page whose header or footer shows none or nothing.
              marginTyped: (win, page, field, text) => {
                  if (associated()) rawEditorHost.marginTyped?.(win, page, field, text);
              },
          })
        : null;
    performance.mark('litryn-preview-start');
    // A complete publication's snapshot is admitted in two parts: its head now (identities,
    // story headers, components and calls), its stories' text, mappings, contexts and source when
    // first asked (litrynSnapshotHead). A selected story's is read whole.
    const raw = suppliedData || JSON.parse(root.querySelector('#snapshot').textContent);
    const head = window.litrynSnapshotHead(raw);
    let whole = head ? null : window.litrynSnapshot(raw);
    const data = head || whole;
    if (!data.native) throw Error('Native editor packet required');
    const integer = (x) => Number.isSafeInteger(x) && x >= 0;
    const bounded = (a) => Array.isArray(a);
    const unhex = (s) => {
        if (typeof s !== 'string' || s.length % 2) throw Error('Invalid byte data');
        // Packet-sized transport: decode directly into its final byte buffer.
        // match(/../g) creates one temporary string per byte on every frame.
        const out = new Uint8Array(s.length / 2);
        const digit = (c) => (c >= 48 && c <= 57 ? c - 48 : c >= 97 && c <= 102 ? c - 87 : -1);
        for (let i = 0; i < out.length; ++i) {
            const high = digit(s.charCodeAt(i * 2)),
                low = digit(s.charCodeAt(i * 2 + 1));
            if (high < 0 || low < 0) throw Error('Invalid byte data');
            out[i] = high * 16 + low;
        }
        return out;
    };
    const decoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });
    const decode = (s) => decoder.decode(unhex(s));
    if (![2, 3].includes(data.version) || !bounded(data.components) || !bounded(data.calls))
        throw Error('Invalid snapshot');
    let pane = root.querySelector('#document');
    const nav = root.querySelector('#components'),
        inspector = root.querySelector('#inspector'),
        excerpt = root.querySelector('#source');
    const paneListeners = [];
    const listenPane = (type, listener) => {
        const options = { signal: litrynPreviewLifetime.listeners.signal };
        paneListeners.push([type, listener, options]);
        pane.addEventListener(type, listener, options);
    };
    litrynPreviewLifetime.adoptRoot = (nextRoot, nextPane) => {
        for (const [type, listener, options] of paneListeners)
            pane.removeEventListener(type, listener, options);
        root = nextRoot;
        pane = nextPane;
        for (const args of paneListeners) pane.addEventListener(...args);
    };
    performance.mark('litryn-preview-snapshot');
    litrynPreviewLifetime.generation = new URL(artifactUrl).pathname.split('/')[4];
    const geometry = await window.litrynNativeGeometry(data, pane, unhex, litrynPreviewLifetime);
    litrynPreviewLifetime.geometry = geometry;
    if (litrynPreviewLifetime.retired) {
        geometry?.release();
        return;
    }
    const pageToken =
        data.publication +
        ':' +
        Array.from(crypto.getRandomValues(new Uint32Array(4)), (x) => x.toString(16)).join('-');
    const buttons = [];
    let selected = null,
        inspections = 0,
        active = true,
        editController = null;
    const inRange = (s, n, total) => integer(s) && integer(n) && s <= total && n <= total - s;
    for (const [i, c] of data.components.entries()) {
        if (
            !Array.isArray(c) ||
            c.length !== 5 ||
            !integer(c[0]) ||
            c[0] >= data.calls.length ||
            !integer(c[3]) ||
            c[3] <= i ||
            c[3] > data.components.length ||
            (c[1] !== null && (!integer(c[1]) || c[1] >= i)) ||
            !integer(c[2]) ||
            c[2] > i
        )
            throw Error('Invalid component');
    }
    // The components standing in for problems (LANGUAGE "Problems and their stand-ins"), which
    // the page marks.
    const problemComponents = data.components.flatMap((c, i) =>
        data.calls[c[0]].problem === true ? [i] : [],
    );
    // The stories' text, source, paragraphs and each component's coverage, admitted when first
    // asked; a snapshot that fails then refuses that inspection, never the publication's editing.
    let held = null;
    const inspectionData = () => {
        if (held) return held;
        if (!whole) whole = window.litrynSnapshot(completeData ? completeData() : raw);
        const full = whole;
        if (
            !['paragraphs', 'items', 'contexts', 'components', 'mappings', 'calls'].every((k) =>
                bounded(full[k]),
            ) ||
            full.components.length !== data.components.length ||
            full.calls.length !== data.calls.length
        )
            throw Error('Invalid snapshot');
        const text = unhex(full.text),
            source = unhex(full.source);
        if (BigInt(full.sourceLength) !== BigInt(source.length))
            throw Error('Source length mismatch');
        const paragraphs = [],
            coverage = data.components.map(() => []);
        for (const [pi, p] of full.paragraphs.entries()) {
            if (
                !Array.isArray(p) ||
                !inRange(p[0], p[1], text.length) ||
                !inRange(p[2], p[3], full.items.length) ||
                !inRange(p[4], p[5], full.mappings.length)
            )
                throw Error('Invalid paragraph');
            const pr = { start: p[0], length: p[1] };
            paragraphs.push(pr);
            for (let i = p[4]; i < p[4] + p[5]; ++i) {
                const m = full.mappings[i];
                if (
                    !inRange(m.start, m.length, text.length) ||
                    m.start < p[0] ||
                    m.start + m.length > p[0] + p[1] ||
                    (m.component !== null &&
                        (!integer(m.component) || m.component >= data.components.length))
                )
                    throw Error('Invalid mapping');
                if (m.component !== null) coverage[m.component].push({ ...m, paragraph: pi });
            }
        }
        held = { text, source, paragraphs, coverage, contexts: full.contexts };
        return held;
    };
    // Coverage remains nearest-owner records; preorder subtree intervals identify
    // enclosing selection without copying ancestry into each contributor.
    const sourceRange = (r) => {
        if (!active) return null;
        if (!Array.isArray(r) || r.length !== 2) throw Error('Invalid source range');
        const start = BigInt(r[0]),
            length = BigInt(r[1]);
        const { source } = inspectionData();
        if (start < 0n || length < 0n || start + length > BigInt(source.length))
            throw Error('Source range outside snapshot');
        const n = Number(length > 4096n ? 4096n : length),
            bytes = source.subarray(Number(start), Number(start) + n);
        // Exact byte display, preserving newline encodings and invalid/NUL bytes.
        let display = '';
        for (const b of bytes)
            display +=
                b === 10
                    ? '\\n\n'
                    : b === 13
                      ? '\\r'
                      : b === 9
                        ? '\\t'
                        : b >= 32 && b < 127
                          ? String.fromCharCode(b)
                          : '\\x' + b.toString(16).padStart(2, '0');
        return `Source ${data.sourceId}, revision ${data.revision}, bytes [${start}, ${start + length})\n${display}${length > 4096n ? '\n[truncated after 4096 bytes]' : ''}`;
    };
    const line = (label, value) => {
        const p = document.createElement('p');
        const strong = document.createElement('strong');
        strong.textContent = label + ': ';
        p.append(strong, document.createTextNode(value));
        inspector.append(p);
        if (label.endsWith('refused')) editorHost?.report?.(window, `${label}: ${value}`);
    };
    const action = (label, fn, parent = inspector) => {
        const b = document.createElement('button');
        b.textContent = label;
        b.addEventListener('click', (event) => {
            if (active) fn(event);
        });
        parent.append(b);
        return b;
    };
    const exact = (r) => (r[2] ? '-' : '') + r[0] + '/' + r[1];
    const formatValue = (v) => {
        if (v === null) return 'absent';
        if (typeof v === 'boolean') return String(v);
        if (Object.hasOwn(v, 'bytes'))
            return JSON.stringify(decode(v.bytes)) + ' (UTF-8 bytes: ' + v.bytes + ')';
        if (Object.hasOwn(v, 'list')) return '[' + v.list.map(formatValue).join(', ') + ']';
        if (Object.hasOwn(v, 'rgb')) return '#' + v.rgb.toString(16).padStart(6, '0');
        if (Object.hasOwn(v, 'coefficients'))
            return (
                ['Number', 'Length', 'Percentage', 'Angle'][v.kind] +
                ' [' +
                v.coefficients.map(exact).join(', ') +
                ']'
            );
        return `Content input ${v.ordinal}, handle ${v.handle}, caller ${v.identity}/${v.version} (opaque source reference)`;
    };
    const clearInspection = () => {
        geometry.clear();
        selected = null;
        buttons.forEach((b) => b.setAttribute('aria-pressed', 'false'));
        inspector.replaceChildren();
        excerpt.textContent = '';
    };
    const clear = () => {
        if (!active) return;
        editClear();
        clearInspection();
    };
    const select = (target, requestContext = true) => {
        if (
            !active ||
            (editorHost && !associated()) ||
            !target ||
            target.publication !== pageToken ||
            !integer(target.component) ||
            target.component >= data.components.length
        )
            return false;
        clear();
        let inspected;
        try {
            inspected = inspectionData();
        } catch (error) {
            line('Inspection refused', 'Publication snapshot: ' + error.message);
            return false;
        }
        let nativeCoverage = null;
        try {
            nativeCoverage = geometry.select(target.component, requestContext);
        } catch (error) {
            line(requestContext ? 'Inspection refused' : 'Component coverage', error.message);
            if (!requestContext) action('Load complete component coverage', () => select(target));
            return false;
        }
        ++inspections;
        selected = target.component;
        const c = data.components[selected],
            call = data.calls[c[0]],
            route = call.route;
        buttons[selected].setAttribute('aria-pressed', 'true');
        line('Written command', decode(route[0].name));
        line(
            'Canonical implementation',
            route.at(-1).native === null
                ? decode(route.at(-1).name) + ' (Lua definition)'
                : ['Text', 'Sequence', 'Strong', 'Emphasis', 'Strike', 'Style'][
                      route.at(-1).native
                  ] + ' (native presentation)',
        );
        line(
            'Occurrence',
            `${selected}; source call ${c[0]} (${call.appearances} appearance(s)); evaluation ${data.evaluation}; publication ${data.publication}`,
        );
        line(
            'Editing',
            data.native.edits
                ? 'Component selection grants no edit authority. Click one explicitly forwarded Text supplier.'
                : 'Generated component; direct editing not enabled. Input dependencies do not imply an inverse edit.',
        );
        line(
            'Source',
            `${data.sourceId} / revision ${data.revision} / length ${data.sourceLength}; invocation [${call.invocation[0]}, +${call.invocation[1]})`,
        );
        line('Definition route', route.map((d) => decode(d.name) + ' #' + d.ordinal).join(' → '));
        if (c[1] !== null)
            action('Select parent', () => select({ publication: pageToken, component: c[1] }));
        for (let i = selected + 1; i < c[3]; ++i)
            if (data.components[i][1] === selected)
                action(
                    `Inspect child ${i}: ${decode(data.calls[data.components[i][0]].route[0].name)}`,
                    () => select({ publication: pageToken, component: i }),
                );
        action('Show invocation source', () => {
            excerpt.textContent = sourceRange(call.invocation);
        });
        // A library's setup lives in its own file, not this document's source.
        if (call.setup)
            action('Show setup source', () => {
                excerpt.textContent = sourceRange(call.setup);
            });
        for (const f of call.fields) {
            line(
                decode(f.name) +
                    ' · ' +
                    [
                        'String',
                        'Boolean',
                        'Number',
                        'Length',
                        'Percentage',
                        'Angle',
                        'Content',
                        'Symbol',
                        'Colour',
                        'Paint',
                        'Geometry',
                        'List',
                    ][f.type] +
                    ' · ' +
                    ['supplied', 'defaulted', 'absent'][f.presence],
                formatValue(f.value),
            );
            if (f.origin)
                action('Show input source: ' + decode(f.name), () => {
                    excerpt.textContent = sourceRange(f.origin);
                });
        }
        const contexts = new Set(),
            evidence = [];
        for (let i = selected; i < c[3]; ++i)
            for (const m of inspected.coverage[i]) {
                contexts.add(m.context);
                evidence.push(m);
            }
        line(
            'Presentation',
            contexts.size > 1
                ? 'Multiple resolved contexts (shown below)'
                : 'Resolved receiving context',
        );
        for (const id of contexts) {
            const s = inspected.contexts[id];
            line(
                `Context ${id}`,
                `${s.pt}pt; exact ${exact(s.exact)} inch; requested family ${JSON.stringify(decode(s.family))}; supplied native font resources; ${decode(s.language)}; ${s.bold ? 'bold' : 'normal'} / ${s.italic ? 'italic' : 'upright'}${s.strike ? ' / strike' : ''}; suppliers [domain, rank, contribution, em basis] ${JSON.stringify(s.suppliers)}`,
            );
        }
        if (!nativeCoverage) line('Visible coverage', 'Empty; no document placeholder or caret.');
        line(
            'Contributors',
            `${evidence.length} records, including suppressed whitespace; authored/generated/source-trivia are separate domains.`,
        );
        const details = document.createElement('details'),
            summary = document.createElement('summary'),
            origins = document.createElement('pre');
        summary.textContent = 'Inspect contribution ranges (up to 64 records)';
        origins.textContent =
            JSON.stringify(evidence.slice(0, 64), null, 2) +
            (evidence.length > 64 ? '\n[remaining records omitted from this bounded excerpt]' : '');
        details.append(summary, origins);
        inspector.append(details);
        return true;
    };
    for (const [i, c] of data.components.entries()) {
        const b = action(
            `${i}: ${decode(data.calls[c[0]].route[0].name)} · source call ${c[0]}`,
            () => select({ publication: pageToken, component: i }),
            nav,
        );
        b.dataset.component = String(i);
        b.setAttribute('aria-pressed', 'false');
        buttons.push(b);
    }
    root.querySelector('#clear').addEventListener('click', clear);
    // A selection made by unit (a double click's word, a triple click's paragraph, a Ctrl+click's
    // sentence): dragging from it and Shift+click extend it by that unit, from the unit first
    // selected. It holds while the selection it made stands.
    let unitSelection = null;
    let nativeSelection = null,
        // A finger's selection handles and menu (native_touch.js), following the selection.
        touchSelection = null,
        dragging = false,
        inputSink = null,
        marginPlace = null,
        preferredX = null,
        inputTransport = null;
    const editable = Boolean(data.native.edits);
    // Headers and footers on the page (EDITING "Headers and footers on the page"): as in Word, a
    // double click takes their text's caret, and the page's other text dims while it holds it;
    // Escape or a click in that text goes back. Where a page shows none, a double click in its
    // margin holds a caret there (`marginPlace`) and the first key typed writes it.
    const MARGIN_FIELDS = { 686561646572: 'header', '666f6f746572': 'footer' };
    const marginOf = (id) => {
        const s = geometry.stop(id);
        const field = MARGIN_FIELDS[data.native.edits?.[s.target]?.[3]];
        return field ? { page: s.page, field } : null;
    };
    const marginNow = () => (nativeSelection ? marginOf(nativeSelection.focus) : marginPlace);
    const pageMargins = (page) => {
        const m = editorHost?.margins?.(window, page);
        return m && [m.width, m.height, m.top, m.bottom, m.left, m.right].every(Number.isFinite)
            ? m
            : null;
    };
    // The page under a press and the press's place on it, inches from its top left.
    const pagePoint = (event) => {
        const svg = event.target?.closest?.('svg.page');
        const page = litrynCurrentPaint?.pages.findIndex((p) => p.svg === svg) ?? -1;
        const matrix = page < 0 ? null : svg.getScreenCTM?.();
        if (!matrix) return null;
        const at = new DOMPoint(event.clientX, event.clientY).matrixTransform(matrix.inverse());
        return Number.isFinite(at.x) && Number.isFinite(at.y) ? { page, x: at.x, y: at.y } : null;
    };
    const SVG = 'http://www.w3.org/2000/svg';
    function marginShade() {
        for (const old of document.querySelectorAll('[data-margin-shade]')) old.remove();
        const at = marginNow();
        const svg = at && litrynCurrentPaint?.pages[at.page]?.svg;
        const m = svg && pageMargins(at.page);
        if (!m) return;
        const band = at.field === 'header' ? [0, m.top] : [m.height - m.bottom, m.height];
        const shade = document.createElementNS(SVG, 'path');
        shade.setAttribute('data-margin-shade', at.field);
        shade.setAttribute(
            'd',
            `M0 0H${m.width}V${m.height}H0Z M0 ${band[0]}H${m.width}V${band[1]}H0Z`,
        );
        shade.setAttribute('fill', '#fff');
        shade.setAttribute('fill-opacity', '0.6');
        shade.setAttribute('fill-rule', 'evenodd');
        shade.setAttribute('pointer-events', 'none');
        svg.append(shade);
        if (nativeSelection) return;
        // The held caret where the text will stand: centred, at the side of the header's area
        // nearest the text (LANGUAGE "Headers and footers").
        const x = (m.left + m.width - m.right) / 2,
            y = at.field === 'header' ? (m.top * 2) / 3 - 0.15 : m.height - (m.bottom * 2) / 3;
        const caret = document.createElementNS(SVG, 'line');
        caret.setAttribute('data-margin-shade', 'caret');
        for (const [name, value] of [
            ['x1', x],
            ['x2', x],
            ['y1', y],
            ['y2', y + 0.15],
            ['stroke', 'currentColor'],
            ['stroke-width', 0.01],
            ['pointer-events', 'none'],
        ])
            caret.setAttribute(name, String(value));
        svg.append(caret);
    }
    const editClear = (keepPaint = false) => {
        inputTransport?.selectionChanged();
        nativeSelection = null;
        marginPlace = null;
        preferredX = null;
        dragging = false;
        if (!keepPaint) geometry.editClear();
        marginShade();
        touchSelection?.update();
    };
    // The person took the caret away (Escape, a press on no text, Document Settings): a later
    // publication of this same revision brings none back.
    const dropCaret = () => {
        editClear();
        shownStops = null;
        litrynShownCaret = {
            document: location.pathname.split('/')[3],
            revision: data.revision,
            places: null,
            column: null,
        };
    };
    // Copy, or Cut, of the selection through the editor (Ctrl+C/X, the sink's own copy and cut, a
    // finger's menu).
    const toClipboard = (cut) => {
        // While an edit lands or pages complete, it waits for the selection the page shows next.
        const waits = pendingInput() || !!editorHost?.settling(window);
        if (inputTransport?.observe().hasIntent || (editController && !waits)) {
            editorHost?.report?.(window, 'Clipboard refused: finish pending native input first.');
            return;
        }
        if (!editorHost || !(waits || window.litrynPreview?.commandSelection(pageToken))) {
            editorHost?.report?.(window, 'Clipboard refused: select current native text.');
            return;
        }
        if (cut) litrynView.act();
        void editorHost.clipboard(window, cut);
    };
    const editHit = (result) => {
        if (!editable) return;
        const messages = [
            'Generated output; no edit lens.',
            '',
            'Authored provenance exists without an admitted visual editing capability.',
            'Repeated source input; direct editing requires an explicit repeat policy.',
            'Multiple visual suppliers; no native caret is inferred.',
        ];
        if (!result?.caret) {
            line(
                'Editing',
                messages[result?.editState || 0] || 'No exact native cluster-edge caret.',
            );
            return;
        }
        line(
            'Editing',
            `Admitted source target ${result.caret.target}; native cluster-edge caret/range.`,
        );
    };
    // Native stops and lines are in a frame's local coordinates. The parent states each frame's
    // matrix from the graph of this revision; only a singular frame is refused, with its reason. A
    // page with a transform and no list yet refuses too: the list arrives with that same graph.
    // Until that list arrives (or the parent settles that none will), such a page is not ready for
    // keys that need its stops: edit keys are handed to the parent's pending input, which applies
    // them at the exact caret once the page is ready; other keys and clicks are refused visibly.
    let frameList = null,
        framesSettled = false,
        textRefused = null;
    const framesPending = () =>
        data.version === 3 &&
        !frameList &&
        !framesSettled &&
        !!document.querySelector('svg.page g[data-scope][transform]');
    const refusedStop = (id) => {
        if (data.version !== 3) return false;
        if (!frameList) return !!document.querySelector('svg.page g[data-scope][transform]');
        return geometry.frameOfStop(geometry.stop(id))?.state === 'refused';
    };
    const updating = 'Document updating: this page is not yet placed; wait for its caret.';
    const refuseStop = (id) => {
        if (!frameList || !textRefused) {
            const why = framesPending()
                ? updating
                : 'This page has no frame positions; its text stays editable in Source.';
            if (editorHost) editorHost.report?.(window, why);
            else line('Edit refused', why);
            return;
        }
        textRefused(geometry.frameOfStop(geometry.stop(id))?.id ?? null);
    };
    // Navigation moves among stops, which need no frame: before the page is placed a move is
    // made and painted once placed, where setFrameMap checks it as it checks a relocated caret.
    // Into a refused frame it is refused visibly.
    const navigable = (next) => {
        if (next === null) return false;
        // A caret key keeps to the text it is in: the body, or one page's header or footer.
        const to = marginOf(next),
            from = marginNow();
        if (to?.page !== from?.page || to?.field !== from?.field) return false;
        if (framesPending() || !refusedStop(next)) return true;
        refuseStop(next);
        return false;
    };
    // While an edit lands, the editor's continuation takes what is typed meanwhile
    // (EDITOR_APP "One keyboard owner").
    const pendingInput = () => !!editorHost && (!!editController || editorHost.continuing(window));
    // A key the page cannot take here and now goes to the editor, which carries it to the page's
    // next caret or says why it cannot: while an edit lands, or with no caret on a page being
    // replaced (EDITOR_APP "One keyboard owner").
    const handOver = () => !!editorHost && (pendingInput() || !nativeSelection);
    // An edit is handed over too while the editor answers other work on the text shown (its
    // pages completed): it lands at the caret the page shows next.
    const handOverEdit = () => handOver() || (!!editorHost && editorHost.settling(window));
    // A key that no in-flight edit or caret can take is refused visibly, never dropped.
    const refuseKey = () => {
        const why =
            editController || pendingInput()
                ? 'Document updating: the key was refused while an edit lands.'
                : 'No native caret: the key was refused. Click text to place one.';
        if (editorHost) editorHost.report?.(window, why);
        else line('Edit refused', why);
    };
    // The view scrolls the least that shows the caret (a selection's moving end) with about two
    // lines round it, in this page's own window only, the editor round the frame staying where it
    // is (EDITOR_APP "The caret"). A caret not drawn yet (its frame not placed) is shown once it
    // is drawn. A view the person has scrolled since they last acted stays (litrynView).
    let revealWanted = false;
    const revealCaret = () => {
        revealWanted = false;
        if (litrynView.left()) return;
        const c = root.querySelector('[data-native-edit=caret]')?.getBoundingClientRect();
        revealWanted = !c;
        if (!c) return;
        const { clientWidth: width, clientHeight: height } = document.documentElement;
        const line = Math.max(c.height, c.width);
        const by = (low, high, extent, margin) => {
            const m = Math.max(0, Math.min(margin, (extent - (high - low)) / 2));
            return low - m < 0
                ? low - m
                : high + m > extent
                  ? Math.min(low - m, high + m - extent)
                  : 0;
        };
        const dx = by(c.left, c.right, width, line),
            dy = by(c.top, c.bottom, height, 2 * line);
        if (!dx && !dy) return;
        window.scrollBy(dx, dy);
        litrynView.placed();
    };
    // The keyboard comes to the caret: the editor gives this page's frame the focus, then its
    // input takes it. A sandboxed frame focuses its own input only while it holds the focus or
    // on a press (here or in the editor round it): a caret placed with neither, the editor's
    // window in the background, takes the keyboard when the window comes forward with this
    // frame focused.
    let keyboardWanted = false;
    const focusSink = () => {
        keyboardWanted = false;
        inputSink?.focus({ preventScroll: true });
        inputTransport?.position();
        return true;
    };
    // Whether the input took the keyboard. `person`: the selection is the person's own, by a press
    // or a key on this page, which takes the editor's pane too; one the page moves by itself (a
    // restore on install or adoption, a reveal, a placement the editor asked for) leaves the pane
    // where it is.
    const takeKeyboard = (person = false) => {
        keyboardWanted = false;
        // The editor leaves the keyboard in a field or list of its own the person has gone to
        // since, press or not: their keys go where they put them.
        if (editorHost?.selection(window, person) === false) return false;
        const pressed = navigator.userActivation?.isActive ?? true;
        if (!editorHost || document.hasFocus() || pressed) return focusSink();
        keyboardWanted = true;
        return false;
    };
    window.addEventListener('focus', () => {
        if (keyboardWanted && (nativeSelection || marginPlace) && !editController) focusSink();
    });
    // The place in the text under a press, on this page or on what it last showed while the edit it
    // sent lands.
    let shownStops = null;
    const pressed = (event) => geometry.pressed(event, shownStops);
    // Whether the keyboard came with the selection; `person` as takeKeyboard's.
    const setRange = (a, f, vertical = false, activate = true, person = true) => {
        const x = geometry.stop(f).x;
        const next = geometry.editRange(a, f);
        revealWanted = false;
        inputTransport?.selectionChanged();
        nativeSelection = next;
        shownStops = [a, next.focus];
        if (!vertical) preferredX = x;
        litrynShownCaret = {
            document: location.pathname.split('/')[3],
            revision: data.revision,
            places: [geometry.stopPlace(a), geometry.stopPlace(f)],
            column: preferredX,
        };
        marginPlace = null;
        marginShade();
        touchSelection?.update();
        if (!activate) return false;
        const took = takeKeyboard(person);
        pane.dataset.inputFocused = String(
            document.hasFocus() && document.activeElement === inputSink,
        );
        return took;
    };
    const submit = async (
        value,
        action = 0,
        expected = nativeSelection,
        encoded = null,
        selection = expected,
        typed = false,
        word = false,
    ) => {
        if (!active) return;
        if (!nativeSelection || editController || nativeSelection !== expected) {
            if (nativeSelection && !editController)
                line('Edit refused', 'The selection changed before the edit was sent.');
            else refuseKey();
            return;
        }
        if (!value.isWellFormed() || /[\x00-\x08\x0b-\x1f\x7f]/.test(value)) {
            line('Edit refused', 'Committed Unicode text without unsupported controls required.');
            return;
        }
        const bytes = encoded ?? new TextEncoder().encode(value);
        if (
            action
                ? bytes.length ||
                  (action !== 1 &&
                      selection === expected &&
                      (!selection.collapsed || selection.anchor !== selection.focus))
                : selection.collapsed && !bytes.length
        )
            return;
        let continuing = false;
        try {
            const parts = new URL(artifactUrl).pathname.split('/');
            if (parts.length !== 6 || parts[2] !== 'artifact')
                throw Error('Edit host association unavailable');
            const request = new Uint8Array(96 + bytes.length),
                v = new DataView(request.buffer);
            v.setUint32(0, 4);
            v.setUint32(4, request.length);
            const ids = [
                parts[3],
                parts[4],
                data.revision,
                data.evaluation,
                data.publication,
                data.evaluation,
                data.native.resources,
                selection.target,
                selection.anchor,
                selection.focus,
            ];
            if (editorHost) {
                // Not disabled: a key the host's pending input does not take reaches this page,
                // which refuses it visibly (refuseKey) instead of losing it to a disabled sink.
                const sending = (editController = new AbortController());
                const reply = await editorHost.submit(
                    window,
                    ids.map(String),
                    action,
                    value,
                    typed,
                    word,
                    () => {
                        if (editController === sending) editController = null;
                    },
                );
                continuing = reply.continuing === true;
                if (reply.committed) {
                    window.litrynPreview.retire(pageToken, true);
                    return;
                }
                return;
            }
            ids.forEach((n, i) => v.setBigUint64(8 + 8 * i, BigInt(n)));
            v.setUint32(88, bytes.length);
            v.setUint32(92, action);
            request.set(bytes, 96);
            editController = new AbortController();
            const timer = setTimeout(() => editController?.abort(), 30000);
            let response;
            try {
                response = await fetch(new URL('../../../edit', location.href), {
                    method: 'POST',
                    headers: { 'Content-Type': 'application/octet-stream' },
                    body: request,
                    signal: editController.signal,
                });
            } finally {
                clearTimeout(timer);
            }
            if (!response.ok)
                throw Error(
                    'Native range refused; source unchanged unless host reports a committed derived failure.',
                );
            const reply = await response.json();
            if (reply.committed) {
                window.litrynPreview.retire(pageToken);
                return;
            }
        } catch (error) {
            if (active) line('Edit refused', error.message);
        } finally {
            editController = null;
            // Unless the person has gone elsewhere since.
            if (active && !continuing && associated() && document.hasFocus())
                inputSink.focus({ preventScroll: true });
        }
    };
    // The stop a deletion from `focus` reaches, or null at a text's edge. By word it takes the
    // text to the word edge Ctrl+Left or Ctrl+Right reaches in the caret's own text; with none
    // there (a text's edge) it deletes as the plain key does, joining paragraphs.
    const deletionStop = (focus, forward, word) => {
        const edge = word ? geometry.wordMove(focus, forward ? 1 : 0) : null;
        return edge !== null && geometry.stop(edge).target === geometry.stop(focus).target
            ? edge
            : geometry.adjacent(focus, forward);
    };
    // The page still pending a deletion from the caret reaches, the one beside the caret's (what
    // it deletes may stand there, where its text holds no stop yet); null when it reaches none.
    const deletionWaits = (forward, word) => {
        if (!litrynPreviewLifetime.pendingPages || !nativeSelection?.collapsed) return null;
        const { focus } = nativeSelection,
            direction = forward ? 1 : 0;
        const next = word
            ? geometry.wordMove(focus, direction)
            : geometry.move(focus, direction, geometry.stop(focus).x);
        return geometry.passesPending(focus, next) ||
            (word && forward && geometry.endsBeforePending(next))
            ? Math.max(0, geometry.stop(focus).page + (forward ? 1 : -1))
            : null;
    };
    // Backspace (forward false) or Delete at the selection, by character or by word: the page's
    // keys and a keyboard's deletion that names no key (an Android keyboard's `beforeinput`
    // `deleteContentBackward` or `deleteWordBackward` after key 229, EDITOR_APP "One
    // keyboard owner") alike.
    const removeAt = (forward, word = false) => {
        if (!active) return;
        const action = forward ? 3 : 2;
        if (handOverEdit()) {
            editorHost.pending(window, word ? 'word' : 'action', action);
            return;
        }
        if (!nativeSelection || editController) {
            refuseKey();
            return;
        }
        // Its neighbour's frame is unknown until the page is placed: the editor's
        // continuation takes the key and applies it at the caret then.
        if (nativeSelection.collapsed && framesPending()) {
            if (editorHost) editorHost.defer(window, action, word);
            else line('Edit refused', updating);
            return;
        }
        try {
            const waits = editorHost ? deletionWaits(forward, word) : null;
            if (waits !== null) {
                editorHost.complete(window, word ? 'word' : 'action', action, waits);
                return;
            }
            if (nativeSelection.collapsed) {
                const focus = nativeSelection.focus;
                const next = deletionStop(focus, forward, word);
                // Typed: held, its deletions are one Undo step (EDITOR_APP "Typing and Undo").
                if (next === null) {
                    void submit('', action, nativeSelection, null, nativeSelection, true, word);
                    return;
                }
                if (refusedStop(next)) {
                    refuseStop(next);
                    return;
                }
                // The key with the range to the stop it reaches: the session moves its far end
                // past a stop inside a grapheme (EDITING "Unicode boundaries").
                const deletion = geometry.editRange(focus, next, false);
                void submit('', action, nativeSelection, null, deletion, true, word);
                return;
            }
            void submit('');
        } catch (error) {
            line('Edit refused', error.message);
        }
    };
    const mac = /Mac|iPhone|iPad|iPod/.test(navigator.platform);
    if (editable) {
        inputSink = litrynKeyboard.sink;
        const listening = { signal: litrynPreviewLifetime.listeners.signal };
        const paintFocus = () => {
            if (active)
                pane.dataset.inputFocused = String(
                    document.hasFocus() && document.activeElement === inputSink,
                );
        };
        for (const target of [inputSink, window])
            for (const type of ['focus', 'blur'])
                target.addEventListener(type, () => queueMicrotask(paintFocus), {
                    signal: litrynPreviewLifetime.listeners.signal,
                });
        pane.dataset.inputFocused = 'false';
        litrynKeyboard.bind(
            pageToken,
            {
                eligible: () => active && !editController && !!(nativeSelection || marginPlace),
                caretBounds: () =>
                    root.querySelector('[data-native-edit="caret"]')?.getBoundingClientRect(),
                // An empty margin holds the same opaque selection through committed input
                // as a text caret. A keydown alone never supplies its first text.
                selection: () => nativeSelection ?? marginPlace,
                submit: (value, selection, bytes, typed = false) => {
                    if (marginPlace && selection === marginPlace) {
                        const { page, field } = marginPlace;
                        dropCaret();
                        editorHost.marginTyped(window, page, field, value);
                        return;
                    }
                    void submit(value, 0, selection, bytes, selection, typed);
                },
                report: line,
                pending: () => !marginPlace && handOverEdit(),
                forward: editorHost
                    ? (kind, value) => editorHost.pending(window, kind, value)
                    : null,
                remove: removeAt,
            },
            litrynPreviewLifetime.listeners.signal,
        );
        // The window's one adapter: what this publication asks of it, only while it is shown.
        const shared = litrynKeyboard.transport;
        inputTransport = Object.freeze({
            cancel: () => associated() && shared.cancel(),
            position: () => associated() && shared.position(),
            selectionChanged: () => associated() && shared.selectionChanged(),
            moved: () => associated() && shared.moved(),
            keydown: (event) => shared.keydown(event),
            observe: () => shared.observe(),
        });
        const clipboard = (event) => {
            if (!associated()) return;
            event.preventDefault();
            if (!event.isTrusted || !active) return;
            toClipboard(event.type === 'cut' || event.key?.toLowerCase() === 'x');
        };
        for (const type of ['copy', 'cut']) inputSink.addEventListener(type, clipboard, listening);
        if (editorHost)
            inputSink.addEventListener(
                'drop',
                (event) => {
                    if (event.isTrusted && associated())
                        editorHost.report?.(
                            window,
                            'Visual drop is not supported. Use Paste for plain text.',
                        );
                },
                listening,
            );
        if (editorHost)
            inputSink.addEventListener(
                'beforeinput',
                (event) => {
                    if (!associated() || !HISTORY_INPUT.includes(event.inputType)) return;
                    event.preventDefault();
                    if (
                        event.isTrusted &&
                        !event.isComposing &&
                        !inputTransport.observe().hasIntent
                    )
                        editorHost.history(window, event.inputType === 'historyRedo');
                },
                { capture: true, ...listening },
            );
        // The input's place follows the caret when the window resizes or the editor scales the
        // pages without a scroll (a pinch, `litryn-view`).
        for (const type of ['resize', 'litryn-view'])
            addEventListener(type, () => inputTransport?.position(), {
                signal: litrynPreviewLifetime.listeners.signal,
            });
        let restTimer = 0;
        inputSink.addEventListener('keydown', (event) => {
            if (!associated()) return;
            if (event.isTrusted && litrynHeldPress && event.key === 'Escape') litrynHoldPress(null);
            const caretKey = litrynCaretKey(event);
            if (caretKey && editorHost) editorHost.typed(window, caretKey);
            else if (caretKey) {
                // A page shown alone rests as the editor does (core/typing_rest.ts).
                window.litrynCaret?.typed(caretKey);
                clearTimeout(restTimer);
                restTimer = setTimeout(() => window.litrynCaret?.rested(), 400);
            }
            if (inputTransport.keydown(event)) return;
            if (editorHost?.keydown(window, event)) return;
            if (event.key === 'Escape') {
                event.preventDefault();
                if (pendingInput()) editorHost.pending(window, 'cancel');
                dropCaret();
                return;
            }
            // A caret key moves the caret here, or is carried while an edit lands (EDITOR_APP
            // "One keyboard owner").
            const move = caretMove(event);
            if (move !== null) {
                event.preventDefault();
                if (!move || !event.isTrusted || event.isComposing || !active) return;
                if (handOver()) editorHost.pending(window, 'move', move);
                else if (!nativeSelection || editController || preferredX === null) refuseKey();
                else moveCaret(move);
                return;
            }
            if (event.key === 'Enter') {
                event.preventDefault();
                if (
                    event.isTrusted &&
                    !event.isComposing &&
                    !event.ctrlKey &&
                    !event.altKey &&
                    !event.metaKey &&
                    active
                ) {
                    // Enter a new paragraph; Shift+Enter a line break, written `\newline` (the
                    // braces end the name before whatever follows), each an Undo step of its own.
                    const lineBreak = event.shiftKey;
                    if (handOverEdit()) {
                        if (lineBreak) editorHost.pending(window, 'break');
                        else editorHost.pending(window, 'action', 1);
                    } else if (!nativeSelection || editController) refuseKey();
                    else if (lineBreak) void submit('\n', 0);
                    else void submit('', 1);
                }
                return;
            }
            if (event.key === 'Backspace' || event.key === 'Delete') {
                event.preventDefault();
                const word = deletesWord(event);
                if (
                    event.isTrusted &&
                    !event.isComposing &&
                    active &&
                    (word || (!event.ctrlKey && !event.altKey && !event.metaKey))
                )
                    removeAt(event.key === 'Delete', word);
                return;
            }
            if (event.ctrlKey || event.altKey || event.metaKey) {
                const letter = controlLetter(event);
                if (letter === 'v') return;
                event.preventDefault();
                if (letter === 'a') {
                    if (!event.isTrusted || event.isComposing || !active) return;
                    if (handOver()) editorHost.pending(window, 'move', STORY_MOVE);
                    else selectStory();
                } else if (letter === 'c' || letter === 'x') clipboard(event);
                return;
            }
        });
    }

    {
        const details = document.createElement('details'),
            summary = document.createElement('summary'),
            transcript = document.createElement('pre');
        summary.textContent = 'Read-only logical text transcript (not a geometry or caret surface)';
        // Written when first opened, from the snapshot's text then admitted.
        details.addEventListener(
            'toggle',
            () => {
                if (!details.open || transcript.textContent) return;
                try {
                    const { text, paragraphs } = inspectionData();
                    transcript.textContent = paragraphs
                        .map((p) => decoder.decode(text.subarray(p.start, p.start + p.length)))
                        .join('\n\n');
                } catch (error) {
                    transcript.textContent = 'Transcript refused: ' + error.message;
                }
            },
            { signal: litrynPreviewLifetime.listeners.signal },
        );
        details.append(summary, transcript);
        nav.append(details);
    }
    // The last problemMarks request, drawn again once the frames are placed.
    let markRequest = null;
    let boxesDrawn = false;
    const drawMarks = () => {
        const { typing, sourceCaret, boxes } = markRequest;
        // A publication with no problem draws nothing: its layer is new and empty.
        if (!problemComponents.length && !boxes.length && !boxesDrawn) return 0;
        boxesDrawn = boxes.length > 0;
        let caret = null;
        try {
            caret = typing && nativeSelection ? geometry.stop(nativeSelection.focus) : null;
        } catch {
            caret = null;
        }
        const byte = typing && !caret ? sourceCaret() : null,
            slack = 4294967296n / 72n;
        let held = 0;
        // A problem's box touching the caret waits as its stand-in's mark does.
        const shown = boxes.filter((mark) => {
            const [start, length] = mark.invocation,
                touches =
                    (byte !== null && byte >= start && byte <= start + length) ||
                    (caret !== null &&
                        caret.page === mark.page &&
                        Number(caret.x) / 4294967296 >= mark.box[0] - 0.05 &&
                        Number(caret.x) / 4294967296 <= mark.box[2] + 0.05 &&
                        Number(caret.top) / 4294967296 < mark.box[3] + 0.05 &&
                        Number(caret.bottom) / 4294967296 > mark.box[1] - 0.05);
            held += touches;
            return !touches;
        });
        geometry.marks(
            problemComponents,
            (component, boxes) => {
                const [start, length] = data.calls[data.components[component][0]].invocation;
                const touches =
                    (byte !== null && byte >= start && byte <= start + length) ||
                    (caret !== null &&
                        boxes.some(
                            (b) =>
                                b.page === caret.page &&
                                caret.x >= b.left - slack &&
                                caret.x <= b.right + slack &&
                                caret.top < b.bottom &&
                                caret.bottom > b.top,
                        ));
                held += touches;
                return touches;
            },
            shown,
        );
        return held;
    };
    const inspectPointer = (event) => {
        if (!active) return;
        let result;
        try {
            result = geometry.point(event);
        } catch (error) {
            clear();
            line('Inspection refused', error.message);
            return;
        }
        if (result?.pending !== undefined) {
            // The caret stays where it is shown: a key pressed while the press waits, waits too.
            clearInspection();
            line('Page updating', 'This page is still being laid out; a press on it waits for it.');
            return result;
        }
        const ids = result?.ids;
        if (ids?.length === 1 && !result.ordinary) {
            select({ publication: pageToken, component: ids[0] }, !result.caret);
            // A problem's stand-in: the editor offers its problems and their fixes there.
            const call = data.calls[data.components[ids[0]][0]];
            if (call.problem === true)
                editorHost?.problem(window, call.invocation, event.clientX, event.clientY);
        } else {
            clear();
            // A problem's box where no text is: the editor offers its problems there.
            const boxed =
                !ids?.length && !result?.caret
                    ? geometry.boxAt(event.clientX, event.clientY)
                    : null;
            if (boxed) editorHost?.problem(window, boxed, event.clientX, event.clientY);
            if (ids?.length) {
                line(
                    'Ambiguous inspection',
                    'Overlapping text or several component contributors. No editable owner is inferred.',
                );
                ids.forEach((id) =>
                    action('Inspect candidate ' + id, () =>
                        select({ publication: pageToken, component: id }),
                    ),
                );
            }
        }
        if (result?.native) line('Native hit', result.native);
        try {
            editHit(result);
        } catch (error) {
            clear();
            line('Edit inspection refused', error.message);
        }
        return result;
    };
    // Ctrl+A: the text of the story holding the caret, from its first target holding text to its
    // last (generated text has no stops, so it is never selected).
    // The first and last caret positions of the story holding stop `id`, or null.
    const storyEdges = (id) => {
        const target = geometry.stop(id).target;
        const story =
            data.version === 3
                ? data.stories?.find(
                      (s) => target >= s.firstTarget && target < s.firstTarget + s.targetCount,
                  )
                : null;
        if (!story) return null;
        let start = null,
            end = null;
        for (let i = 0; i < story.targetCount && start === null; ++i)
            start = geometry.targetEdge(story.firstTarget + i, false);
        for (let i = story.targetCount - 1; i >= 0 && end === null; --i)
            end = geometry.targetEdge(story.firstTarget + i, true);
        // A pending page's text holds no stop, so with pages pending past it an edge may stand on
        // one: it is known only once they are exact.
        const pending = litrynPreviewLifetime.pendingPages;
        const waits = (stop, beyond) =>
            !!pending && (stop === null || beyond(geometry.stop(stop).page).some(Boolean));
        return {
            start,
            end,
            startWaits: waits(start, (page) => pending.slice(0, page + 1)),
            endWaits: waits(end, (page) => pending.slice(page)),
        };
    };
    // A caret key whose move reaches a page still pending goes to the editor, which asks for the
    // page it names (`ask`) and then makes it here (EDITOR_APP "The caret"): the caret is placed
    // only on an exact page, never by a pending page's geometry.
    const awaitPages = (move, ask) => {
        if (!editorHost || !litrynPreviewLifetime.pendingPages) return false;
        const { press } = move;
        editorHost.complete(window, 'move', {
            key: move.key,
            shift: !!move.shift,
            unit: !!move.unit,
            ...(press ? { press } : {}),
            ...(Number.isSafeInteger(ask) && ask >= 0 ? { ask } : {}),
        });
        return true;
    };
    // The page a story's edge waiting may stand on: for its start the first page left pending, for
    // its end (`last`) the last. Once that page is exact the key is made again, asking the next
    // if the edge still waits, so each wait asks a page still pending.
    const pendingEdge = (last) => {
        const pending = litrynPreviewLifetime.pendingPages ?? [];
        return last ? pending.findLastIndex(Boolean) : pending.findIndex(Boolean);
    };
    // The page beside stop `id`'s, down or up: the one a line move past its page reaches.
    const besidePage = (id, down) => geometry.stop(id).page + (down ? 1 : -1);
    const selectStory = (move = STORY_MOVE) => {
        if (!nativeSelection || editController) {
            refuseKey();
            return;
        }
        try {
            const edges = storyEdges(nativeSelection.focus);
            if (
                edges &&
                (edges.startWaits || edges.endWaits) &&
                awaitPages(move, pendingEdge(!edges.startWaits))
            )
                return;
            if (edges && navigable(edges.start) && navigable(edges.end))
                setRange(edges.start, edges.end);
        } catch (error) {
            line('Selection refused', error.message);
        }
    };
    // PageDown (down) and PageUp: the caret a view's height on, below or above, at the column it
    // keeps, and the view with it, as Word moves (by lines, so across pages and frames).
    const pageMove = (move) => {
        const { shift } = move,
            down = move.key === 'PageDown';
        const focus = nativeSelection.focus;
        const height = document.documentElement.clientHeight;
        const from = geometry.stopPoint(focus);
        let next = focus,
            reached = focus;
        // A line at a time: at most a view's worth (a view holds fewer lines than this).
        for (let i = 0; i < 4096; ++i) {
            const stop = geometry.move(next, down ? 3 : 2, preferredX);
            // The view's worth of lines goes on to a page still pending: the move waits for it.
            if (geometry.passesPending(next, stop) && awaitPages(move, besidePage(next, down)))
                return;
            if (stop === null) break;
            next = stop;
            const at = geometry.stopPoint(next);
            if (Math.abs(at.y - from.y) > height) break;
            reached = next;
        }
        // A view taller than the next line's step still moves a line.
        if (reached === focus) reached = next;
        if (reached === focus || !navigable(reached)) return;
        setRange(shift ? nativeSelection.anchor : reached, reached, true);
        const to = geometry.stopPoint(reached);
        window.scrollBy(0, to.y - from.y);
        litrynView.placed();
    };
    // Ctrl+Down and Ctrl+Up: the next paragraph's start, or this one's (the one before's at its
    // start). With Shift, Down extends to this paragraph's end, then to each next one's, so a
    // selection holds whole paragraphs without the next one's start.
    const paragraphKey = (focus, down, shift) => {
        if (!down || !shift) return geometry.unitStep(focus, PARAGRAPH, down);
        const here = geometry.unitRange(focus, PARAGRAPH);
        if (here && geometry.stop(here.end).logical > geometry.stop(focus).logical) return here.end;
        const next = geometry.unitStep(focus, PARAGRAPH, true);
        return next === null ? null : (geometry.unitRange(next, PARAGRAPH)?.end ?? null);
    };
    // A caret key's move: an arrow (Ctrl+Left/Right by word, Ctrl+Up/Down by paragraph, Option
    // on a Mac, as Word moves) or Home/End, extending the selection with Shift.
    const moveCaret = (move) => {
        // Taken as the publication with its page was adopted, or else now.
        moveFocus(move);
        // The view follows the caret a key moved (EDITOR_APP "The caret").
        revealCaret();
    };
    const moveFocus = (move) => {
        const { key, shift, unit } = move;
        try {
            const focus = nativeSelection.focus;
            if (key === 'PageUp' || key === 'PageDown') {
                pageMove(move);
                return;
            }
            if (key === 'a' && unit) {
                selectStory(move);
                return;
            }
            if ((key === 'Home' || key === 'End') && unit) {
                const edges = storyEdges(focus);
                // The story's end may stand on the last page left pending, its start on the
                // first: the one asked for when that end waits.
                if (
                    edges &&
                    (key === 'End' ? edges.endWaits : edges.startWaits) &&
                    awaitPages(move, pendingEdge(key === 'End'))
                )
                    return;
                const next = edges && (key === 'End' ? edges.end : edges.start);
                if (navigable(next)) setRange(shift ? nativeSelection.anchor : next, next);
                return;
            }
            if (key === 'Home' || key === 'End') {
                // The line's first or last native caret position; Shift extends the selection's
                // focus there from its anchor, wherever that is, as a drag to that stop does.
                const next = geometry.lineEdge(focus, key === 'End');
                if (navigable(next)) setRange(shift ? nativeSelection.anchor : next, next);
                return;
            }
            const direction = CARET_ARROWS.indexOf(key);
            const word = unit && direction < 2;
            const paragraph = unit && direction >= 2;
            const next = word
                ? geometry.wordMove(focus, direction)
                : paragraph
                  ? paragraphKey(focus, direction === 3, shift)
                  : geometry.move(focus, direction, preferredX);
            const waits =
                geometry.passesPending(focus, next) ||
                (key === 'ArrowRight' && geometry.endsBeforePending(next));
            if (waits && awaitPages(move, besidePage(focus, direction === 3 || direction === 1)))
                return;
            if (navigable(next))
                setRange(shift ? nativeSelection.anchor : next, next, direction >= 2 && !paragraph);
        } catch (error) {
            line('Navigation refused', error.message);
        }
    };
    // Selection units (native word, sentence and paragraph edges, never browser geometry).
    const WORD = 0,
        SENTENCE = 1,
        PARAGRAPH = 2;
    // The selection from the unit first selected to the one holding `caret`, as a drag or a
    // Shift+click extends it; false when the native edges do not hold that unit.
    const extendByUnit = (caret) => {
        const u = unitSelection;
        const r = geometry.unitRange(caret, u.unit);
        if (!r || refusedStop(r.start) || refusedStop(r.end)) return false;
        if (geometry.stop(r.start).logical >= geometry.stop(u.start).logical)
            setRange(u.start, r.end);
        else setRange(u.end, r.start);
        u.selection = nativeSelection;
        return true;
    };
    // The unit a click selects: a double click a word, a triple click (or more) a paragraph, a
    // Ctrl+click (Cmd+click on a Mac) a sentence; null for a click that places the caret.
    const clickUnit = (event, count) =>
        count === 2
            ? WORD
            : count >= 3
              ? PARAGRAPH
              : !event.shiftKey &&
                  !event.altKey &&
                  (mac ? event.metaKey && !event.ctrlKey : event.ctrlKey && !event.metaKey)
                ? SENTENCE
                : null;
    // A drag's selection reaching the stop `id`, by the unit a multiple press selected.
    const dragStop = (id) => {
        if (refusedStop(id)) return;
        if (unitSelection?.selection !== nativeSelection) setRange(nativeSelection.anchor, id);
        else if (!extendByUnit(id)) setRange(unitSelection.start, id);
    };
    // A drag's selection reaching the point of `event` (its target, clientX and clientY).
    const dragPoint = (event) => {
        try {
            const result = geometry.point(event);
            if (result?.caret) dragStop(result.caret.id);
        } catch {
            /* Keep last proved focus. */
        }
    };
    // The page under a point of the window, or none.
    const pageAt = (x, y) =>
        document.elementsFromPoint(x, y).find((element) => element.closest?.('svg.page'));
    let takeHeldPress = null,
        takePress = null;
    if (editable) {
        // A press at a point: the caret there, the unit `count` presses select, or Shift's
        // extension; `drag` lets a held button go on extending it. On a pending page it waits.
        // One made while what was typed before it lands waits for that, and goes then to the same
        // place in the text.
        const pressAt = (event, count, drag = true) => {
            inputTransport?.moved();
            if (pendingInput()) {
                const press = litrynPress(event, count, pressed(event), drag);
                if (press) editorHost.pending(window, 'move', press);
                // The press took focus, but the selection has not moved yet. Reporting a
                // selection here would cancel the continuation that just took the press.
                focusSink();
                return;
            }
            if (!editController) pressNow(event, count, drag);
        };
        // `none`: the press was on no text in the paint it was made on, whatever stands there now.
        const pressNow = (event, count, drag, none = false) => {
            const previous = nativeSelection;
            let result;
            try {
                if (none) result = null;
                else if (event.shiftKey && previous) result = geometry.point(event);
                else result = inspectPointer(event);
            } catch (error) {
                line('Edit refused', error.message);
                return;
            }
            if (result?.pending !== undefined)
                return pendingPress(event, result.pending, count, drag);
            if (!result?.caret) {
                // A double click in a margin whose page shows no text there holds its caret.
                const at = count === 2 && !event.shiftKey ? pagePoint(event) : null;
                const m = at && pageMargins(at.page);
                const field = !m
                    ? null
                    : at.y <= m.top
                      ? 'header'
                      : at.y >= m.height - m.bottom
                        ? 'footer'
                        : null;
                if (!event.shiftKey) dropCaret();
                if (field) {
                    marginPlace = { page: at.page, field };
                    marginShade();
                    takeKeyboard(true);
                }
                if (result?.refused) textRefused?.(result.refused);
                return;
            }
            pressStop(result.caret.id, event, count, drag);
        };
        // The caret at the stop a press is on, the unit it selects, or the selection it extends.
        const pressStop = (id, event, count, drag) => {
            const previous = nativeSelection;
            if (refusedStop(id)) {
                if (!event.shiftKey) dropCaret();
                refuseStop(id);
                return;
            }
            // Header or footer text takes a double click's caret, as in Word; a single click
            // there leaves the caret where it is. Then the person types there.
            const margin = marginOf(id),
                now = marginNow();
            if (margin && (now?.page !== margin.page || now?.field !== margin.field)) {
                if (count === 2 && !event.shiftKey) setRange(id, id);
                return;
            }
            try {
                const unit = clickUnit(event, count);
                const range = unit === null ? null : geometry.unitRange(id, unit);
                if (range && !refusedStop(range.start) && !refusedStop(range.end)) {
                    setRange(range.start, range.end);
                    unitSelection = { unit, ...range, selection: nativeSelection };
                } else if (
                    event.shiftKey &&
                    previous &&
                    unitSelection?.selection === previous &&
                    extendByUnit(id)
                ) {
                    /* Extended by the unit first selected. */
                } else setRange(event.shiftKey && previous ? previous.anchor : id, id);
                dragging = drag;
            } catch (error) {
                line('Edit refused', error.message);
            }
        };
        const documentId = () => location.pathname.split('/')[3];
        const pressKeys = (event) => ({
            shiftKey: event.shiftKey,
            altKey: event.altKey,
            ctrlKey: event.ctrlKey,
            metaKey: event.metaKey,
        });
        const holdPress = (event, page, count, drag) => {
            const matrix = litrynCurrentPaint?.pages[page]?.svg.getScreenCTM?.();
            if (!matrix) return;
            const at = new DOMPoint(event.clientX, event.clientY).matrixTransform(
                new DOMMatrix([
                    matrix.a,
                    matrix.b,
                    matrix.c,
                    matrix.d,
                    matrix.e,
                    matrix.f,
                ]).inverse(),
            );
            if (!Number.isFinite(at.x) || !Number.isFinite(at.y)) return;
            litrynHoldPress({
                document: documentId(),
                page,
                x: at.x,
                y: at.y,
                count,
                down: drag,
                keys: pressKeys(event),
            });
        };
        // A press on a page still pending waits for it. The editor holds it as a press made while
        // typing (EDITOR_APP "A press that meets pending work"): busy at once, given up by Escape
        // and said after ten seconds, taken at its point once the page is exact. A page shown
        // alone holds it itself.
        const pendingPress = (event, page, count, drag) => {
            if (!editorHost) return holdPress(event, page, count, drag);
            const press = litrynPress(event, count, null, drag);
            if (press) editorHost.pending(window, 'move', press);
            focusSink();
        };
        // The held press, taken where its page now stands once that page is exact.
        takeHeldPress = () => {
            const held = litrynHeldPress;
            if (!held || geometry.pagePending(held.page)) return;
            litrynHoldPress(null);
            const svg = held.document === documentId() && litrynCurrentPaint?.pages[held.page]?.svg,
                matrix = svg?.isConnected && svg.getScreenCTM();
            if (!matrix) {
                editorHost?.report?.(
                    window,
                    'The press waited for a page this document no longer has.',
                );
                return;
            }
            const at = new DOMPoint(held.x, held.y).matrixTransform(matrix);
            pressAt(
                { clientX: at.x, clientY: at.y, target: svg, ...held.keys },
                held.count,
                held.down,
            );
        };
        // A press whose turn has come, at its place in the text as it now is, its selection
        // reaching the place its pointer came up at while it waited; false when that text has
        // gone. Still down, the editor carries its drag on (`dragTo`).
        takePress = (move) => {
            const { place, toPlace, gone, page, x, y, count, keys } = move.press;
            if (gone) return false;
            if (place) {
                const id = geometry.places.stopAt(place);
                const waits = id === null || geometry.pagePending(geometry.stop(id).page);
                // A place on a pending page asks for that page; one with no stop yet, the page
                // pressed.
                if (waits) return awaitPages(move, id === null ? page : geometry.stop(id).page);
                pressStop(id, keys, count, false);
            } else {
                const svg = litrynCurrentPaint?.pages[page]?.svg,
                    matrix = svg?.isConnected && svg.getScreenCTM();
                if (!matrix) return false;
                if (geometry.pagePending(page)) return awaitPages(move, page);
                const at = new DOMPoint(x, y).matrixTransform(matrix);
                const event = { clientX: at.x, clientY: at.y, target: svg, ...keys };
                pressNow(event, count, false, place === false);
            }
            const to = toPlace && geometry.places.stopAt(toPlace);
            if (to !== null && to !== undefined && nativeSelection) dragStop(to);
            return true;
        };
        const touch = window.litrynTouchSelection({
            document,
            signal: litrynPreviewLifetime.listeners.signal,
            usable: () => active,
            // A point as a press there: the page under it, never a handle.
            press: (x, y, count) =>
                pressAt(
                    {
                        clientX: x,
                        clientY: y,
                        target:
                            document
                                .elementsFromPoint(x, y)
                                .find((element) => element.closest?.('svg.page')) ?? pane,
                        shiftKey: false,
                        altKey: false,
                        ctrlKey: false,
                        metaKey: false,
                    },
                    count,
                    false,
                ),
            // The selection's end the handle holds moved to the stop nearest the point.
            extend: (fixed, x, y) => {
                const target = document
                    .elementsFromPoint(x, y)
                    .find((element) => element.closest?.('svg.page'));
                if (!target || !nativeSelection || editController) return;
                try {
                    const result = geometry.point({ clientX: x, clientY: y, target });
                    if (result?.caret && !refusedStop(result.caret.id))
                        setRange(fixed, result.caret.id);
                } catch {
                    /* Keep the last proved end. */
                }
            },
            selection: () => nativeSelection,
            ends: () => ({
                anchor: root.querySelector('[data-native-edit=anchor]'),
                focus: root.querySelector('[data-native-edit="caret"]'),
            }),
            clipboard: toClipboard,
        });
        touchSelection = touch;
        for (const type of ['resize', 'litryn-view'])
            addEventListener(type, () => touch.update(), {
                signal: litrynPreviewLifetime.listeners.signal,
            });
        listenPane('pointerdown', (event) => {
            if (event.isTrusted && event.button === 0) editorHost?.pointer?.(window);
            if (!active || event.button !== 0) return;
            // No compatible mouse press follows: the field keeps focus and the keyboard.
            event.preventDefault();
            // A newer press replaces one still waiting.
            litrynHoldPress(null);
            if (event.pointerType === 'touch') {
                touch.down(event);
                return;
            }
            touch.hide();
            pressAt(event, litrynPressCount(event, `${data.sourceId}:${data.revision}`));
        });
        // A finger held on the page selects; the browser's own menu and text selection do not.
        listenPane('contextmenu', (event) => {
            if (touch.touching()) event.preventDefault();
        });
        document.addEventListener(
            'pointermove',
            (event) => {
                if (!active || !dragging || !nativeSelection || editController) return;
                if (!(event.buttons & 1)) {
                    dragging = false;
                    return;
                }
                dragPoint(event);
            },
            { signal: litrynPreviewLifetime.listeners.signal },
        );
        document.addEventListener(
            'pointerup',
            () => {
                dragging = false;
                if (litrynHeldPress) litrynHeldPress.down = false;
            },
            { signal: litrynPreviewLifetime.listeners.signal },
        );
        document.addEventListener(
            'pointercancel',
            () => {
                dragging = false;
            },
            { signal: litrynPreviewLifetime.listeners.signal },
        );
    } else listenPane('click', inspectPointer);
    listenPane('keydown', (event) => {
        if (event.key === 'Escape') clear();
    });
    for (const type of ['beforeinput', 'paste', 'cut', 'drop'])
        listenPane(type, (event) => event.preventDefault());
    // Read-only observation seam for repository browser acceptance. No executable
    // native service, mutation command or persistent cross-page token is exported.
    // Read-only capacity facts from this immutable native publication. They
    // grant no edit permission and disappear when the reader is retired.
    const publishingStories = Object.freeze(
        (data.version === 3
            ? data.stories
            : data.native.story
              ? [{ id: data.native.story, overset: data.native.overset }]
              : []
        ).map((story) => Object.freeze({ id: decode(story.id), overset: story.overset === true })),
    );
    performance.mark('litryn-preview-ready');
    return Object.freeze({
        select,
        clear,
        sourceRange,
        // The complete snapshot as staged, a copy (the page's node holds its identities only).
        snapshot: () => structuredClone(completeData ? completeData() : raw),
        publication: pageToken,
        identity: Object.freeze({
            generation: litrynPreviewLifetime.generation,
            publication: data.publication,
            revision: data.revision,
            evaluation: data.evaluation,
            sourceLength: data.sourceLength,
            sourceId: data.sourceId,
            presentation: 'native',
            resources: data.native.resources || '0',
        }),
        isActive: () => active && (!editorHost || associated()),
        // Its pages left pending (PUBLISHING "Pending pages"): the exact ones before the first
        // pending page, of how many; null when every page is exact.
        pendingPages: () => {
            const pending = litrynPreviewLifetime.pendingPages;
            return pending ? { exact: pending.indexOf(true), pages: pending.length } : null;
        },
        // Whether a page of [first, end) is left pending.
        pendingAmong: (first, end) =>
            !!litrynPreviewLifetime.pendingPages?.slice(first, end).some(Boolean),
        cancelInput: (token) => {
            if (token !== pageToken || !active || (editorHost && !associated())) return false;
            inputTransport?.selectionChanged();
            return true;
        },
        positionInput: (token) => {
            if (token !== pageToken || !active || (editorHost && !associated())) return false;
            inputTransport?.position();
            return true;
        },
        focusInput: (token) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !nativeSelection ||
                editController
            )
                return false;
            inputSink?.focus({ preventScroll: true });
            inputTransport?.position();
            return true;
        },
        // Where a dragged object in text would go (EDITOR_APP "Objects in text"): the text
        // position under client point (x, y) as a collapsed edit target of this publication, and
        // the drop caret drawn there; the selection stays as it is. Null, the drop caret gone,
        // where no editable text stands there or with no point.
        dropAt: (token, x, y) => {
            if (token !== pageToken || !active || (editorHost && !associated())) return null;
            const none = () => {
                geometry.drop(null);
                return null;
            };
            if (x === null || !data.native.edits) return none();
            const target = document
                .elementsFromPoint(x, y)
                .find((element) => element.closest?.('svg.page'));
            if (!target) return none();
            try {
                const caret = geometry.point({ clientX: x, clientY: y, target })?.caret;
                if (!caret || refusedStop(caret.id)) return none();
                geometry.drop(caret.id);
                const parts = new URL(artifactUrl).pathname.split('/');
                return [
                    parts[3],
                    parts[4],
                    data.revision,
                    data.evaluation,
                    data.publication,
                    data.evaluation,
                    data.native.resources,
                    caret.target,
                    caret.id,
                    caret.id,
                ].map(String);
            } catch {
                return none();
            }
        },
        // A loaded document's caret: its first editable position, which belongs to a real
        // story on a real page, in view. A convention of the editor, with no source effect;
        // with no placed region there is no position and no caret is invented. With `take`
        // false the caret shows and the keyboard stays where it is.
        focusOwner: (token, take = true) => {
            if (token !== pageToken || !active || (editorHost && !associated()) || editController)
                return false;
            if (nativeSelection) {
                if (take) takeKeyboard();
                return true;
            }
            // The caret starts where reading starts: the first page with text.
            const first = geometry.firstInPageOrder();
            if (first === null) return false;
            setRange(first, first, false, take, false);
            revealCaret();
            return true;
        },
        commandSelection: (token) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !nativeSelection ||
                editController ||
                inputTransport?.observe().hasIntent
            )
                return null;
            const parts = new URL(artifactUrl).pathname.split('/');
            return [
                parts[3],
                parts[4],
                data.revision,
                data.evaluation,
                data.publication,
                data.evaluation,
                data.native.resources,
                nativeSelection.target,
                nativeSelection.anchor,
                nativeSelection.focus,
            ].map(String);
        },
        pressed,
        placeAt: (x, y) => {
            const target = pageAt(x, y);
            return target ? pressed({ clientX: x, clientY: y, target }) : null;
        },
        // A press taken still down, its pointer at a point of the window: the selection follows.
        dragTo: (token, x, y) => {
            if (token !== pageToken || !active || !nativeSelection || editController) return;
            const target = pageAt(x, y);
            if (target) dragPoint({ clientX: x, clientY: y, target });
        },
        // The carried presses still waiting, each at its place in this page's text: one whose text
        // has gone is `gone`. `anywhere`: a command that need not act at the caret came between.
        carryPresses: (token, presses, anywhere = false) => {
            if (token !== pageToken || !active || (editorHost && !associated())) return;
            const stops = nativeSelection && [nativeSelection.anchor, nativeSelection.focus];
            for (const press of presses) {
                if (press.place) {
                    press.place = geometry.places.follow(press.place, stops, anywhere);
                    press.gone = !press.place;
                }
                if (press.toPlace)
                    press.toPlace = geometry.places.follow(press.toPlace, stops, anywhere);
            }
        },
        // A caret key or press carried while an edit landed, moving the caret this page placed.
        moveCaret: (token, move) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                editController ||
                inputTransport?.observe().hasIntent
            )
                return false;
            if (move?.press) return !!takePress?.(move);
            if (
                !nativeSelection ||
                preferredX === null ||
                !(
                    CARET_ARROWS.includes(move?.key) ||
                    ['Home', 'End', 'PageUp', 'PageDown'].includes(move?.key) ||
                    (move?.key === 'a' && move.unit)
                )
            )
                return false;
            moveCaret({ key: move.key, shift: !!move.shift, unit: !!move.unit });
            return true;
        },
        deletionSelection: (token, forward, count = 1, word = false) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !nativeSelection?.collapsed ||
                editController ||
                inputTransport?.observe().hasIntent ||
                !Number.isSafeInteger(count) ||
                count < 1 ||
                count > 256
            )
                return null;
            let focus = nativeSelection.focus,
                consumed = 0;
            // Coalesce only a bounded run of existing target-local deletion
            // edges. A Paragraph/blank boundary needs a separate fresh commit.
            while (consumed < count) {
                const next = deletionStop(focus, forward, word);
                if (next === null) break;
                // A refused frame's text is not deleted from here, as the page's own key.
                if (refusedStop(next)) {
                    if (!consumed) return null;
                    break;
                }
                focus = next;
                consumed++;
            }
            const target = window.litrynPreview.commandSelection(token);
            if (!target) return null;
            if (consumed) {
                target[8] = String(nativeSelection.focus);
                target[9] = String(focus);
            }
            // The key, with the range to the stop it reached: the session moves that end past a
            // stop inside a grapheme (EDITING "Unicode boundaries").
            return { target, action: forward ? 3 : 2, consumed: consumed || 1 };
        },
        // The page still pending that deletion waits for, or null (deletionWaits).
        deletionWaits: (token, forward, word = false) =>
            token === pageToken && active && !editController ? deletionWaits(forward, word) : null,
        inspectionSelection: (token) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                selected === null
            )
                return null;
            const parts = new URL(artifactUrl).pathname.split('/');
            return [
                parts[3],
                parts[4],
                data.revision,
                data.evaluation,
                data.publication,
                data.evaluation,
                data.native.resources,
                selected,
                0,
                0,
            ].map(String);
        },
        // Find's matches on the page, each [anchor, focus] stops of one story's text, painted
        // under the selection; an empty list clears them. How many it painted, or -1 refused.
        findHighlights: (token, ranges) => {
            if (token !== pageToken || !active || !Array.isArray(ranges) || ranges.length > 10000)
                return -1;
            try {
                const stops = ranges.map(([anchor, focus]) => [Number(anchor), Number(focus)]);
                if (!stops.every((pair) => pair.every(Number.isSafeInteger))) return -1;
                const painted = geometry.findRanges(stops);
                // The selection's own range stands as the engine's current one again.
                if (nativeSelection)
                    geometry.editRange(nativeSelection.anchor, nativeSelection.focus, false);
                return painted;
            } catch {
                return -1;
            }
        },
        revealSelection: (token, target, anchor, focus, take = true) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !editable ||
                editController ||
                inputTransport?.observe().hasIntent
            )
                return false;
            try {
                target = Number(target);
                anchor = Number(anchor);
                focus = Number(focus);
                if (
                    ![target, anchor, focus].every(Number.isSafeInteger) ||
                    geometry.stop(anchor).target !== target
                )
                    return false;
                const took = setRange(anchor, focus, false, take, false);
                inputTransport?.moved();
                revealCaret();
                if (took) inputSink?.focus({ preventScroll: true });
                return true;
            } catch {
                return false;
            }
        },
        // Draws the problem marks, the stand-ins' and `boxes`, the marks of problems no text
        // stands in for. While the person types (`typing`), a mark touching the page's caret, or
        // the source caret's byte offset `sourceCaret()` gives, is held until typing rests or the
        // caret leaves it; the others show at once. How many it held.
        problemMarks: (token, typing = false, sourceCaret = () => null, boxes = []) => {
            if (token !== pageToken || !active) return 0;
            markRequest = { typing, sourceCaret, boxes: Array.isArray(boxes) ? boxes : [] };
            return drawMarks();
        },
        adopted: (token, activate = true, restore = true) => {
            if (token !== pageToken || !active || (editorHost && !associated())) return false;
            const shown = litrynShownCaret;
            let kept = false;
            if (
                restore &&
                editable &&
                shown?.document === location.pathname.split('/')[3] &&
                shown.revision === data.revision
            )
                try {
                    const [anchor, focus] = shown.places?.map(geometry.stopAt) ?? [null, null];
                    kept = !shown.places;
                    if (anchor !== null && focus !== null) {
                        setRange(anchor, focus, false, activate, false);
                        preferredX = litrynShownCaret.column = shown.column;
                        kept = true;
                    }
                } catch {}
            if (!kept && restore && editable && data.native.relocation) {
                const [target, stop] = data.native.relocation;
                try {
                    if (geometry.stop(stop).target !== target)
                        throw Error('Relocation target mismatch');
                    setRange(stop, data.native.relocationFocus ?? stop, false, activate, false);
                    // The edit's caret, typed on this page, and Undo and Redo's, which may stand
                    // anywhere: the view follows it. An edit made elsewhere leaves it be.
                    if (data.native.relocationReveal || activate) revealCaret();
                    performance.mark('litryn-caret-placed');
                } catch (error) {
                    editClear();
                    line('Relocation refused', error.message);
                }
            }
            takeHeldPress?.();
            pane.dataset.inputFocused = String(
                document.hasFocus() && document.activeElement === inputSink,
            );
            litrynView.placed();
            return true;
        },
        retire: (token, keepPaint = false) => {
            if (token !== pageToken) return false;
            keepPaint = !!editorHost && keepPaint === true;
            if (!active) {
                if (!keepPaint) geometry.editClear();
                return true;
            }
            editClear(keepPaint);
            clearInspection();
            geometry.retire(keepPaint);
            active = false;
            litrynPreviewLifetime.listeners.abort();
            editController?.abort();
            // The window's one input field is not this publication's: it is never disabled.
            root.querySelectorAll('button,textarea,input').forEach((b) => {
                if (b !== inputSink) b.disabled = true;
            });
            return true;
        },
        publishing: () => (active && associated() ? publishingStories : null),
        planReuse: () => data.planReuse?.slice() || null,
        storage: () => ({
            active,
            // What this preview holds: the transcript only once something asked for it.
            sourceBytes: held ? held.source.length : 0,
            textBytes: held ? held.text.length : 0,
            native: geometry.storage(),
        }),
        // Each frame's text state, which the parent reads from the current graph. A caret drawn
        // before it arrived is placed now, or retired if its frame is refused.
        // Whether keys that need this page's stops can be taken now (framesPending).
        inputReady: (token) => token === pageToken && active && !framesPending(),
        // `frames` null: the parent has no map for this publication (its graph refused or
        // failed), so none is awaited and its transformed frames stay refused.
        setFrameMap: (token, frames, refused) => {
            if (token !== pageToken || !active) return;
            textRefused = refused;
            const pending = framesPending();
            if (frames === null) {
                framesSettled = true;
                if (pending) editorHost?.ready(window);
                return;
            }
            const key = JSON.stringify(frames);
            if (key === frameList) return;
            frameList = key;
            geometry.setFrames(
                frames.map((frame) => {
                    const story = data.stories?.find((s) => decode(s.id) === frame.story);
                    return {
                        ...frame,
                        firstTarget: story?.firstTarget ?? -1,
                        targetCount: story?.targetCount ?? 0,
                        left: BigInt(frame.left),
                        top: BigInt(frame.top),
                        right: BigInt(frame.right),
                        bottom: BigInt(frame.bottom),
                        matrix: frame.matrix.map((value) => BigInt(value)),
                    };
                }),
            );
            if (markRequest) drawMarks();
            // The caret or range is painted in its frame now, and stays the same selection: a
            // word the keyboard is composing at it goes on (its input holds while the selection
            // does).
            if (nativeSelection && !editController)
                try {
                    geometry.editRange(nativeSelection.anchor, nativeSelection.focus);
                    if (revealWanted) revealCaret();
                } catch {
                    const focus = nativeSelection.focus;
                    editClear();
                    refuseStop(focus);
                }
            if (pending) editorHost?.ready(window);
        },
        focusStory: (token, id, frame = null) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !editable ||
                editController ||
                inputTransport?.observe().hasIntent ||
                data.version !== 3
            )
                return false;
            const story = data.stories.find((story) => decode(story.id) === id);
            if (!story) return false;
            try {
                // That frame's first position when it has one, else the story's first it can draw.
                const stop =
                    (frame === null
                        ? null
                        : geometry.firstEditable(
                              story.firstTarget,
                              story.targetCount,
                              (s) => geometry.frameOfStop(s)?.id === frame,
                          )) ??
                    geometry.firstEditable(
                        story.firstTarget,
                        story.targetCount,
                        (s) => !refusedStop(s.id),
                    );
                if (stop === null || refusedStop(stop)) return false;
                setRange(stop, stop, false, true, false);
                return true;
            } catch {
                return false;
            }
        },
        // Insert › Header or Footer (EDITING "Headers and footers on the page"): the caret at the
        // start of that text on page `page`, or held in its margin where the page shows none.
        marginAt: (token, page, field) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !editable ||
                editController ||
                inputTransport?.observe().hasIntent ||
                !Number.isSafeInteger(page) ||
                !litrynCurrentPaint?.pages[page] ||
                !['header', 'footer'].includes(field)
            )
                return false;
            try {
                const stop = geometry.firstEditable(
                    0,
                    data.native.edits.length,
                    (s) =>
                        s.page === page &&
                        MARGIN_FIELDS[data.native.edits[s.target]?.[3]] === field,
                );
                if (stop !== null) {
                    if (refusedStop(stop)) return false;
                    setRange(stop, stop, false, true, false);
                    return true;
                }
                dropCaret();
                if (!pageMargins(page)) return false;
                marginPlace = { page, field };
                marginShade();
                takeKeyboard();
                return true;
            } catch {
                return false;
            }
        },
        // Layers hid the caret's frame: this workspace retires it. No source effect.
        clearSelection: () => {
            if (active && !editController) dropCaret();
        },
        selectionState: () => ({
            framesKnown: frameList !== null,
            nativeSelection,
            // Where its ends stand in the text, the same in any publication of that text; the
            // stops themselves are numbered over this publication's exact pages.
            places: nativeSelection
                ? [
                      geometry.stopPlace(nativeSelection.anchor),
                      geometry.stopPlace(nativeSelection.focus),
                  ]
                : null,
            story:
                nativeSelection && data.version === 3
                    ? (() => {
                          const s = data.stories.find(
                              (s) =>
                                  nativeSelection.anchorTarget >= s.firstTarget &&
                                  nativeSelection.anchorTarget < s.firstTarget + s.targetCount &&
                                  nativeSelection.focusTarget >= s.firstTarget &&
                                  nativeSelection.focusTarget < s.firstTarget + s.targetCount,
                          );
                          return s ? decode(s.id) : null;
                      })()
                    : null,
            focusPage: nativeSelection ? geometry.stop(nativeSelection.focus).page : null,
            pages: geometry.pageCount,
        }),
        writing: () => (active && associated() ? data.native.writing || null : null),
        observe: () => ({
            planReuse: data.planReuse,
            active,
            selected,
            inspections,
            nativeSelection,
            focusPage: nativeSelection ? geometry.stop(nativeSelection.focus).page : null,
            input: inputTransport?.observe(),
            preferredX: preferredX === null ? null : String(preferredX),
            native: geometry.observe(),
            // Read only by observers that ask for them (the editor reads input on every event).
            get paragraphs() {
                const { text, paragraphs } = inspectionData();
                return paragraphs.map((p) =>
                    decoder.decode(text.subarray(p.start, p.start + p.length)),
                );
            },
            calls: data.calls.length,
            components: data.components.length,
            get coverage() {
                return selected === null
                    ? []
                    : inspectionData()
                          .coverage.slice(selected, data.components[selected][3])
                          .flat()
                          .map((m) => ({
                              paragraph: m.paragraph,
                              start: m.start,
                              length: m.length,
                              context: m.context,
                              domain: m.domain,
                              occurrence: m.occurrence,
                          }));
            },
        }),
    });
};
// The editor's frame loads its shell, no page in it, and its installer paints each publication
// (OUTPUT "Browser and live lifecycle"); a publication page read whole builds its own.
window.litrynPreviewReady =
    document.documentElement.dataset.litrynShell === 'true'
        ? Promise.resolve()
        : litrynBuildPreview(document, location.href, litrynPreviewLifetime).then((preview) => {
              if (preview) window.litrynPreview = preview;
          });
// Attach the failure observer before iframe load. Keep the original promise
// rejected for the adopting host; early failures must never become an active
// frame or an unhandled rejection while that host waits for load.
window.litrynPreviewReady.catch((error) => {
    window.litrynPreviewLifecycle.retire();
    const inspector = document.getElementById('inspector');
    if (inspector)
        inspector.textContent = 'Native preview unavailable: ' + String(error).slice(0, 512);
});

// Where the page looks (EDITOR_APP "Protocol"): the viewport's first page and its last plus
// one, [0, 0] before a page is shown. The editor states them with each request, so the worker
// composes those pages exactly. Measured once a frame after a scroll, a resize, a change of
// scale or an installation, never while a request is made.
let litrynViewportValue = [0, 0],
    litrynViewportMeasuring = 0;
const litrynViewportMeasure = () => {
    litrynViewportMeasuring = 0;
    const pages = document.querySelectorAll('svg.page'),
        bottom = window.innerHeight;
    // Pages stand in order down the document: the first whose `edge` passes `beyond`.
    const first = (edge, beyond) => {
        let low = 0,
            high = pages.length;
        while (low < high) {
            const middle = (low + high) >> 1;
            if (beyond(pages[middle].getBoundingClientRect()[edge])) high = middle;
            else low = middle + 1;
        }
        return low;
    };
    const end = first('top', (top) => top >= bottom);
    litrynViewportValue = [
        Math.min(
            first('bottom', (b) => b > 0),
            end,
        ),
        end,
    ];
};
// Whether the view, still a frame after it was measured, holds a page left pending (PUBLISHING
// "Pending pages"): the person sees that page and may press it, so the editor asks for it at once
// rather than once the session has been quiet a while. Told after each installation and each
// still view; a view still moving is told once it stops.
let litrynViewportSettling = 0;
const litrynViewportSettled = () => {
    litrynViewportSettling = 0;
    if (litrynViewportMeasuring) return;
    const host =
        document.documentElement.dataset.litrynEditor === 'true' && window.parent !== window
            ? window.parent.litrynEditorFrame
            : null;
    host?.viewed?.(window, !!window.litrynPreview?.pendingAmong?.(...litrynViewportValue));
};
const litrynViewportChanged = () => {
    if (!litrynViewportMeasuring)
        litrynViewportMeasuring = requestAnimationFrame(() => {
            litrynViewportMeasure();
            cancelAnimationFrame(litrynViewportSettling);
            litrynViewportSettling = requestAnimationFrame(litrynViewportSettled);
        });
};
window.addEventListener('scroll', litrynViewportChanged, { capture: true, passive: true });
window.addEventListener('resize', litrynViewportChanged);
window.addEventListener('litryn-view', litrynViewportChanged);
window.addEventListener('load', litrynViewportChanged);
window.litrynViewport = () => litrynViewportValue;

// One immutable current paint key and at most one candidate. The app still owns
// URL/revision adoption and source queues; this shell owns only presentation.
let litrynCurrentPaint = null,
    litrynStaging = null,
    litrynInstalledRoot = null,
    // Sections paint defines each file's picture once, before the pages, and places it by a
    // <use> of its id (PUBLISHING "Update transport"). The definitions stand here, outside
    // the pages, and one a publication still has keeps its element, so it is not decoded again.
    litrynPictures = null;
// A picture's definition exactly as text_svg.c writes it, or none.
const litrynPicture =
    /<svg width="0" height="0" aria-hidden="true"><defs><symbol id="(litryn-image-[0-9a-f]{64})" viewBox="0 0 [1-9][0-9]{0,9} [1-9][0-9]{0,9}" preserveAspectRatio="none"><image width="[1-9][0-9]{0,9}" height="[1-9][0-9]{0,9}" style="image-orientation:none" preserveAspectRatio="none" href="data:image\/(?:png|jpeg);base64,[A-Za-z0-9+/]*={0,2}"\/><\/symbol><\/defs><\/svg>/g;
// A section tag's attributes, as the HTML parser reads them, for a kept page whose section is not
// parsed again: only name="value" pairs with no character reference; anything else is parsed.
const litrynSectionTag = (before) => {
    const end = before.indexOf('>');
    if (!before.startsWith('<section ') || end < 0) return null;
    const attributes = new Map(),
        rest = before
            .slice(8, end)
            .replace(/ ([a-z][a-z0-9-]*)="([^"&<>]*)"/g, (_, name, value) => {
                if (attributes.has(name)) return '!';
                attributes.set(name, value);
                return '';
            });
    return rest ? null : attributes;
};
const litrynInstallWork = {
    begun: 0,
    committed: 0,
    cancelled: 0,
    reusedPages: 0,
    parsedPages: 0,
};
const litrynPublicationLifetime = (lifetime, preview) =>
    Object.freeze({
        retire: () => {
            lifetime.retired = true;
            lifetime.listeners.abort();
            preview.retire(preview.publication);
            lifetime.geometry?.release();
            lifetime.geometry = null;
            lifetime.adoptRoot = null;
        },
    });
window.litrynPreviewInstallation = Object.freeze({
    version: 1,
    visualMetadata: 1,
    sections: 1,
    observe: () => ({
        ...litrynInstallWork,
        retainedPaintCodeUnits:
            litrynCurrentPaint?.pages.reduce((n, p) => n + p.prepared.paint.length, 0) || 0,
        diagnosticDraws: litrynCurrentPaint?.pages.reduce((n, p) => n + p.draws.length, 0) || 0,
        staging: litrynStaging ? 1 : 0,
        stagedHeapBytes: litrynStaging?.storage() || 0,
        keyCodeUnits: litrynCurrentPaint
            ? litrynCurrentPaint.pages.reduce(
                  (n, page) => n + page.visual.keyCodeUnits + page.after.length,
                  0,
              ) + [...litrynCurrentPaint.resources.values()].reduce((n, path) => n + path.length, 0)
            : 0,
    }),
    // Whether a page shows the publication's glyphs over a rectangle (client coordinates, as the
    // caret's): its paint is that publication's, installed, and each glyph run shown there drawn.
    // The typing endpoint ends only in a frame where the caret's page and rectangle answer true,
    // so the caret is never counted ahead of the character it follows.
    painted: (publication, page, at) =>
        !!window.litrynPreview?.isActive() &&
        window.litrynPreview.publication === publication &&
        litrynCurrentPaint?.publication === publication &&
        !!litrynCurrentPaint.pages[page] &&
        !!at &&
        window.litrynGlyphDrawnAt(litrynCurrentPaint.pages[page].layers, at),
    diagnostic: (publication, page, index) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            !Number.isSafeInteger(page) ||
            !Number.isSafeInteger(index) ||
            page < 0 ||
            index < 0
        )
            return null;
        const draw = litrynCurrentPaint?.pages[page]?.draws[index];
        // Its matrix too: a glyph on a path is turned.
        return draw
            ? { outline: draw.id, fields: draw.fields.slice(), matrix: draw.matrix.slice() }
            : null;
    },
    // The page's `paint:glyphs:rules` runs, one per frame painting there, in paint order. Read
    // from the section as installed for this publication: a retained section keeps older bytes.
    frameRuns: (publication, page) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            !litrynCurrentPaint?.pages[page]
        )
            return null;
        const runs = / data-frames="([0-9: ]+)"/.exec(litrynCurrentPaint.pages[page].before);
        return runs
            ? runs[1].split(' ').map((run) => {
                  const [paint, glyphs, rules] = run.split(':').map(Number);
                  return { paint, glyphs, rules };
              })
            : [];
    },
    // The page's `paint:source` pairs: each source a frame's own layer paints there (its box's
    // fill and stroke, its column rules, its paragraph boxes) with that frame's paint position,
    // read as frameRuns reads its runs.
    framePaints: (publication, page) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            !litrynCurrentPaint?.pages[page]
        )
            return null;
        const pairs = / data-frame-paints="([0-9: ]+)"/.exec(litrynCurrentPaint.pages[page].before);
        return pairs
            ? pairs[1].split(' ').map((pair) => {
                  const [paint, source] = pair.split(':').map(Number);
                  return { paint, source };
              })
            : [];
    },
    // The glyphs painted now, in page and paint order, Layers' hidden ones left out: each one's
    // page, draw index, outline name, glyph matrix, ink box in page inches and text-stroke (its
    // width in page inches, colour and join, or null) and gradient (its form, geometry in page
    // inches and stops, or null). For tests and tools that read the canvas
    // paint as they would read glyph nodes; never edit authority.
    glyphs: (publication) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            !litrynCurrentPaint
        )
            return null;
        return litrynCurrentPaint.pages.flatMap((page, p) =>
            page.layers.flatMap((layer) =>
                layer.paints.flatMap((paint, i) =>
                    layer.hidden?.has(layer.first + i)
                        ? []
                        : [
                              {
                                  page: p,
                                  index: layer.first + i,
                                  outline: page.draws[layer.first + i].id,
                                  matrix: paint.matrix.slice(),
                                  ink: paint.ink && paint.ink.slice(),
                                  stroke: paint.stroke && { ...paint.stroke },
                                  gradient: paint.gradient && {
                                      radial: paint.gradient.radial,
                                      geometry: paint.gradient.geometry.slice(),
                                      stops: paint.gradient.stops.map((stop) => stop.slice()),
                                  },
                              },
                          ],
                ),
            ),
        );
    },
    // The outline path data a producer name denotes in the current publication.
    outline: (publication, id) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            typeof id !== 'string'
        )
            return null;
        const path = litrynCurrentPaint?.resources.get(id);
        return path === undefined ? null : path.slice(path.indexOf(' d="') + 4, -3);
    },
    // Presentation-only hiding (Layers): these draws of the page are not painted.
    hideGlyphs: (publication, page, indices) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            !litrynCurrentPaint?.pages[page] ||
            !Array.isArray(indices)
        )
            return false;
        window.litrynGlyphHide(litrynCurrentPaint.pages[page].layers, new Set(indices));
        return true;
    },
    cancel: () => {
        litrynStaging?.cancel();
    },
    stage: async (html, artifactUrl, expected) => {
        if (!document.documentElement.dataset.litrynEditor || window.parent === window)
            throw Error('Editor shell required');
        if (litrynStaging) throw Error('Publication staging already occupied');
        expected = Object.freeze({
            document: expected.document,
            revision: expected.revision,
            publication: expected.publication,
            ...(expected.generation === undefined ? {} : { generation: expected.generation }),
        });
        if (
            !Object.values(expected).every(
                (id) => typeof id === 'string' && /^[0-9]{1,20}$/.test(id),
            )
        )
            throw Error('Invalid publication identity');
        const url = new URL(artifactUrl, location.href);
        if (
            url.origin !== location.origin ||
            url.pathname.split('/')[3] !== expected.document ||
            (expected.generation !== undefined &&
                url.pathname.split('/')[4] !== expected.generation) ||
            !/^\/[^/]+\/artifact\/\d+\/\d+\/index\.html$/.test(url.pathname)
        )
            throw Error('Invalid publication capability');
        if (
            typeof html !== 'string' &&
            (!html ||
                html.version !== 1 ||
                (!Array.isArray(html.bodyUnits) && typeof html.body !== 'string') ||
                (typeof html.snapshot !== 'string' && !Array.isArray(html.snapshotParts)) ||
                !Number.isSafeInteger(html.completeBytes) ||
                html.completeBytes > Number.MAX_SAFE_INTEGER)
        )
            throw Error('Publication sections refused');
        performance.clearMarks();
        performance.mark('litryn-install-start');
        const publication = typeof html === 'string' ? window.litrynPublicationBody(html) : html;
        // The body as its units where they have the producer's layout: an unchanged page is then
        // known by its unit's key, and the whole body is never joined or scanned. Else read whole.
        const units = window.litrynPaintUnits(publication.bodyUnits);
        let head, tail, parts;
        if (units) ({ head, tail } = parts = units);
        else {
            const body = publication.body;
            const begin = body.indexOf('<article id="document"'),
                content = body.indexOf('>', begin) + 1,
                end = body.indexOf('</article>', content);
            if (begin < 0 || !content || end < content) throw Error('Native document missing');
            parts = window.litrynPaintParts(body.slice(content, end));
            head = body.slice(0, content);
            tail = body.slice(end);
        }
        const previous = litrynCurrentPaint;
        // Definitions in the unit the installed ones were: the same outlines and pictures.
        const sameDefinitions =
            !!parts.definitionsKey && parts.definitionsKey === previous?.definitionsKey;
        const nativeResources = sameDefinitions
            ? previous.resources
            : window.litrynPaintResources(parts.definitions);
        // Each picture's element: the installed one where it stands already, else parsed now.
        const pictures = sameDefinitions ? new Map(previous.pictures) : new Map();
        for (const [markup, id] of sameDefinitions
            ? []
            : parts.definitions.matchAll(litrynPicture)) {
            if (pictures.has(id)) throw Error('Duplicate native picture');
            const installed = previous?.pictures?.get(id);
            if (installed) pictures.set(id, installed);
            else {
                const parsed = new DOMParser().parseFromString(markup, 'text/html').body;
                if (parsed.childElementCount !== 1) throw Error('Invalid native picture');
                pictures.set(id, parsed.firstElementChild);
            }
        }
        if (!sameDefinitions && parts.definitions.includes('litryn-image-') && !pictures.size)
            throw Error('Unknown native picture structure');
        performance.mark('litryn-install-sections');
        const parsedSnapshot =
            typeof html !== 'string' && html.snapshotParts
                ? window.litrynSnapshotParts(html.snapshotParts)
                : (() => {
                      const data = JSON.parse(publication.snapshot);
                      return { data, complete: () => data };
                  })();
        const snapshotData = parsedSnapshot.data;
        if (typeof html !== 'string') {
            // The packet as its units' views (the reader keys each by its digest), or in one view
            // when the units carried none.
            const units = html.packetUnits;
            if (
                snapshotData.native?.packet !== null ||
                snapshotData.native.packetEncoding !== 'base64-v1' ||
                !Number.isSafeInteger(html.packetLength) ||
                (units
                    ? !Array.isArray(units) ||
                      units.some(
                          (u) =>
                              typeof u?.key !== 'string' ||
                              !ArrayBuffer.isView(u.bytes) ||
                              u.bytes.BYTES_PER_ELEMENT !== 1,
                      ) ||
                      units.reduce((n, u) => n + u.bytes.length, 0) !== html.packetLength
                    : !ArrayBuffer.isView(html.packet) ||
                      html.packet.BYTES_PER_ELEMENT !== 1 ||
                      html.packet.length !== html.packetLength)
            )
                throw Error('Native packet section mismatch');
            snapshotData.native.packetEncoding = 'bytes-v1';
            snapshotData.native.packet = units ? null : html.packet;
            snapshotData.native.packetUnits = units;
        }
        const resourceIdentity = snapshotData.native?.resources;
        const sameResources = !!previous && resourceIdentity === previous.resourceIdentity;
        // Each page's state, from the page table (PUBLISHING "Update transport"); a
        // publication read whole has none, and every page of it is exact. A pending page shows
        // the shown publication's page as it stands (its section, svg, paint and the tag it was
        // given), marked; one with no last paint, or that the shown publication lacks, drew
        // under other outlines or was loaded whole with (no page installed in place to keep),
        // shows what this publication carries for it, marked alike.
        const states = typeof html === 'string' ? null : html.pages?.states;
        if (states && states.length !== parts.pages.length)
            throw Error('Native page table mismatch');
        const pending = parts.pages.map((_, i) => !!states && !(states[i] & 1));
        const records = [],
            tags = [];
        const shownPending = pending.map((wait, i) => {
            // A page that has no last paint (state bit 2) is another document's as shown.
            if (!wait || states[i] & 4 || !sameResources || !previous.pages[i]) return false;
            const tag = previous.pages[i].tag ?? litrynSectionTag(previous.pages[i].before) ?? null;
            records[i] = tag && previous.geometry?.pageRecord(i);
            if (!records[i]) return false;
            tags[i] = new Map(tag).set('data-pending', '');
            return true;
        });
        // A page whose paint units are the installed page's, under the same outlines, is that
        // page's prepared paint as it stands: nothing of it is read again.
        const preparedPaint = parts.pages.map((page, i) =>
            shownPending[i]
                ? previous.pages[i].prepared
                : sameResources &&
                    sameDefinitions &&
                    window.litrynSameUnits(page.keys, previous.pages[i]?.keys) &&
                    page.before.slice(page.before.indexOf('<s' + 'vg class="page" ')) ===
                        previous.pages[i].prepared.visual.viewport
                  ? previous.pages[i].prepared
                  : window.litrynPrepareVisualPaint(
                        page,
                        nativeResources,
                        sameResources ? previous.pages[i]?.prepared : null,
                    ),
        );
        const visual = preparedPaint.map((page) => page.visual);
        // Whole pages kept as they are; and kept pages whose glyph runs changed, whose layers
        // repaint only what changed. A kept page keeps its section, svg and overlays as they
        // stand (its record in the shown reader), its section tag's attributes read from its
        // text, so nothing of it is parsed or built again. Anything else is parsed and drawn again.
        const kept = parts.pages.map(
            (page, i) =>
                shownPending[i] ||
                (sameResources &&
                    page.after === previous.pages[i]?.after &&
                    visual[i].skeleton === previous.pages[i].visual.skeleton &&
                    visual[i].viewport === previous.pages[i].visual.viewport &&
                    !!(records[i] = previous.geometry?.pageRecord(i)) &&
                    !!(tags[i] =
                        page.before === previous.pages[i].before && previous.pages[i].tag
                            ? previous.pages[i].tag
                            : litrynSectionTag(page.before))),
        );
        // A pending page kept as this publication carries it (a blank page carried alike again)
        // is marked as a retained one is.
        kept.forEach((keep, i) => {
            if (keep && pending[i] && !shownPending[i])
                tags[i] = new Map(tags[i]).set('data-pending', '');
        });
        // A page whose prepared paint is the previous one's (the same paint bytes, and every
        // outline it draws the same path) is equal as it stands: only the others are compared.
        const reuse = kept.map(
            (keep, i) =>
                keep &&
                (preparedPaint[i] === previous.pages[i].prepared ||
                    window.litrynVisualEqual(
                        visual[i],
                        previous.pages[i].visual,
                        nativeResources,
                        previous.resources,
                    )),
        );
        performance.mark('litryn-install-keys');
        const outlineOf = (id) => {
            const path = nativeResources.get(id);
            return path === undefined ? undefined : path.slice(path.indexOf(' d="') + 4, -3);
        };
        const paint = parts.pages
            .map((page, i) => (kept[i] ? '' : page.before + visual[i].skeleton + page.after))
            .join('');
        const parsed = new DOMParser().parseFromString(head + paint + tail, 'text/html');
        const root = document.createElement('div');
        root.append(...parsed.body.childNodes);
        // A pending page drawn from what this publication carries is marked as a retained one is.
        if (pending.some((wait, i) => wait && !kept[i])) {
            const sections = [...root.querySelectorAll('#document section[data-page]')];
            pending.forEach((wait, i) => {
                const section = kept[i] ? null : sections.shift();
                if (wait && section) section.setAttribute('data-pending', '');
            });
        }
        const snapshot = document.createElement('script');
        snapshot.type = 'application/json';
        snapshot.id = 'snapshot';
        // The node names the publication; the complete snapshot is litrynPreview.snapshot().
        snapshot.textContent = JSON.stringify({
            version: snapshotData.version,
            publication: snapshotData.publication,
            revision: snapshotData.revision,
            evaluation: snapshotData.evaluation,
            sourceId: snapshotData.sourceId,
            sourceLength: snapshotData.sourceLength,
            complete: false,
        });
        root.append(snapshot);
        performance.mark('litryn-install-html');
        const lifetime = {
            retired: false,
            geometry: null,
            listeners: new AbortController(),
            retained: kept.some(Boolean)
                ? kept.map((keep, i) => (keep ? { record: records[i], attributes: tags[i] } : null))
                : null,
            pendingPages: pending.some(Boolean) ? pending : null,
        };
        let preview = null,
            committed = false;
        const cancel = () => {
            if (committed || lifetime.retired) return;
            lifetime.retired = true;
            litrynInstallWork.cancelled++;
            lifetime.listeners.abort();
            preview?.retire(preview.publication);
            lifetime.geometry?.release();
            lifetime.geometry = null;
            lifetime.adoptRoot = null;
            if (litrynStaging === candidate) litrynStaging = null;
        };
        const candidate = {
            cancel,
            storage: () => lifetime.geometry?.storage().wasmHeapBytes || 0,
        };
        litrynStaging = candidate;
        litrynInstallWork.begun++;
        try {
            preview = await litrynBuildPreview(
                root,
                url.href,
                lifetime,
                snapshotData,
                parsedSnapshot.complete,
            );
            if (lifetime.retired || litrynStaging !== candidate) {
                cancel();
                return null;
            }
            if (
                !preview ||
                preview.identity.revision !== expected.revision ||
                preview.identity.publication !== expected.publication
            )
                throw Error('Candidate publication association mismatch');
            // The candidate's svg for each page parsed; a kept page has none.
            const parsedSvgs = [...root.querySelectorAll('#document svg.page')];
            if (parsedSvgs.length !== kept.filter((keep) => !keep).length)
                throw Error('Candidate paint cardinality mismatch');
            const svgs = kept.map((keep) => (keep ? null : parsedSvgs.shift()));
            // A new page's paint, its runs as glyph layers, grouped in its svg. A kept page keeps
            // its group and layers; its changed runs plan a repaint.
            const layers = [],
                plans = [];
            const groups = svgs.map((svg, i) => {
                if (kept[i]) {
                    layers[i] = previous.pages[i].layers;
                    if (!reuse[i])
                        plans[i] = visual[i].runs.map((run, k) =>
                            window.litrynGlyphPlan(
                                layers[i][k],
                                previous.pages[i].visual.runs[k],
                                run,
                                outlineOf,
                            ),
                        );
                    return previous.pages[i].group;
                }
                layers[i] = window.litrynGlyphCanvas(svg, visual[i].runs, outlineOf);
                const group = document.createElementNS('http://www.w3.org/2000/svg', 'g');
                for (const node of [...svg.children])
                    if (
                        node.matches(
                            'foreignObject[data-glyphs], rect.paper, path[data-graphic], path[data-rule], svg[data-image], g[data-scope], clipPath, mask, filter, defs',
                        )
                    )
                        group.append(node);
                return group;
            });
            const ui = ['header', 'aside', '#snapshot'].map((selector) => {
                const next = root.querySelector(selector),
                    current = litrynInstalledRoot?.querySelector(selector);
                if (!next || (litrynInstalledRoot && !current))
                    throw Error('Incomplete native presentation shell');
                return { next, current };
            });
            const stats = {
                reusedKeys: preparedPaint.filter((page, i) => page === previous?.pages[i]?.prepared)
                    .length,
                pages: parts.pages.length,
                pendingPages: pending.filter(Boolean).length,
                reusedPages: reuse.filter(Boolean).length,
                parsedPages: reuse.filter((x) => !x).length,
                retainedRoots: kept.filter(Boolean).length,
                reusedDraws: visual.reduce(
                    (n, page, i) =>
                        n +
                        (reuse[i]
                            ? page.draws.length
                            : plans[i]
                              ? plans[i].reduce((m, plan) => m + plan.kept, 0)
                              : 0),
                    0,
                ),
            };
            return Object.freeze({
                preview,
                stats,
                cancel,
                commit: () => {
                    if (
                        committed ||
                        lifetime.retired ||
                        litrynStaging !== candidate ||
                        litrynCurrentPaint !== previous
                    )
                        throw Error('Stale publication candidate');
                    // No await beyond this point: fresh validated geometry, paint and
                    // input callbacks become current in the same JavaScript task.
                    window.litrynPreviewLifecycle.retire();
                    // Changed runs of kept pages repaint only what changed.
                    plans.forEach((page) => {
                        let first = 0;
                        for (const plan of page || []) {
                            window.litrynGlyphApply(plan, first);
                            first += plan.paints.length;
                        }
                    });
                    svgs.forEach((svg, i) => {
                        if (svg) svg.prepend(groups[i]);
                    });
                    // Replaced pages' layers are released; a new page replacing one near the
                    // viewport draws at once, the others when they come near.
                    const currentPane = litrynInstalledRoot?.querySelector('#document'),
                        oldSections = currentPane ? currentPane.children : [];
                    const shown = svgs.map(
                        (svg, i) => !!svg && window.litrynGlyphShown(oldSections[i]),
                    );
                    previous?.pages.forEach((page, i) => {
                        if (!kept[i]) window.litrynGlyphRetire(page.layers);
                    });
                    // A kept page's section, svg and overlays stay as they are, given the
                    // attributes that differ; only parsed pages' sections move in.
                    if (lifetime.retained) lifetime.geometry.bindRetained();
                    if (litrynInstalledRoot) {
                        const replaced = svgs.flatMap((svg, i) =>
                            svg ? [[i, svg.closest('section[data-page]')]] : [],
                        );
                        const old = [...replaced].map(([i]) => oldSections[i]);
                        replaced.forEach(([, section], k) => {
                            if (old[k]) old[k].replaceWith(section);
                            else currentPane.append(section);
                        });
                        while (oldSections.length > parts.pages.length)
                            oldSections[parts.pages.length].remove();
                        // Keep the article and unchanged pages in place. Only the
                        // candidate's source/diagnostic UI and input sink move in.
                        for (const { next, current } of ui) current.replaceWith(next);
                        for (const child of [...litrynInstalledRoot.children])
                            if (!child.matches('header,main,#snapshot')) child.remove();
                        for (const child of [...root.children])
                            if (!child.matches('header,main,#snapshot'))
                                litrynInstalledRoot.append(child);
                        lifetime.adoptRoot(litrynInstalledRoot, currentPane);
                    } else {
                        for (const child of [...document.body.childNodes]) child.remove();
                        document.body.append(root);
                        litrynInstalledRoot = root;
                    }
                    svgs.forEach((svg, i) => {
                        if (svg) window.litrynGlyphAdopt(layers[i], shown[i]);
                    });
                    // Pictures no page uses now leave; new ones come in; kept ones stay put.
                    if (pictures.size && !litrynPictures?.isConnected) {
                        litrynPictures = document.createElement('div');
                        litrynPictures.id = 'litryn-pictures';
                        litrynPictures.setAttribute('aria-hidden', 'true');
                        litrynPictures.style.cssText =
                            'position:absolute;width:0;height:0;overflow:hidden';
                        document.body.append(litrynPictures);
                    }
                    if (litrynPictures) {
                        const wanted = new Set(pictures.values());
                        for (const node of [...litrynPictures.children])
                            if (!wanted.has(node)) node.remove();
                        for (const node of wanted)
                            if (node.parentNode !== litrynPictures) litrynPictures.append(node);
                    }
                    history.replaceState(null, '', url.href);
                    litrynViewportChanged();
                    litrynCurrentPaint = {
                        publication: preview.publication,
                        resources: nativeResources,
                        pictures,
                        resourceIdentity,
                        definitionsKey: parts.definitionsKey ?? null,
                        geometry: lifetime.geometry,
                        pages: parts.pages.map((carried, i) => {
                            // A pending page shown as it stood is the shown page still; its tag,
                            // marked, is read again from `before` once it is exact.
                            const page = shownPending[i] ? previous.pages[i] : carried;
                            return {
                                keys: page.keys ?? null,
                                prepared: preparedPaint[i],
                                before: page.before,
                                // The tag's attributes as read from `before`, for a kept page;
                                // a pending page's, marked, is read again once it is exact.
                                tag: pending[i] ? null : (tags[i] ?? null),
                                after: page.after,
                                draws: visual[i].draws,
                                group: groups[i],
                                layers: layers[i],
                                svg: svgs[i] || previous.pages[i].svg,
                                visual: visual[i],
                            };
                        }),
                    };
                    window.litrynPreview = preview;
                    window.litrynPreviewLifecycle = litrynPublicationLifetime(lifetime, preview);
                    performance.mark('litryn-install-adopted');
                    committed = true;
                    litrynStaging = null;
                    litrynInstallWork.committed++;
                    litrynInstallWork.reusedPages += stats.reusedPages;
                    litrynInstallWork.parsedPages += stats.parsedPages;
                    return stats;
                },
            });
        } catch (error) {
            cancel();
            throw error;
        }
    },
});
// A page's text lines for its thumbnail in the editor's Pages list: one entry per run of glyphs on
// one baseline, [start, end, baseline, height] in page inches, height its tallest glyph's ink (a
// heading's is taller than its text's). A run ends at a gap wider than that (a column's gutter, a
// table's cell). Read from the paint the page already holds, O(the page). Presentation only:
// never edit authority.
window.litrynPageLines = (publication, page) => {
    const paint = litrynCurrentPaint;
    if (
        !window.litrynPreview?.isActive() ||
        window.litrynPreview.publication !== publication ||
        paint?.publication !== publication ||
        !paint.pages[page]
    )
        return null;
    const baselines = new Map();
    for (const layer of paint.pages[page].layers)
        for (const g of layer.paints) {
            if (!g.ink) continue;
            const y = Math.round(g.matrix[5] * 100) / 100;
            const glyphs = baselines.get(y) ?? [];
            baselines.set(y, glyphs);
            glyphs.push([g.ink[0], g.ink[2], g.ink[3] - g.ink[1]]);
        }
    const lines = [];
    for (const [y, glyphs] of baselines) {
        glyphs.sort((a, b) => a[0] - b[0]);
        let run = null;
        for (const [start, end, tall] of glyphs) {
            if (run && start - run[1] <= Math.max(run[3], tall)) {
                run[1] = Math.max(run[1], end);
                run[3] = Math.max(run[3], tall);
            } else lines.push((run = [start, end, y, tall]));
        }
    }
    return lines.sort((a, b) => a[2] - b[2] || a[0] - b[0]);
};
