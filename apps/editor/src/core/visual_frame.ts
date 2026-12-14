// The page's way back to the editor (window.litrynEditorFrame): the preview frame submits its
// edits, copies, history steps, deferred keys and the input typed while an edit lands here, and
// each is answered only for the preview the editor currently shows at the session's current
// publication. The page keeps the keyboard throughout (EDITOR_APP "One keyboard owner").
import { createInspectionEngine, discardInspectionEngine } from '../inspection_reader';
import { fault, refusal, say, shown as shownText } from '../messages/say';
import { carried, continueVisual, visualCommand } from './visual_continue';
import { refreshFormats } from './visual_formats';
import type { CaretMove } from './visual_continuation';
import { type PendingKind, pendingInput } from './visual_pending';
import { type VisualInput, interrupt, preview, shown } from './visual_input_state';

/** Whether a page target names the session's current document, revision and publication. */
function currentTarget({ deps }: VisualInput, target: string[]) {
    const current = deps.session.current;
    return (
        deps.publication.upToDate() &&
        target[0] === current?.document &&
        target[1] === current.artifact?.generation &&
        target[2] === current.revision &&
        target[4] === current.artifact?.publication
    );
}

/** An edit the page submits: keys pressed while it lands begin a continuation. */
async function submit(
    v: VisualInput,
    win: Window,
    target: string[],
    action: number,
    text: string,
    typed = false,
) {
    const { state, deps } = v;
    if (!shown(v, win) || !currentTarget(v, target)) {
        if (shown(v, win)) deps.message(say('input.retype'));
        return { committed: false };
    }
    deps.takePage();
    const current = deps.session.current!;
    const started = state.continuation.begin(current.document, current.revision);
    // Keys pressed while the edit lands reach the continuation through the bridge (`pending`)
    // when this edit began one; else (input retained for recovery) they are refused visibly.
    // With the host slot free the command is sent first, in this same turn: the status and every
    // panel refresh come after the request has left.
    if (deps.session.querying) await deps.session.waitSlot();
    if (!shown(v, win) || !deps.publication.upToDate()) {
        if (started) interrupt(v, 'selection-changed', text);
        return { committed: false };
    }
    const result = await visualCommand(v, target, action, text, typed);
    if (started && !carried(v, result)) interrupt(v, 'edit-refused', text);
    return { committed: !!result?.committed, continuing: state.continuation.active };
}

/** The page's selection still matches `target`, with no input waiting on it. */
function stillSelected(v: VisualInput, win: Window, target: string[]) {
    const p = preview(v);
    const selected = p?.commandSelection(p.publication);
    return (
        shown(v, win) &&
        p === win.litrynPreview &&
        v.deps.publication.upToDate() &&
        !v.deps.source.composing &&
        !v.state.continuation.active &&
        !p?.observe().input?.hasIntent &&
        selected?.length === target.length &&
        selected.every((value, i) => value === target[i])
    );
}

/** The selected text, extracted at its revision in the host slot. */
async function extract(v: VisualInput, document: string | undefined, target: string[]) {
    const result = await v.deps.session.ask(() =>
        v.deps.post('extract-text', { document, revision: target[2], target }),
    );
    if (result.status || typeof result.clipboard !== 'string') throw refusal('input.copy-failed');
    if (!result.clipboard.length) throw refusal('input.select-to-copy');
    return result.clipboard;
}

/** Copy or Cut of the page's selection: its text goes to the clipboard, and Cut then deletes
 * it as an edit of its own. */
async function clipboard(v: VisualInput, win: Window, target: string[], cut: boolean) {
    const { state, deps } = v;
    const document = deps.session.current?.document;
    const valid = () => stillSelected(v, win, target);
    if (state.clipboard?.document === document || !valid())
        return deps.message(say('editor.still-updating'));
    const operation = { document };
    state.clipboard = operation;
    try {
        await deps.session.waitSlot();
        if (!valid()) throw refusal('input.selection-changed');
        const text = await extract(v, document, target);
        if (!valid()) throw refusal('input.selection-changed');
        try {
            await navigator.clipboard.writeText(text);
        } catch (error) {
            fault(error);
            throw refusal('input.clipboard-denied');
        }
        if (cut) {
            if (!valid()) throw refusal('input.copied-not-cut');
            const outcome = await submit(v, win, target, 0, '');
            if (!outcome.committed) throw refusal('input.copied-not-cut');
        }
        // The clipboard is not seen: what it now holds is said.
        if (deps.session.current?.document === document)
            deps.message(say(cut ? 'input.cut' : 'input.copied'), 'confirmation');
    } catch (error) {
        if (deps.session.current?.document === document) deps.message(shownText(error));
    } finally {
        if (state.clipboard === operation) state.clipboard = null;
    }
}

/** A Backspace or Delete the current page cannot take before its frames are placed: the
 * continuation holds it, as it holds keys pressed while an edit lands, and applies it at the
 * page's exact caret once the page is ready. */
function defer(v: VisualInput, win: Window, action: number) {
    const { state, deps } = v;
    const p = preview(v),
        current = deps.session.current;
    if (
        !shown(v, win) ||
        !current ||
        !deps.publication.upToDate() ||
        p?.identity.revision !== current.revision ||
        p.identity.publication !== current.artifact?.publication
    )
        return deps.message(say('input.retype'));
    deps.takePage();
    const { continuation } = state;
    if (
        !(continuation.active || continuation.begin(current.document, current.revision)) ||
        !continuation.appendAction(action)
    ) {
        interrupt(v, 'limit');
        // Typing it kept says so itself (interrupt).
        if (!continuation.recovery && !continuation.recoveryActions.length)
            deps.message(say('input.retype'));
    }
}

