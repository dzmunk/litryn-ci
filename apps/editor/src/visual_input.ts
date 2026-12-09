import { editContextConstructor, nativeTextUpdate } from './native_bridge';
import type { NativeInputSink } from './native_bridge';
import type { EditorPorts } from './editor_ports';
import { createInspectionEngine, discardInspectionEngine } from './inspection_reader';
import type { FormatInfo } from './protocol';
import { VisualContinuation } from './visual_continuation';

// Owns formatKey, formats, continuationReason, continuationSink.
// Foreign access is restricted to these explicit application ports.
export function createVisualInput(
    ports: Pick<
        EditorPorts,
        | 'message'
        | 'shortcut'
        | 'adoptingFrame'
        | 'sourceComposition'
        | 'frame'
        | 'current'
        | 'upToDate'
        | 'querying'
        | 'queryWaiters'
        | 'command'
        | 'busy'
        | 'pending'
        | 'retire'
        | 'scheduleRender'
        | 'pump'
        | 'activePane'
        | 'dispatch'
        | 'status'
        | 'view'
        | 'post'
    >,
): Pick<
    EditorPorts,
    | 'formatKey'
    | 'formats'
    | 'continuation'
    | 'continuationReason'
    | 'continuationSink'
    | 'interruptContinuation'
    | 'installContinuationSink'
    | 'continueVisual'
    | 'selectionCommand'
    | 'selectionKey'
    | 'refreshFormats'
