// The page's way back to the editor (window.litrynEditorFrame): the preview frame submits its
// edits, copies, history steps, deferred keys and the input typed while an edit lands here, and
// each is answered only for the preview the editor currently shows at the session's current
// publication. The page keeps the keyboard throughout (EDITOR_APP "One keyboard owner").
import { createInspectionEngine, discardInspectionEngine } from '../inspection_reader';
import { Refusal, fault, refusal, say, shown as shownText } from '../messages/say';
import { writeClipboard } from './copied_source';
import { continueVisual } from './visual_continue';
import { caretPlace, dropFormats, refreshFormats } from './visual_formats';
import { caretAt } from './caret_formats';
import { dropBlock } from './visual_block';
import { type PendingKind, awaitPages, pendingInput } from './visual_pending';
import { defer, submit } from './visual_submit';
import { inTurn, leave } from './visual_turns';
import type { MarginField } from '../edits/header_footer_facts';
import {
    type VisualInput,
    focusPage,
    interrupt,
    keyboardOnPage,
    notTaken,
    preview,
    settling,
    shown,
    startRun,
    unmapped,
} from './visual_input_state';
import { shellHoldsKeyboard } from './shell_keyboard';

type Refused = 'input.selection-changed' | 'input.copied-not-cut';

/** The page's selection named by the publication shown now, while nobody has moved it since it was
 * `target`, at the same text and with no input waiting on it; else null. */
function stillSelected(v: VisualInput, win: Window, target: string[]) {
    const p = preview(v);
    const selected = p?.commandSelection(p.publication);
    // Pages completed meanwhile bring a publication of the same text: the document, the revision
    // and the selection's own stops are what name it.
    const same = [0, 2, 7, 8, 9].every((i) => selected?.[i] === target[i]);
    return shown(v, win) &&
        p === win.litrynPreview &&
        v.deps.publication.upToDate() &&
        !v.deps.source.composing &&
        !v.state.continuation.active &&
        !p?.observe().input?.hasIntent &&
        same
        ? selected!
        : null;
}

/** The selection `target` names, once nothing else holds the session: a reading ends first, and
 * other work on the same text that takes the session then. Refused with `why` when it has moved. */
async function selectedStill(v: VisualInput, win: Window, target: string[], why: Refused) {
    const { session, publication } = v.deps;
    await session.waitSlot();
    if (!publication.upToDate()) await session.settled();
    const now = stillSelected(v, win, target);
    if (!now) throw refusal(why);
    return now;
}

/** The selected text and its source, extracted at its revision in the host slot. */
async function extract(v: VisualInput, win: Window, target: string[]) {
    const result = await v.deps.session.ask(async () => {
        const now = stillSelected(v, win, target);
        if (!now) throw refusal('input.selection-changed');
        return v.deps.ask('extract-text', { document: now[0], revision: now[2], target: now });
    });
    if (result.status || typeof result.clipboard !== 'string') throw refusal('input.copy-failed');
    const source = result.clipboardSource ?? '';
    if (!result.clipboard.length && !source) throw refusal('input.select-to-copy');
    return { text: result.clipboard, source };
}

/** Copy or Cut of the selection the page shows once what is typed before it has landed: its text
 * goes to the clipboard, and Cut then deletes it as an edit of its own. */
