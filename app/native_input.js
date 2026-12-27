'use strict';
// Event adapter only: no source mirror, geometry or mutation policy. With EditContext the field
// holds the text this keyboard typed at the caret since it was placed (EDITOR_APP "The
// field's text"), so a phone keyboard's idea of the text before the caret is the page's: its
// deletions and corrections of it become the page's Backspace and typed text, once each.
// One adapter serves the page's one input field for the window's life (EDITOR_APP "One
// keyboard owner"); its callbacks answer for the publication shown now, named by `owner`.
// Replacement always uses the existing host transaction, which independently revalidates the
// opaque selection. While an edit lands (`pending`), committed input goes to `forward` (the
// editor's continuation) instead: typed text, a paste, and a composition begun meanwhile or
// spanning a publication's adoption, whose words then land at the continuation's exact caret.
// A deletion with no named key goes to `remove(forward, word)`, the page's Backspace or Delete.
window.litrynNativeInput = ({
    sink,
    eligible,
    selection,
    submit,
    report,
    caretBounds = () => null,
    signal,
    pending = () => false,
    forward = null,
    owner = () => null,
    remove = () => {},
}) => {
    const listen = (target, type, callback, options = {}) =>
        target?.addEventListener(type, callback, {
            ...(typeof options === 'boolean' ? { capture: options } : options),
            ...(signal ? { signal } : {}),
        });
    let state = 'IDLE',
        intent = null,
        intentOwner = null,
        // The publication a finished or cancelled sequence belongs to: the next one shown begins
        // new input, as a new publication's own adapter would.
        stateOwner = null,
        candidate = '',
        terminal = null,
        // A textarea's final just committed: the same text again before a new key is its duplicate.
        committed = null;
    // A composition whose words go to the continuation, not to a selection of this page.
    const PENDING = Object.freeze({ pending: true });
    const context = sink.editContext;
    // The field's text (EditContext): `run`, typed at the caret since it was placed and already
    // in the source, the caret at its end; while a composition is open, its text (`candidate`)
    // replaces the run from `base` (-1 until its first update says where it is) up to `after`,
    // the run's text after it, and `tail` is text committed after it; what it replaced is
    // written as the composition, the tail and `after` once it ends. A composition this page gave up is an
    // `orphan` until its platform end: nothing it sends is written, then the field is emptied.
    let run = '',
        base = -1,
        tail = '',
        after = '',
        platform = false,
        orphan = null;
    const RUN = 512;
    const encoder = new TextEncoder();
    const graphemes = new Intl.Segmenter(undefined, { granularity: 'grapheme' });
    // What a person types, deletes or pastes reaches the field only where it is the active element,
    // and is taken there whatever the document says of its window: Firefox can go on saying that it
    // has no focus while the keys arrive. A composition is given up with its window.
    const focused = () => sink.ownerDocument.activeElement === sink;
    const inWindow = () => focused() && sink.ownerDocument.hasFocus?.() !== false;
    const current = () => eligible() && focused();
    // Input goes to the continuation: an edit lands, and the editor takes what is typed meanwhile.
    const forwarding = () => !!forward && focused() && pending();
    // A composition forwards its words when it began while an edit landed, or its publication
    // was replaced since (its selection went with it).
    const forwarded = () => intent === PENDING || (intent !== null && intentOwner !== owner());
    // The composition still holds: the field is focused, and its selection is the current one,
    // unless its words go to the continuation.
    const holds = () =>
        inWindow() && (forwarded() ? !!forward : eligible() && selection() === intent);
    // Committed text no current caret can take is refused visibly, never dropped.
    const refused = () =>
        report(
            'Input refused',
            'No current native caret, or an edit is landing: the typed text was not written.',
        );
    const payload = (value, multiline = false) => {
        if (
            typeof value !== 'string' ||
            !value.length ||
            !value.isWellFormed() ||
            (multiline ? /[\x00-\x08\x0b-\x1f\x7f]/ : /[\r\n\0]/).test(value)
        )
            return null;
        // Every UTF-16 code unit requires at least one UTF-8 byte. Bound before encoding.
        if (value.length > 65536) return null;
        const bytes = encoder.encode(value);
        return bytes.length <= 65536 ? bytes : null;
    };
    // The source a copy from this editor carries beside its text (EDITING "Copied source"): one
    // attribute of the clipboard's HTML, whose elements are read and never shown. It only
    // proposes, and one unit past its bound is enough to say it is too long.
    const copiedSource = (clipboard) => {
        const html = clipboard?.getData('text/html') ?? '';
        if (!html.includes('data-litryn')) return '';
        const copied = new DOMParser()
            .parseFromString(html, 'text/html')
            .querySelector('[data-litryn]')
            ?.getAttribute('data-litryn');
        return (copied ?? '').replace(/\r\n?/g, '\n').slice(0, 65537).toWellFormed();
    };
    // What a paste writes of the clipboard's plain text (EDITING "Pasted text"): U+2029 for each
    // line's end and page break, a line feed for a line break within a paragraph, and no other
    // control character but tabs. Bounded before it is read.
    const pastedText = (clipboard) => {
        const raw = clipboard?.getData('text/plain');
        return typeof raw === 'string' && raw.length <= 65536
            ? raw
                  .replace(/\r\n?|[\n\f]/g, '\u2029')
                  .replace(/[\v\u0085\u2028]/g, '\n')
                  .replace(/[^\P{Cc}\t\n]/gu, '')
            : null;
    };
    const clear = () => {
        candidate = '';
        if (!context) sink.value = '';
    };
    // The field emptied: the keyboard reads no text before the caret, as at a caret just placed.
    // While a platform composition is open the field is the platform's: emptied at its end.
    const resync = (report = false) => {
        run = '';
        base = -1;
        tail = '';
        after = '';
        if (!context) return;
        if (platform) {
            if (orphan === null) orphan = report ? 'report' : 'silent';
            return;
        }
        context.updateText(0, context.text.length, '');
        context.updateSelection(0, 0);
    };
    // A long run keeps its last half: the keyboard needs the words before the caret, not all.
    const trim = () => {
        if (platform || run.length <= RUN) return;
        let cut = run.length - RUN / 2;
        for (const { index } of graphemes.segment(run))
            if (index >= cut) {
                cut = index;
                break;
            }
        context.updateText(0, cut, '');
        run = run.slice(cut);
        context.updateSelection(run.length, run.length);
    };
    // The field's place for the platform, at the caret: read once the next frame has laid the page
    // out (the page's root observed anew, which the frame reports after its layout), never in the
    // task that wrote the page, nor among the frame's steps before its layout, one of which may have
    // moved the caret's layer (native_caret.js).
    let positioning = false;
    const laidOut =
        context &&
        new ResizeObserver(() => {
            laidOut.disconnect();
            positioning = false;
            const bounds = caretBounds();
            if (!bounds) return;
            context.updateControlBounds(bounds);
            context.updateSelectionBounds(bounds);
        });
    const position = () => {
        if (!context || positioning) return;
        positioning = true;
        laidOut.observe(sink.ownerDocument.documentElement);
    };
    const cancel = (report = false) => {
        state = 'CANCELLED';
        stateOwner = owner();
        intent = null;
        terminal = null;
        clear();
        resync(report);
    };
    // A composition ended by something else than the person's Escape (a press, the field left, the
    // caret moved): what it had composed is not written, and that is said.
    const abandon = () => {
        const lost = intent !== null && !!(candidate || tail || terminal);
        cancel();
        if (lost) refused();
    };
    const idle = () => {
        state = 'IDLE';
        intent = null;
        terminal = null;
        clear();
    };
    // A sequence finished or cancelled on a publication since replaced holds nothing now.
    const renew = () => {
        if (
            intent === null &&
            (state === 'FINALIZING' || state === 'CANCELLED') &&
            stateOwner !== owner()
        )
            state = 'IDLE';
    };
    const commit = (value) => {
        const bytes = payload(value);
        if (!['COMPOSING', 'FINALIZING'].includes(state) || !bytes || !intent || !holds()) {
            cancel();
            if (bytes) refused();
            return;
        }
        const captured = intent,
            continued = forwarded();
        // Consume before invoking anything that can dispatch a source request.
        state = 'FINALIZING';
        stateOwner = owner();
        intent = null;
        terminal = null;
        clear();
        committed = value;
        if (continued) forward('text', value);
        else submit(value, captured, bytes);
    };
    // `removed`, the field's text just before the caret, replaced by `text`, as the keyboard
    // changed the field: the page's Backspace for each grapheme after what they share, then the
    // rest typed. While an edit lands, or after those Backspaces, the continuation takes it.
    const replaceBefore = (removed, text, captured, continued) => {
        let keep = 0;
        while (keep < removed.length && keep < text.length && removed[keep] === text[keep]) ++keep;
        // What they share ends where a grapheme of the removed text starts.
        if (keep < removed.length) {
            let start = 0;
            for (const { index } of graphemes.segment(removed)) if (index <= keep) start = index;
            keep = start;
        }
        const deletions = [...graphemes.segment(removed.slice(keep))].length;
        const typed = text.slice(keep);
        for (let i = 0; i < deletions; ++i) remove(false, false);
        if (!typed) return;
        const bytes = payload(typed);
        if (!bytes) {
            refused();
            resync();
            return;
        }
        if (continued || deletions || forwarding()) {
            if (forward) forward('text', typed);
            else refused();
        } else if (captured) submit(typed, captured, bytes, true);
        else refused();
    };
    const compositionTarget = context ?? sink;
    listen(compositionTarget, 'compositionstart', (event) => {
        if (!event.isTrusted) {
            if (context) cancel();
            return;
        }
        const superseded = intent !== null;
        if (context) {
            // The field's text before it stays: the composition starts from it.
            state = 'CANCELLED';
            stateOwner = owner();
            intent = null;
            terminal = null;
            candidate = '';
            base = -1;
            tail = '';
            after = '';
            if (superseded || orphan) {
                platform = true;
                if (orphan === null) orphan = 'silent';
                return;
            }
            // A selection it replaces is no text the field holds.
            if (current() && selection() && !selection().collapsed) resync();
            platform = true;
        } else cancel();
        if (superseded) return;
        // Begun while an edit lands: its words go to the continuation.
        if (inWindow() && forwarding()) {
            state = 'COMPOSING';
            intent = PENDING;
            intentOwner = owner();
            return;
        }
        if (!inWindow() || !eligible() || !selection()) {
            // A composition no caret takes: nothing it sends is written.
            if (context && orphan === null) orphan = 'silent';
            return;
        }
        state = 'COMPOSING';
        intent = selection();
        intentOwner = owner();
    });
    listen(compositionTarget, 'compositionupdate', (event) => {
        if (!event.isTrusted || state !== 'COMPOSING') return;
        if (!holds()) {
            abandon();
            return;
        }
        if (event.data === '' || payload(event.data)) {
            candidate = event.data;
        } else cancel();
    });
    listen(compositionTarget, 'compositionend', (event) => {
        if (context) {
            platform = false;
            if (orphan) {
                // Its text was not written: the keyboard sees the field emptied.
                const report = orphan === 'report' && event.isTrusted && event.data !== '';
                orphan = null;
                resync();
                if (report) refused();
                return;
            }
            if (state !== 'COMPOSING') return;
            // Ended on the text its updates gave (a commit, or the keyboard finishing it): that
            // text, and what was committed after it, replace the run's tail it took.
            if (!event.isTrusted || event.data !== candidate || !holds()) {
                const lost = event.isTrusted && (candidate !== '' || tail !== '');
                cancel();
                if (lost) refused();
                return;
            }
            const captured = intent,
                continued = forwarded(),
                at = base < 0 ? run.length : base,
                removed = run.slice(at),
                text = candidate + tail + after;
            state = 'FINALIZING';
            stateOwner = owner();
            intent = null;
            terminal = null;
            candidate = '';
            base = -1;
            tail = '';
            after = '';
            run = run.slice(0, at) + text;
            // The page's caret ends after it all: so does the field's.
            context.updateSelection(run.length, run.length);
            replaceBefore(removed, text, captured, continued);
            trim();
            return;
        }
        if (!event.isTrusted || state !== 'COMPOSING') return;
        const bytes = payload(event.data);
        if (!bytes || !holds()) {
            cancel();
            if (bytes) refused();
            return;
        }
        // An end can mean cancellation. Retain only a bounded pending final;
        // it grants no commit without the independently observed final input.
        state = 'FINALIZING';
        stateOwner = owner();
        terminal = event.data;
        candidate = '';
    });
    if (context) {
        // Observed Chrome/Anthy protocol, not a buffer diff or end-only policy.
        // Every update is uncommitted until update -> empty formats -> trusted end.
        listen(context, 'textupdate', (event) => {
            // An input method's text may come with no key and no `beforeinput`.
            window.litrynView?.act();
            renew();
            const { updateRangeStart: from, updateRangeEnd: to, text } = event;
            if (orphan) return;
            if (!event.isTrusted) {
                cancel();
                return;
            }
            const bytes = payload(text);
            if (state === 'COMPOSING') {
                if (!holds() || (!bytes && text !== '')) {
                    cancel(true);
                    return;
                }
                const at = base < 0 ? null : base,
                    end = at === null ? null : at + candidate.length;
                if (at === null && from <= to && to <= run.length) {
                    // Its first update says where it is: at the caret, or over text of the run
                    // the keyboard composes again (a word it corrects).
                    base = from;
                    after = run.slice(to);
                    candidate = text;
                } else if (from === at && to === end) candidate = text;
                else if (at !== null && from === to && from === end + tail.length && bytes)
                    // Committed after the composition before it ends (a space): written after it.
                    tail += text;
                else cancel(true);
                return;
            }
            // Committed outside a composition: typed text, a deletion, or a correction replacing
            // text before the caret. A new input after a finished or cancelled sequence.
            if (from > to || to !== run.length || (!bytes && text !== '')) {
                const typed = text !== '';
                resync(typed);
                if (typed) refused();
                return;
            }
            if (state === 'FINALIZING' || state === 'CANCELLED') idle();
            const removed = run.slice(from, to);
            if (!removed && !text) return;
            // Typed while an edit lands: the continuation takes it.
            if (forwarding()) {
                run = run.slice(0, from) + text;
                replaceBefore(removed, text, null, true);
                trim();
                return;
            }
            if (!current() || !selection()) {
                resync(text !== '');
                if (text) refused();
                return;
            }
            const captured = selection();
            // A selection it replaces is no text the field holds.
            if (!captured.collapsed) {
                if (removed) {
                    resync();
                    return;
                }
                run = '';
            }
            run = run.slice(0, from) + text;
            // Its Undo steps are the session's typing run (EDITOR_APP "Typing and Undo").
            replaceBefore(removed, text, captured, false);
            trim();
        });
        listen(context, 'characterboundsupdate', () => position());
    }
    // Firefox may finalize before pointerdown/blur. A pointer interruption
    // conservatively cancels intent before that default platform completion.
    for (const type of ['pointermove', 'pointerdown'])
        listen(
            sink.ownerDocument,
            type,
            () => {
                if (intent) abandon();
            },
            true,
        );
    // A deletion the keyboard names no key for (an Android keyboard's Backspace: key 229, then
    // this): the page deletes as its own Backspace or Delete, by character or by word. A word's
    // composition edits its own preedit instead, and the page's own keys never reach here.
    const DELETIONS = {
        deleteContentBackward: [false, false],
        deleteContentForward: [true, false],
        deleteWordBackward: [false, true],
        deleteWordForward: [true, true],
    };
    listen(sink, 'beforeinput', (event) => {
        renew();
        const deletion = DELETIONS[event.inputType];
        if (deletion && event.isTrusted && !event.isComposing && intent === null) {
            event.preventDefault();
            clear();
            if (state === 'FINALIZING' || state === 'CANCELLED') idle();
            remove(...deletion);
            // The field loses what the page's key deletes: a grapheme before the caret; a word
            // or a selection is no longer known, and the field starts again empty.
            if (context && !orphan) {
                const [forward, word] = deletion,
                    selected = selection();
                const segments = [...graphemes.segment(run)];
                // Between an edit's publication and the next, there is none: the caret's.
                if (word || (selected && !selected.collapsed)) resync();
                else if (!forward && segments.length) {
                    const last = segments.at(-1).index;
                    context.updateText(last, run.length, '');
                    run = run.slice(0, last);
                    context.updateSelection(run.length, run.length);
                }
            }
            return;
        }
        if (context) {
            // Text the keyboard inserts reaches the field (`textupdate`); every other edit is
            // the page's own.
            if (event.inputType !== 'insertText') event.preventDefault();
            return;
        }
        const type = event.inputType;
        if (
            event.isTrusted &&
            state === 'COMPOSING' &&
            type === 'insertCompositionText' &&
            event.isComposing &&
            holds()
        ) {
            if (event.data === '' || payload(event.data)) {
                candidate = event.data;
                return;
            }
            cancel();
        }
        event.preventDefault();
        // Typed while an edit lands: the continuation takes it.
        if (
            event.isTrusted &&
            event.cancelable &&
            state === 'IDLE' &&
            !event.isComposing &&
            type === 'insertText' &&
            payload(event.data) &&
            forwarding()
        ) {
            clear();
            forward('text', event.data);
            return;
        }
        if (!event.isTrusted || !event.cancelable || (intent ? !holds() : !current())) {
            if (intent) cancel();
            clear();
            if (event.isTrusted && type === 'insertText' && event.data) refused();
            return;
        }
        if (
            intent &&
            !event.isComposing &&
            ['COMPOSING', 'FINALIZING'].includes(state) &&
            (type === 'insertFromComposition' || type === 'insertText')
        ) {
            if (terminal !== null && terminal !== event.data) {
                cancel();
                return;
            }
            commit(event.data);
            return;
        }
        if (intent) cancel();
        // A finished composition's duplicate final is not typed again; other text is new input.
        if (
            state === 'FINALIZING' &&
            intent === null &&
            !event.isComposing &&
            type === 'insertText' &&
            event.data !== committed
        )
            idle();
        if (state === 'IDLE' && !event.isComposing && type === 'insertText') {
            const bytes = payload(event.data);
            // Typed: its Undo steps are the session's typing run (EDITOR_APP "Typing and Undo").
            if (bytes && selection()) submit(event.data, selection(), bytes, true);
        }
        // Paste/default DOM edits and duplicate composition finals never dispatch here.
        if (state !== 'COMPOSING') clear();
    });
    listen(sink, 'input', (event) => {
        // Firefox/IBus/Anthy's manually witnessed finalization: trusted end,
        // then trusted noncomposing insertCompositionText. The input payload,
        // never sink.value or a composing update, is the committed literal.
        if (state === 'FINALIZING' && intent) {
            if (
                event.isTrusted &&
                !event.isComposing &&
                event.inputType === 'insertCompositionText' &&
                terminal !== null &&
                event.data === terminal
            ) {
                commit(event.data);
                return;
            }
            cancel();
            return;
        }
        if (state === 'COMPOSING') {
            if (!event.isTrusted || !event.isComposing || !holds()) cancel();
            return;
        }
        clear();
    });
    listen(sink, 'paste', (event) => {
        event.preventDefault();
        renew();
        // A composition still open, not one whose words are already written.
        const conflicted = intent !== null;
        cancel();
        if (!event.isTrusted || !event.cancelable) return;
        if (conflicted) {
            report(
                'Paste refused',
                'A word was still being composed: neither it nor the paste was written.',
            );
            return;
        }
        const waiting = forwarding();
        if (!waiting && (!current() || !selection())) {
            report(
                'Paste refused',
                'No current native caret: click in the text, then paste again.',
            );
            return;
        }
        const source = copiedSource(event.clipboardData);
        const value = pastedText(event.clipboardData);
        // An object alone is copied with no text beside its source.
        const bytes = source && value === '' ? new Uint8Array(0) : payload(value, true);
        if (!bytes) {
            report(
                'Paste refused',
                'Text of up to 64 KiB can be pasted here at once: paste a longer one in parts.',
            );
            return;
        }
        // CANCELLED consumes any trailing insertFromPaste/input. A subsequent
        // independent trusted key gesture or new publication restores IDLE.
        if (waiting) forward('paste', { text: value, source });
        else submit(value, selection(), bytes, false, source);
    });
    for (const type of ['cut', 'copy', 'drop'])
        listen(sink, type, (event) => event.preventDefault());
    // Leaving the field (a menu, a command, another pane) may move the caret: the field starts
    // again empty when the keyboard comes back.
    const lostFocus = () => {
        if (state === 'COMPOSING' || state === 'FINALIZING') abandon();
        else resync();
    };
    listen(sink, 'blur', lostFocus);
    listen(sink.ownerDocument.defaultView, 'blur', lostFocus);
    return Object.freeze({
        cancel,
        position,
        // A composition whose words go to the continuation does not depend on the selection;
        // a finished sequence holds none.
        selectionChanged: () => {
            if (intent !== null && !forwarded()) abandon();
        },
        // The caret placed or moved other than by this keyboard (a tap, a find, a command): the
        // field starts again empty, and a composition at the old caret ends unwritten.
        moved: () => {
            if (intent !== null && !forwarded()) abandon();
            else if (state !== 'COMPOSING') resync();
        },
        keydown: (event) => {
            if (!event.isTrusted) return true;
            if (event.key === 'Tab' && intent) {
                abandon();
                return false;
            }
            if (event.key === 'Escape') {
                const pending =
                    state === 'COMPOSING' ||
                    state === 'FINALIZING' ||
                    event.isComposing ||
                    event.keyCode === 229;
                cancel();
                return pending;
            }
            // A keyboard that names no key (229: Android's, an IME's) still begins a new gesture
            // once a commit is done: what it types next is new input.
            if (
                event.keyCode === 229 &&
                !event.isComposing &&
                (state === 'FINALIZING' || state === 'CANCELLED') &&
                intent === null &&
                terminal === null
            )
                idle();
            // A named key other than a character typed moves or edits at the caret as the page's
            // own: the field starts again empty.
            if (
                event.keyCode !== 229 &&
                !event.isComposing &&
                state !== 'COMPOSING' &&
                (event.key.length !== 1 || event.ctrlKey || event.metaKey || event.altKey)
            )
                resync();
            if (event.isComposing || event.keyCode === 229 || state === 'COMPOSING') return true;
            // A new real key gesture is an explicit sequence boundary, never a timer
            // or matching-text latch. Candidate-selection keydown happened earlier.
            if (state === 'FINALIZING' && event.key === 'Enter') return true;
            if (state === 'FINALIZING' || state === 'CANCELLED') idle();
            return false;
        },
        observe: () => ({
            state,
            field: context ? run.length : 0,
            candidateBytes: encoder.encode(candidate).length,
            hasIntent: intent !== null,
        }),
    });
};
