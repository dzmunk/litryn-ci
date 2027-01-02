'use strict';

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
// The letter pressed with Ctrl (Cmd on a Mac), Shift or not, in lower case, or ''.
const chordLetter = (event) => {
    const mac = /Mac|iPhone|iPad|iPod/.test(navigator.platform);
    const unit = mac ? event.metaKey && !event.ctrlKey : event.ctrlKey && !event.metaKey;
    return unit && !event.altKey ? event.key.toLowerCase() : '';
};
// The letter pressed with Ctrl alone.
const controlLetter = (event) => (event.shiftKey ? '' : chordLetter(event));
// Ctrl+A selects the caret's story: carried in its turn as a caret key's move is.
const STORY_MOVE = Object.freeze({ key: 'a', shift: false, unit: true });
// Whether Backspace or Delete deletes by word, as Word does: with Ctrl (Option on a Mac).
const deletesWord = (event) =>
    !event.metaKey &&
    (/Mac|iPhone|iPad|iPod/.test(navigator.platform)
        ? event.altKey && !event.ctrlKey
        : event.ctrlKey && !event.altKey);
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
            // Taken already, the canvas chooses the text's frame once what is typed has landed.
            if (event.defaultPrevented) return;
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
        const page = window.litrynPreview,
            count =
                event.type === 'pointerdown'
                    ? litrynPressCount(event, page?.identity?.revision)
                    : 1;
        const press = litrynPress(event, count, page?.pressed(event));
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