> {
    let clipboardOperation: { document: string | undefined } | null = null;
    let formatKey = '';
    let formats: FormatInfo[] = [];
    const continuation = new VisualContinuation();
    let continuationReason = 'Document typing was interrupted.';
    let continuationSink: NativeInputSink;
    function resumeUnchanged() {
        // The preview's submit handler must first release its in-flight input
        // controller. A successful no-op still owns the same exact native caret.
        // A replacement publication, if any, resumes through its adoption path.
        window.setTimeout(() => {
            void (async () => {
                while (ports.querying)
                    await new Promise<void>((resolve) => ports.queryWaiters.push(resolve));
                if (continuation.active && !ports.busy && ports.upToDate()) await continueVisual();
            })();
        }, 0);
    }
    function interruptContinuation(reason: string, uncertain = '') {
        if (!continuation.active) return;
        continuationReason = reason;
        continuation.interrupt(uncertain);
        // Retired paint may keep its caret while the continuation owns input.
        // Once that ownership ends, remove it without cancelling the replacement.
        const preview = ports.frame.contentWindow?.litrynPreview;
        if (preview && !preview.isActive()) preview.retire(preview.publication);
        if (continuation.recovery || continuation.recoveryActions.length)
            ports.message(`${reason} Unsent visual text is retained for recovery download.`);
    }
    function installContinuationSink() {
        const EC = editContextConstructor(window);
        continuationSink = document.createElement(EC ? 'div' : 'textarea');
        continuationSink.tabIndex = -1;
        continuationSink.setAttribute('aria-label', 'Pending committed document input');
        continuationSink.style.cssText =
            'position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0;pointer-events:none';
        if (EC) {
            continuationSink.setAttribute('role', 'textbox');
            continuationSink.editContext = new EC();
        }
        document.body.append(continuationSink);
        const surface = continuationSink.editContext || continuationSink;
        const eligible = () =>
            continuation.active &&
            document.activeElement === continuationSink &&
            document.hasFocus();
        const clear = () => {
            const ec = continuationSink.editContext;
            if (ec) {
                ec.updateText(0, ec.text.length, '');
                ec.updateSelection(0, 0);
            } else continuationSink.value = '';
        };
        const accept = (text: string) => {
            if (!eligible() || !continuation.append(text)) {
                interruptContinuation('Pending visual input limit or unsupported text.');
                ports.message(
                    'Input refused while document updates. Previously accepted text is retained.',
                );
            }
            clear();
        };
        if (continuationSink.editContext)
            surface.addEventListener('textupdate', (event) => {
                const e = nativeTextUpdate(event);
                if (
                    e &&
                    e.isTrusted &&
                    eligible() &&
                    e.updateRangeStart === 0 &&
                    e.updateRangeEnd === 0
                )
                    accept(e.text);
                else clear();
            });
        continuationSink.addEventListener('beforeinput', (event) => {
            const e = event as InputEvent;
            e.preventDefault();
            if (
                !continuationSink.editContext &&
                e.isTrusted &&
                e.cancelable &&
                !e.isComposing &&
                e.inputType === 'insertText' &&
                e.data
            )
                accept(e.data);
        });
        surface.addEventListener('compositionstart', () => {
            interruptContinuation('Wait for a current native caret before composing.');
            clear();
        });
        continuationSink.addEventListener('paste', (event) => {
            event.preventDefault();
            // The focused continuation owns committed input intentions, not stale
            // geometry. Paste remains a separate literal transaction; dispatch waits
            // for the same exact relocated native caret as following typed text.
            if (!event.isTrusted || !event.cancelable) return;
            const raw = event.clipboardData?.getData('text/plain');
            const text = typeof raw === 'string' ? raw.replace(/\r\n?/g, '\n') : '';
            if (
                !eligible() ||
                ports.sourceComposition ||
                ports.current?.document !== continuation.document ||
                !continuation.appendPaste(text)
            ) {
                interruptContinuation('Pending paste refused; earlier input is retained.');
                ports.message(
                    'Paste refused: a focused pending text intention and nonempty Unicode text/plain are required.',
                );
            }
            clear();
        });
        for (const type of ['cut', 'copy', 'drop'])
            continuationSink.addEventListener(type, (e) => {
                e.preventDefault();
                interruptContinuation('Clipboard input interrupted pending typing.');
                ports.message('Wait for a current native caret before visual clipboard input.');
            });
        continuationSink.addEventListener('input', clear);
        continuationSink.addEventListener('keydown', (event) => {
            if (event.key === 'Escape' || event.key === 'Tab') {
                interruptContinuation('Typing continuation cancelled.');
                return;
            }
            if (event.ctrlKey || event.metaKey) {
                if (ports.shortcut(event)) return;
            }
            if (event.isComposing || event.keyCode === 229) return;
            const action = ({ Enter: 1, Backspace: 2, Delete: 3 } as Record<string, number>)[
                event.key
            ];
            if (action && !event.shiftKey && !event.ctrlKey && !event.altKey && !event.metaKey) {
                event.preventDefault();
                if (!event.isTrusted) return;
                if (!eligible())
                    ports.message(
                        'Input refused while document updates. Previously accepted text is retained.',
                    );
                else if (!continuation.appendAction(action))
                    interruptContinuation('Pending document input limit reached.');
                return;
            }
            if (
                event.key.length > 1 &&
                !['Shift', 'Control', 'Alt', 'Meta', 'CapsLock'].includes(event.key)
            ) {
                event.preventDefault();
                ports.message(
                    'Document updating; wait for the exact new caret before navigation or structural editing.',
                );
            }
        });
        continuationSink.addEventListener('blur', () => {
            if (!ports.adoptingFrame) interruptContinuation('Focus changed during pending typing.');
        });
        document.addEventListener(
            'pointerdown',
            (event) => {
                const settings =
                    event.target instanceof Element &&
                    event.target.closest('#typography-panel,[aria-controls=typography-panel]');
                if (
                    settings &&
                    (ports.sourceComposition ||
                        continuation.active ||
                        ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent)
                ) {
                    event.preventDefault();
                    event.stopImmediatePropagation();
                    ports.message(
                        'Wait for pending input, or finish/cancel composition, before applying document settings.',
                    );
                    return;
                }
                // Opening a File/Edit/View menu is navigation, not an edit: keep focus on
                // pending input. Choosing an item is then admitted or refused as usual.
                if (event.target instanceof Element && event.target.closest('.app-menu>summary')) {
                    if (
                        ports.sourceComposition ||
                        continuation.active ||
                        ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent
                    )
                        event.preventDefault();
                    return;
                }
                interruptContinuation('Pointer action interrupted pending typing.');
            },
            true,
        );
        window.addEventListener('blur', () => {
            if (!ports.adoptingFrame) interruptContinuation('Window focus changed.');
        });
        window.addEventListener('pagehide', () => interruptContinuation('Page retired.'));
    }
    // One dispatch at a time: adoption, a no-op's resumption and a page becoming ready can each
    // ask. A request made while one runs is kept and served when it ends (an adoption can come
    // before the command that brought it returns), never dropped.
    let dispatching = false,
        again = false;
    async function continueVisual() {
        if (dispatching) {
            again = true;
            return;
        }
        dispatching = true;
        try {
            do {
                again = false;
                await continueOnce();
            } while (again);
        } finally {
            dispatching = false;
        }
    }
    async function continueOnce() {
        if (!continuation.active || !ports.current) return;
        const p = ports.frame.contentWindow?.litrynPreview;
        const selection = p?.selectionState().nativeSelection;
        let target = p?.commandSelection(p.publication);
        if (
            ports.current.document !== continuation.document ||
            ports.current.revision !== continuation.revision ||
            !ports.upToDate() ||
            !selection?.collapsed ||
            !target
        ) {
            interruptContinuation('Exact fresh caret unavailable.');
            return;
        }
        // A deletion's neighbour may stand in a frame the page has not yet placed: it waits for
        // the page to be ready (litrynEditorFrame.ready), as the page's own Backspace does.
        if (continuation.nextAction() >= 2 && p?.inputReady?.(p.publication) === false) return;
        const intention = continuation.takeCommand();
        if (!intention) {
            continuation.finish();
            p?.focusInput(p.publication);
            return;
        }
        const { text } = intention;
        let action = intention.action;
        if (action === 2 || action === 3) {
            const deletion = p?.deletionSelection(
                p.publication,
                action === 3,
                1 + continuation.countAction(action),
            );
            if (!deletion) {
                interruptContinuation('No exact native deletion range.');
                return;
            }
            continuation.consumeActions(action, deletion.consumed - 1);
            target = deletion.target;
            action = deletion.action;
        }
        continuationSink.focus({ preventScroll: true });
        if (ports.querying) await new Promise<void>((resolve) => ports.queryWaiters.push(resolve));
        if (!continuation.active) {
            continuation.recovery = text + continuation.recovery;
            return;
        }
        const result = await ports.command('visual', { target, action, text });
        if (result?.status === 0) {
            continuation.revision = result.revision;
            if (!result.committed) resumeUnchanged();
        } else {
            interruptContinuation(
                'Visual continuation was refused; remaining input is retained.',
                text,
            );
            p?.focusInput(p.publication);
        }
    }
    window.litrynEditorFrame = {
        createInspectionEngine,
        discardInspectionEngine,
        // Opt-in on a fresh launch URL: each changed-page reader load is checked against a
        // complete import (NATIVE_INSPECTION, incremental reader).
        readerVerify: /(^#|&)reader-verify=1(&|$)/.test(globalThis.location?.hash ?? ''),
        pointer: (win) => {
            if (win === ports.frame.contentWindow)
                interruptContinuation('Pointer action interrupted pending typing.');
        },
        report: (win, text) => {
            if (win === ports.frame.contentWindow && ports.upToDate())
                ports.message(String(text).slice(0, 512) + ' Source editing remains available.');
        },
        submit: async (win, target, action, text) => {
            if (
                win !== ports.frame.contentWindow ||
                !ports.upToDate() ||
                target[0] !== ports.current?.document ||
                target[1] !== ports.current.artifact?.generation ||
                target[2] !== ports.current.revision ||
                target[4] !== ports.current.artifact?.publication
            ) {
                if (win === ports.frame.contentWindow)
                    ports.message(
                        'Document updating: the edit was refused; source unchanged. Wait for the current page.',
                    );
                return { committed: false };
            }
            ports.activePane = 'document';
            const started = continuation.begin(ports.current!.document, ports.current!.revision);
            // Keys pressed while the edit lands are queued in the pending-input sink when this edit
            // began a continuation; else (input retained for recovery) the page keeps focus and
            // refuses them visibly.
            if (started) continuationSink.focus({ preventScroll: true });
            while (ports.querying)
                await new Promise<void>((resolve) => ports.queryWaiters.push(resolve));
            if (win !== ports.frame.contentWindow || !ports.upToDate()) {
                if (started)
                    interruptContinuation('Selection changed before input dispatch.', text);
                return { committed: false };
            }
            const result = await ports.command('visual', { target, action, text });
            if (started) {
                if (result?.status === 0) {
                    continuation.revision = result.revision;
                    if (!result.committed) resumeUnchanged();
                } else
                    interruptContinuation(
                        'Visual input was not acknowledged as a changed transaction.',
                        text,
                    );
            }
            return { committed: !!result?.committed, continuing: continuation.active };
        },
        clipboard: async (win, target, cut) => {
            const preview = ports.frame.contentWindow?.litrynPreview;
            const document = ports.current?.document;
            const valid = () => {
                const current = preview?.commandSelection(preview.publication);
                return (
                    win === ports.frame.contentWindow &&
                    preview === win.litrynPreview &&
                    ports.upToDate() &&
                    !ports.sourceComposition &&
                    !continuation.active &&
                    !preview?.observe().input?.hasIntent &&
                    current?.length === target.length &&
                    current.every((value, i) => value === target[i])
                );
            };
            if (clipboardOperation?.document === document || !valid()) {
                ports.message(
                    'Clipboard refused: finish pending input and select current native text.',
                );
                return;
            }
            const operation = { document };
            clipboardOperation = operation;
            try {
                while (ports.querying)
                    await new Promise<void>((resolve) => ports.queryWaiters.push(resolve));
                if (!valid()) throw Error('Selection changed before clipboard extraction.');
                ports.querying = true;
                ports.status();
                let result;
                try {
                    result = await ports.post('extract-text', {
                        document,
                        revision: target[2],
                        target,
                    });
                } finally {
                    ports.querying = false;
                    ports.queryWaiters.splice(0).forEach((resolve) => resolve());
                    ports.status();
                    void ports.pump();
                }
                if (result.status || typeof result.clipboard !== 'string')
                    throw Error('Native selection could not be extracted.');
                if (!result.clipboard.length)
                    throw Error('Select nonempty native text to copy or cut.');
                if (!valid()) throw Error('Selection changed before clipboard write.');
                await navigator.clipboard.writeText(result.clipboard);
                if (cut) {
                    if (!valid())
                        throw Error(
                            'Text copied, but selection changed before Cut; source unchanged.',
                        );
                    const outcome = await window.litrynEditorFrame!.submit(win, target, 0, '');
                    if (!outcome.committed) throw Error('Text copied, but native Cut was refused.');
                }
                if (ports.current?.document === document)
                    ports.message(
                        cut ? 'Cut native text to clipboard.' : 'Copied native text to clipboard.',
                    );
            } catch (error) {
                if (ports.current?.document === document)
                    ports.message(`Clipboard refused: ${String(error)}`);
            } finally {
                if (clipboardOperation === operation) clipboardOperation = null;
            }
        },
        history: (win, redo) => {
            if (win === ports.frame.contentWindow && ports.upToDate())
                void ports.dispatch(redo ? 'redo' : 'undo');
        },
        selection: (win) => {
            if (win === ports.frame.contentWindow) {
                if (!ports.adoptingFrame) interruptContinuation('Native selection changed.');
                ports.activePane = 'document';
                ports.frame.focus({ preventScroll: true });
                ports.status();
                queueMicrotask(() => void refreshFormats());
            }
        },
        keydown: (win, event) => win === ports.frame.contentWindow && ports.shortcut(event),
        // A Backspace or Delete the current page cannot take before its frames are placed: pending
        // input holds it, as it holds keys pressed while an edit lands, and applies it at the
        // page's exact caret once the page is ready.
        defer: (win, action) => {
            const p = ports.frame.contentWindow?.litrynPreview;
            if (
                win !== ports.frame.contentWindow ||
                !ports.current ||
                !ports.upToDate() ||
                p?.identity.revision !== ports.current.revision ||
                p.identity.publication !== ports.current.artifact?.publication
            ) {
                ports.message(
                    'Document updating: the key was refused. Source editing remains available.',
                );
                return;
            }
            ports.activePane = 'document';
            if (
                !(
                    continuation.active ||
                    continuation.begin(ports.current.document, ports.current.revision)
                ) ||
                !continuation.appendAction(action)
            ) {
                interruptContinuation('Pending document input limit reached.');
                ports.message(
                    'Document updating: the key was refused. Earlier pending input is retained for recovery.',
                );
                return;
            }
            continuationSink.focus({ preventScroll: true });
        },
        // The current page can take keys needing its stops now: pending input that waited for it
        // goes on. While a command or render is in flight, the publication it brings resumes it.
        ready: (win) => {
            if (
                win === ports.frame.contentWindow &&
                continuation.active &&
                !ports.busy &&
                ports.upToDate()
            )
                void continueVisual();
        },
    };
    function selectionCommand() {
        if (!ports.current || !ports.upToDate() || !ports.view) return null;
        if (ports.activePane === 'document') {
            const p = ports.frame.contentWindow?.litrynPreview,
                target = p?.commandSelection(p.publication);
            return target ? { visual: true, target, from: 0, to: 0 } : null;
        }
        const selected = ports.view.state.selection.main;
        return {
            visual: false,
            target: Array(10).fill('0') as string[],
            from: selected.from,
            to: selected.to,
        };
    }
    function selectionKey() {
        const selection = selectionCommand();
        return selection && ports.current
            ? JSON.stringify([ports.current.document, ports.current.revision, selection])
            : '';
    }
    async function refreshFormats() {
        const buttons = ['bold', 'italic', 'strike'].map(
            (name) => document.querySelector<HTMLButtonElement>(`[data-command=${name}]`)!,
        );
        const selection = selectionCommand(),
            key = selectionKey();
        const collapsed =
            selection &&
            (selection.visual
                ? ports.frame.contentWindow?.litrynPreview?.selectionState().nativeSelection
                      ?.collapsed
                : selection.from === selection.to);
        if (!selection || !key || collapsed) {
            formatKey = '';
            buttons.forEach((b) => {
                b.disabled = true;
                b.title = 'Select text in a current document to format';
                b.removeAttribute('aria-pressed');
            });
            return;
        }
        if (ports.querying || ports.busy) return;
        if (key === formatKey) return;
        buttons.forEach((b) => (b.disabled = true));
        ports.querying = true;
        try {
            const values: FormatInfo[] = [];
            for (let wrapper = 0; wrapper < buttons.length; wrapper++) {
                if (key !== selectionKey()) return;
                const result = await ports.post('format-state', {
                    document: ports.current!.document,
                    revision: ports.current!.revision,
                    kind: 'format',
                    ...selection,
                    wrapper,
                    state: 1,
                });
                values.push(
                    result.status
                        ? { state: 0, on: false, off: false, reason: result.status }
                        : result.format,
                );
            }
            if (key !== selectionKey()) return;
            formats = values;
            formatKey = key;
            buttons.forEach((b, i) => {
                const f = values[i];
                b.disabled = f.state === 2 ? !f.off : !f.on;
                b.title = b.disabled
                    ? `Formatting unavailable for this selection (native reason ${f.reason})`
                    : [
                          'Bold (Ctrl/Cmd+B)',
                          'Italic (Ctrl/Cmd+I)',
                          'Strikethrough (Ctrl/Cmd+Shift+X)',
                      ][i];
                if (f.state)
                    b.setAttribute('aria-pressed', f.state === 3 ? 'mixed' : String(f.state === 2));
                else b.removeAttribute('aria-pressed');
            });
        } catch (error) {
            ports.message(String(error));
        } finally {
            ports.querying = false;
            ports.status();
            ports.queryWaiters.splice(0).forEach((resolve) => resolve());
            void ports.pump();
            if (key !== selectionKey()) queueMicrotask(() => void refreshFormats());
        }
    }
    return {
        get formatKey() {
            return formatKey;
        },
        set formatKey(value) {
            formatKey = value;
        },
        get formats() {
            return formats;
        },
        set formats(value) {
            formats = value;
        },
        continuation,
        get continuationReason() {
            return continuationReason;
        },
        set continuationReason(value) {
            continuationReason = value;
        },
        get continuationSink() {
            return continuationSink;
        },
        set continuationSink(value) {
            continuationSink = value;
        },
        interruptContinuation,
        installContinuationSink,
        continueVisual,
        selectionCommand,
        selectionKey,
        refreshFormats,
    };
}
