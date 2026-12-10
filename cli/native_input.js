'use strict';
// Event adapter only: no source mirror, segmentation, geometry or mutation policy.
// Each factory belongs to one immutable publication. Replacement always uses the
// existing host transaction, which independently revalidates the opaque selection.
window.litrynNativeInput = ({
    sink,
    eligible,
    selection,
    submit,
    report,
    caretBounds = () => null,
    signal,
}) => {
    const listen = (target, type, callback, options = {}) =>
        target?.addEventListener(type, callback, {
            ...(typeof options === 'boolean' ? { capture: options } : options),
            ...(signal ? { signal } : {}),
        });
    let state = 'IDLE',
        intent = null,
        candidate = '',
        terminal = null;
    const context = sink.editContext;
    let finalStage = 0,
        finalPayload = null;
    const encoder = new TextEncoder();
    const focused = () =>
        sink.ownerDocument.activeElement === sink && sink.ownerDocument.hasFocus?.() !== false;
    const current = () => eligible() && focused();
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
    const clear = () => {
        candidate = '';
        finalStage = 0;
        finalPayload = null;
        if (context) {
            context.updateText(0, context.text.length, '');
            context.updateSelection(0, 0);
        } else sink.value = '';
    };
    const position = () => {
        if (!context) return;
        const bounds = caretBounds();
        if (!bounds) return;
        context.updateControlBounds(bounds);
        context.updateSelectionBounds(bounds);
    };
    const cancel = () => {
        state = 'CANCELLED';
        intent = null;
        terminal = null;
        clear();
    };
    const idle = () => {
        state = 'IDLE';
        intent = null;
        terminal = null;
        clear();
    };
    const commit = (value) => {
        const bytes = payload(value);
        if (
            !['COMPOSING', 'FINALIZING'].includes(state) ||
            !bytes ||
            !intent ||
            !current() ||
            selection() !== intent
        ) {
            cancel();
            return;
        }
        const captured = intent;
        // Consume before invoking anything that can dispatch a source request.
        state = 'FINALIZING';
        intent = null;
        terminal = null;
        clear();
        submit(value, captured, bytes);
    };
    const compositionTarget = context ?? sink;
    listen(compositionTarget, 'compositionstart', (event) => {
        if (!event.isTrusted) {
            if (context) cancel();
            return;
        }
        const superseded = intent !== null;
        cancel();
        if (superseded) return;
        if (!current() || !selection()) return;
        state = 'COMPOSING';
        intent = selection();
    });
    listen(compositionTarget, 'compositionupdate', (event) => {
        if (!event.isTrusted || state !== 'COMPOSING') return;
        if (!current() || selection() !== intent) {
            cancel();
            return;
        }
        if (event.data === '' || payload(event.data)) {
            candidate = event.data;
        } else cancel();
    });
    listen(compositionTarget, 'compositionend', (event) => {
        if (context) {
            if (state !== 'COMPOSING') return;
            const value = finalPayload;
            if (event.isTrusted && finalStage === 2 && value !== null && event.data === value) {
                commit(value);
                return;
            }
            cancel();
            return;
        }
        if (!event.isTrusted || state !== 'COMPOSING') return;
        if (!payload(event.data) || !current() || selection() !== intent) {
            cancel();
            return;
        }
        // An end can mean cancellation. Retain only a bounded pending final;
        // it grants no commit without the independently observed final input.
        state = 'FINALIZING';
        terminal = event.data;
        candidate = '';
    });
    if (context) {
        // Observed Chrome/Anthy protocol, not a buffer diff or end-only policy.
        // Every update is uncommitted until update -> empty formats -> trusted end.
        listen(context, 'textupdate', (event) => {
            finalStage = 0;
            finalPayload = null;
            if (!event.isTrusted || !current()) {
                const typed = state === 'IDLE' && event.isTrusted && event.text !== '';
                cancel();
                if (typed) refused();
                return;
            }
            const bytes = payload(event.text);
            if (state === 'COMPOSING') {
                if (
                    selection() !== intent ||
                    event.updateRangeStart !== 0 ||
                    event.updateRangeEnd !== candidate.length ||
                    (!bytes && event.text !== '')
                ) {
                    cancel();
                    return;
                }
                candidate = event.text;
                if (bytes) {
                    finalStage = 1;
                    finalPayload = event.text;
                }
                return;
            }
            if (
                state === 'IDLE' &&
                bytes &&
                event.updateRangeStart === 0 &&
                event.updateRangeEnd === 0 &&
                selection()
            ) {
                const captured = selection();
                state = 'FINALIZING';
                clear();
                submit(event.text, captured, bytes);
                return;
            }
            clear();
        });
        listen(context, 'textformatupdate', (event) => {
            if (state !== 'COMPOSING') return;
            if (!event.isTrusted || !current() || selection() !== intent) {
                cancel();
                return;
            }
            finalStage = finalStage === 1 && event.getTextFormats().length === 0 ? 2 : 0;
            if (!finalStage) finalPayload = null;
        });
        listen(context, 'characterboundsupdate', () => {
            finalStage = 0;
            finalPayload = null;
            position();
        });
    }
    // Firefox may finalize before pointerdown/blur. A pointer interruption
    // conservatively cancels intent before that default platform completion.
    for (const type of ['pointermove', 'pointerdown'])
        listen(
            sink.ownerDocument,
            type,
            () => {
                if (intent) cancel();
            },
            true,
        );
    listen(sink, 'beforeinput', (event) => {
        if (context) {
            finalStage = 0;
            finalPayload = null;
            event.preventDefault();
            return;
        }
        const type = event.inputType;
        if (
            event.isTrusted &&
            state === 'COMPOSING' &&
            type === 'insertCompositionText' &&
            event.isComposing &&
            current() &&
            selection() === intent
        ) {
            if (event.data === '' || payload(event.data)) {
                candidate = event.data;
                return;
            }
            cancel();
        }
        event.preventDefault();
        if (!event.isTrusted || !event.cancelable || !current()) {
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
        if (state === 'IDLE' && !event.isComposing && type === 'insertText') {
            const bytes = payload(event.data);
            if (bytes && selection()) submit(event.data, selection(), bytes);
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
            if (!event.isTrusted || !event.isComposing || !current() || selection() !== intent)
                cancel();
            return;
        }
        clear();
    });
    listen(sink, 'paste', (event) => {
        event.preventDefault();
        const conflicted = state === 'COMPOSING' || state === 'FINALIZING';
        cancel();
        if (!event.isTrusted || !event.cancelable || conflicted || !current() || !selection())
            return;
        const captured = selection();
        const raw = event.clipboardData?.getData('text/plain');
        // Bound before normalization; only clipboard transport normalizes endings.
        const value =
            typeof raw === 'string' && raw.length <= 65536 ? raw.replace(/\r\n?/g, '\n') : null;
        const bytes = payload(value, true);
        if (!bytes) {
            report(
                'Paste refused',
                'Nonempty Unicode text/plain up to 64 KiB, without unsupported controls, required.',
            );
            return;
        }
        // CANCELLED consumes any trailing insertFromPaste/input. A subsequent
        // independent trusted key gesture or new publication restores IDLE.
        submit(value, captured, bytes);
    });
    for (const type of ['cut', 'copy', 'drop'])
        listen(sink, type, (event) => event.preventDefault());
    const lostFocus = () => {
        if (state === 'COMPOSING' || state === 'FINALIZING') cancel();
    };
    listen(sink, 'blur', lostFocus);
    listen(sink.ownerDocument.defaultView, 'blur', lostFocus);
    return Object.freeze({
        cancel,
        position,
        selectionChanged: () => {
            if (state === 'COMPOSING' || state === 'FINALIZING') cancel();
        },
        keydown: (event) => {
            if (!event.isTrusted) return true;
            finalStage = 0;
            finalPayload = null;
            if (event.key === 'Tab' && intent) {
                cancel();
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
            if (event.isComposing || event.keyCode === 229 || state === 'COMPOSING') return true;
            // A new real key gesture is an explicit sequence boundary, never a timer
            // or matching-text latch. Candidate-selection keydown happened earlier.
            if (state === 'FINALIZING' && event.key === 'Enter') return true;
            if (state === 'FINALIZING' || state === 'CANCELLED') idle();
            return false;
        },
        observe: () => ({
            state,
            candidateBytes: encoder.encode(candidate).length,
            hasIntent: intent !== null,
        }),
    });
};