/** The shell's editing controls, by what they are rather than by the kit's names: a native field
 * that takes typing, editable text, and the ARIA roles that take keys (a kit dropdown is a
 * combobox). A plain button, a switch or a check box holds no keyboard: after Bold, typing goes
 * on in the document. */
const EDITING = [
    'input:not([type=button], [type=submit], [type=reset], [type=checkbox], [type=radio], [type=image], [type=hidden])',
    'select',
    'textarea',
    '[contenteditable]:not([contenteditable=false])',
    ...['textbox', 'combobox', 'listbox', 'spinbutton', 'slider', 'searchbox'].map(
        (role) => `[role=${role}]`,
    ),
].join(', ');

/** Whether the keyboard stays where the person put it in the shell, outside the page's frame: an
 * editing control, or an open menu. */
function shellHoldsKeyboard(active: Element | null) {
    if (!(active instanceof HTMLElement) || active instanceof HTMLIFrameElement) return false;
    const menu = active.closest('[role=menu]');
    return active.matches(EDITING) || (menu instanceof HTMLElement && !menu.hidden);
}

/** The page's selection moved: typing in flight ends, the page takes the keyboard unless the
 * person is in an editing control of the shell, and the format states follow. */
function selection(v: VisualInput, win: Window) {
    const { deps } = v;
    if (!shown(v, win)) return true;
    // A move the continuation carries ends the typing run, as the page's own key does, and
    // the continuation goes on.
    if (!deps.publication.adoptingFrame) {
        deps.session.sourceBoundary++;
        deps.moved();
    }
    if (!deps.publication.adoptingFrame && !v.state.moving) interrupt(v, 'selection-changed');
    deps.takePage();
    // A selection the page moves by itself (its caret settling after a click, a publication
    // restoring it) never takes the keyboard from an editing control of the shell the person has
    // gone to since: their keys go where they put them.
    const keyboard = !shellHoldsKeyboard(document.activeElement);
    if (keyboard) deps.publication.frame.focus({ preventScroll: true });
    deps.status();
    queueMicrotask(() => void refreshFormats(v));
    return keyboard;
}

/** A caret key whose move reaches a page still pending: every page is completed, then the page
 * that shows them makes the move, so its caret is placed only on an exact page. A move the person
 * made meanwhile, or another document, drops it. */
async function completeFor(v: VisualInput, win: Window, move: CaretMove) {
    const { deps } = v;
    if (!shown(v, win)) return;
    const document = deps.session.current?.document;
    const boundary = deps.session.sourceBoundary;
    try {
        await deps.session.completePages();
    } catch (error) {
        deps.message(shownText(error));
        return;
    }
    if (deps.session.current?.document !== document || deps.session.sourceBoundary !== boundary)
        return;
    const p = preview(v);
    if (!p?.moveCaret?.(p.publication, { ...move, completed: true }))
        deps.message(say('input.move-again'));
}

export function installFrameBridge(v: VisualInput) {
    const { state, deps } = v;
    window.litrynEditorFrame = {
        createInspectionEngine,
        discardInspectionEngine,
        // Opt-in on a fresh launch URL: each changed-page reader load is checked against a
        // complete import (OUTPUT, changed-page loads).
        readerVerify: /(^#|&)reader-verify=1(&|$)/.test(globalThis.location?.hash ?? ''),
        pointer: (win) => {
            if (!shown(v, win)) return;
            deps.session.sourceBoundary++;
            // A press places the caret: typing rests at once, as a move of the caret does.
            deps.rest.typed('move');
            interrupt(v, 'pointer');
            // The person went to the page: it holds the keyboard from here, a field of the shell
            // they left included (the page's press takes no focus of its own).
            deps.publication.frame.focus({ preventScroll: true });
        },
        typed: (win, kind) => {
            if (shown(v, win)) deps.rest.typed(kind);
        },
        // What the shown page refused the person, said even while it is being replaced.
        report: (win, text) => {
            if (shown(v, win)) deps.message(String(text).slice(0, 512));
        },
        submit: (win, target, action, text, typed) => submit(v, win, target, action, text, typed),
        clipboard: (win, target, cut) => clipboard(v, win, target, cut),
        history: (win, redo) => {
            if (shown(v, win) && deps.publication.upToDate()) deps.history(redo);
        },
        selection: (win) => selection(v, win),
        keydown: (win, event) => shown(v, win) && deps.shortcut(event),
        problem: (win, invocation, x, y) => {
            if (shown(v, win) && deps.publication.upToDate()) deps.problem(invocation, x, y);
        },
        defer: (win, action) => defer(v, win, action),
        continuing: (win) => shown(v, win) && state.continuation.active,
        pending: (win, kind, value) => {
            if (shown(v, win)) pendingInput(v, kind as PendingKind, value);
        },
        complete: (win, move) => void completeFor(v, win, move),
        // The page's field left focus: input it held for the continuation ends there.
        blurred: (win) => {
            if (shown(v, win) && !deps.publication.adoptingFrame) interrupt(v, 'focus');
        },
        // The current page can take keys needing its stops now: pending input that waited for it
        // goes on. While a command or render is in flight, the publication it brings resumes it.
        ready: (win) => {
            if (!shown(v, win) || deps.session.busy || !deps.publication.upToDate()) return;
            if (state.continuation.active) void continueVisual(v);
        },
    };
}