async function clipboard(v: VisualInput, cut: boolean) {
    const { state, deps } = v;
    const document = deps.session.current?.document;
    try {
        if (!deps.publication.upToDate()) await deps.session.settled();
    } catch (error) {
        return deps.message(shownText(error));
    }
    const p = preview(v);
    const win = deps.publication.frame.contentWindow!,
        target = p?.commandSelection(p.publication);
    if (!target) return deps.message(say('input.select-to-copy'));
    if (state.clipboard?.document === document || !stillSelected(v, win, target))
        return deps.message(say('editor.still-updating'));
    const operation = { document };
    state.clipboard = operation;
    try {
        await selectedStill(v, win, target, 'input.selection-changed');
        const { text, source } = await extract(v, win, target);
        await selectedStill(v, win, target, 'input.selection-changed');
        try {
            await writeClipboard(text, source);
        } catch (error) {
            if (error instanceof Refusal) throw error;
            fault(error);
            throw refusal('input.clipboard-denied');
        }
        if (cut) {
            const now = await selectedStill(v, win, target, 'input.copied-not-cut');
            const outcome = await submit(v, win, now, 0, '');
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

/** The page's selection moved: typing in flight ends, the page takes the keyboard unless the
 * person is in an editing control of the shell, and the format states follow. Only the person's
 * own press or key (`person`) takes the editor's pane: a selection the page moves by itself (a
 * restore on install or adoption, a reveal, a placement the editor asked for) leaves it where it
 * is, the Source pane's caret and format states with it. */
function selection(v: VisualInput, win: Window, person: boolean) {
    const { deps } = v;
    if (!shown(v, win)) return true;
    // A move the continuation carries, or the press it waits for, ends the typing run, as the
    // page's own key does, and the continuation goes on.
    if (!deps.publication.adoptingFrame) {
        startRun(v);
        deps.moved();
    }
    if (!v.state.moving) {
        v.state.apart = null;
        dropBlock(v);
    }
    if (!deps.publication.adoptingFrame && !v.state.moving && !v.state.continuation.pressNext)
        interrupt(v, 'selection-changed');
    // A caret key or press carried after the person went elsewhere leaves them there.
    const here = !v.state.moving || keyboardOnPage(v);
    if (person && here) deps.takePage();
    const p = preview(v);
    if (!deps.publication.adoptingFrame || v.state.caretFormats?.over)
        caretAt(v, p?.commandSelection(p.publication) ?? null, person);
    // A selection the page moves by itself (its caret settling after a click, a publication
    // restoring it) never takes the keyboard from an editing control of the shell the person has
    // gone to since, nor from the page's drawing, where the canvas draws the handle of an object
    // chosen on it: their keys go where they put them. The frame's own focus is on its body once
    // the keyboard has left the frame.
    // The frame focused already (keys typed in a row) is not focused again, which would read the
    // editor's style after the installation wrote it.
    const onPage = !person && !!win.document.activeElement?.closest('svg.page');
    const keyboard = here && !shellHoldsKeyboard(document.activeElement) && !onPage;
    const frame = deps.publication.frame;
    if (keyboard && document.activeElement !== frame) frame.focus({ preventScroll: true });
    deps.status();
    queueMicrotask(() => void refreshFormats(v));
    // A move the continuation carries tells this itself, before what follows it.
    if (!v.state.moving) leave(v);
    return keyboard;
}

/** Escape: a chosen block goes, or what is chosen at the caret, or being chosen, for the text typed
 * next; whether there was one. */
function letGo(v: VisualInput, block: boolean) {
    const { choosing } = v.state;
    if (block) interrupt(v, 'cancelled');
    else if (choosing && preview(v)?.selectionState().nativeSelection?.collapsed)
        choosing.givenUp = true;
    else if (caretPlace(v)?.chosen.length) dropFormats(v);
    else return false;
    return true;
}

/** A key pressed on the page: the command it runs, if any, was given there. */
function pageKey(v: VisualInput, event: KeyboardEvent) {
    const { state, deps } = v;
    if (event.key !== 'Backspace' && event.key !== 'Delete') {
        state.apart = null;
        const block = !!state.block;
        dropBlock(v);
        if (event.key === 'Escape' && letGo(v, block)) {
            event.preventDefault();
            return true;
        }
    }
    state.key = true;
    try {
        return deps.shortcut(event);
    } finally {
        state.key = false;
    }
}

/** A page's header and footer (EDITING "Headers and footers on the page"): its margins, for the
 * caret held where it shows none, and the first key typed there, written in its turn, the keys
 * typed after it going on at the caret it leaves in that page's copy. */
function marginBridge(v: VisualInput) {
    const { deps } = v;
    return {
        margins: (win: Window, page: number) => (shown(v, win) ? deps.pageMargins(page) : null),
        marginTyped: (win: Window, page: number, field: MarginField, text: string) => {
            if (!shown(v, win)) return;
            const publication = preview(v)?.publication,
                document = deps.session.current?.document;
            if (!publication || !document || !deps.publication.upToDate())
                return deps.message(say('input.retype'));
            deps.takePage();
            void inTurn(v, async () => {
                const result = await deps.marginTyped(publication, page, field, text);
                if (result.kind !== 'ok') notTaken(v, 'edit-refused', text, document);
            });
        },
    };
}

/** What was set where nothing is typed yet (EDITING "Settings before any text"): the page's caret
 * is `dropped`, gone from every text; and whether the page hands its next press over, to be taken
 * once what the caret left there has gone, once a command given elsewhere, whose answer brings a
 * caret of its own, is answered, or once the page's frames have their places and its objects their
 * handles (EDITOR_APP "A press that meets pending work"). */
function leaveBridge(v: VisualInput) {
    const { state, deps } = v;
    const placeless = () => unmapped(v) || !!state.presses?.unplaced();
    return {
        dropped: (win: Window) => {
            if (!shown(v, win)) return;
            if (!state.moving) leave(v);
            deps.status();
        },
        carries: (win: Window) =>
            shown(v, win) &&
            (!!deps.session.current?.provisional ||
                deps.session.giving ||
                (!state.continuation.kept && placeless())),
    };
}

/** A press on the page places the caret: typing rests at once, as a move of the caret does. */
function pointer(v: VisualInput, win: Window) {
    const { state, deps } = v;
    if (!shown(v, win)) return;
    // What is typed before the press still lands, in its typing run; the press follows.
    if (!state.continuation.open) startRun(v);
    state.apart = null;
    dropBlock(v);
    deps.rest.typed('move');
    // The person went to the page: it holds the keyboard from here, a field of the shell they left
    // included (the page's press takes no focus of its own), and is the pane in use, whenever the
    // press has its turn.
    focusPage(v);
    deps.takePage();
}

export function installFrameBridge(v: VisualInput) {
    const { state, deps } = v;
    window.litrynEditorFrame = {
        createInspectionEngine,
        discardInspectionEngine,
        // Opt-in on a fresh launch URL: each changed-page reader load is checked against a
        // complete import (OUTPUT, changed-page loads).
        readerVerify: /(^#|&)reader-verify=1(&|$)/.test(globalThis.location?.hash ?? ''),
        pointer: (win) => pointer(v, win),
        typed: (win, kind) => {
            if (shown(v, win)) deps.rest.typed(kind);
        },
        // What the shown page refused the person, said even while it is being replaced.
        report: (win, text) => {
            if (shown(v, win)) deps.message(String(text).slice(0, 512));
        },
        submit: (win, target, action, text, typed, word, release, source) =>
            submit(v, win, target, action, text, typed, word, release, source),
        clipboard: async (win, cut) => {
            if (shown(v, win)) await inTurn(v, () => clipboard(v, cut));
        },
        history: (win, redo) => {
            if (shown(v, win)) deps.history(redo);
        },
        selection: (win, person) => selection(v, win, person),
        ...leaveBridge(v),
        keydown: (win, event) => shown(v, win) && pageKey(v, event),
        problem: (win, invocation, x, y) => {
            if (shown(v, win) && deps.publication.upToDate()) deps.problem(invocation, x, y);
        },
        defer: (win, action, word) => defer(v, win, action, word),
        ...marginBridge(v),
        continuing: (win) => shown(v, win) && state.continuation.open,
        settling: (win) => shown(v, win) && settling(v),
        pending: (win, kind, value) => {
            if (shown(v, win)) pendingInput(v, kind as PendingKind, value, win);
        },
        complete: (win, kind, value, ask) => {
            if (shown(v, win)) awaitPages(v, kind as PendingKind, value, ask);
        },
        viewed: (win, pending) => shown(v, win) && deps.session.pendingInView(pending),
        // The current page can take keys needing its stops now: pending input that waited for it
        // goes on. While a command or render is in flight, the publication it brings resumes it.
        ready: (win) => {
            if (!shown(v, win) || deps.session.busy || !deps.publication.upToDate()) return;
            if (state.continuation.open) void continueVisual(v);
        },
    };
}
