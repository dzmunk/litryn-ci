// An edit the page submits: it lands at once, or waits among what is typed on the page
// (visual_continuation.ts) where a command given elsewhere, a reading or other work goes first
// (EDITOR_APP "One keyboard owner").
import { say } from '../messages/say';
import type { Given } from './session';
import { carried, continueWhenSettled, visualCommand } from './visual_continue';
import {
    type VisualInput,
    interrupt,
    keyboardOnPage,
    notTaken,
    preview,
    settling,
    shown,
} from './visual_input_state';
import { behind, behindCommands } from './visual_turns';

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
export async function submit(
    v: VisualInput,
    win: Window,
    target: string[],
    action: number,
    text: string,
    typed = false,
    word = false,
    release?: () => void,
    source = '',
) {
    const { deps } = v;
    if (!shown(v, win) || !currentTarget(v, target)) {
        if (shown(v, win)) deps.message(say('input.retype'));
        return { committed: false };
    }
    // A word being composed is written as the person leaves the page for a field of the shell.
    if (keyboardOnPage(v)) deps.takePage();
    const edit = { target, action, text, typed, word, source };
    if (behindCommands(v)) return hold(v, edit);
    // What is done in Source from here on waits for it, also while it waits for the host slot.
    const given = deps.session.note();
    try {
        return await land(v, win, edit, given, release);
    } finally {
        deps.session.answered(given);
    }
}

/** An edit as the page gives it. */
interface PageEdit {
    readonly target: string[];
    readonly action: number;
    readonly text: string;
    readonly typed: boolean;
    readonly word: boolean;
    readonly source: string;
}

/** The edit waits, ahead of what is typed after it, at the caret or range the page then shows. */
function hold({ state }: VisualInput, { text, action, word, typed, source }: PageEdit) {
    state.continuation.hold({ text, action, word, paste: !typed && !action, source });
    return { committed: false, continuing: true };
}

/** Sends the edit, given as `given`, once the host slot is free. */
async function land(
    v: VisualInput,
    win: Window,
    edit: PageEdit,
    given: Given,
    release?: () => void,
) {
    const { state, deps } = v,
        { target, action, text, typed, source } = edit;
    const current = deps.session.current!;
    const started = state.continuation.begin(current.document, current.revision);
    // Keys pressed while the edit lands reach the continuation through the bridge (`pending`)
    // when this edit began one; else (input retained for recovery) they are refused visibly.
    // With the host slot free the command is sent first, in this same turn: the status and every
    // panel refresh come after the request has left.
    if (deps.session.querying) {
        state.continuation.submitted = { text, action };
        await deps.session.waitSlot();
        state.continuation.submitted = null;
    }
    if (!shown(v, win) || !deps.publication.upToDate()) {
        // Other work on the text shown took the session as the reading ended (a file kept for
        // recovery, pages completed): the edit waits for it, as a key typed during it does.
        if (started && shown(v, win) && settling(v)) {
            state.continuation.moved =
                preview(v)?.selectionState().nativeSelection?.collapsed === false;
            const holds = hold(v, edit);
            for (const run of given.held.splice(0)) behind(v, run);
            void continueWhenSettled(v);
            return holds;
        }
        if (started) interrupt(v, 'selection-changed', text);
        // Text is kept for recovery; a key is asked for again.
        if (!started || !text) deps.message(say('input.retype'));
        return { committed: false };
    }
    const result = await visualCommand(v, target, action, text, typed, undefined, source, given);
    // A selection returned by this key belongs to the same page. Release the completed
    // request before asking it to show the selection, ahead of any waiting key.
    if (started && result?.status === 0 && !result.committed && result.reveal) release?.();
    if (started && !carried(v, result)) notTaken(v, 'edit-refused', text, current.document);
    // Text is kept by earlier ones already: what the lost session did not take joins it.
    else if (!started && !result && deps.session.disconnected) state.continuation.recovery += text;
    return { committed: !!result?.committed, continuing: state.continuation.open };
}

/** A Backspace or Delete the current page cannot take before its frames are placed: the
 * continuation holds it, as it holds keys pressed while an edit lands, and applies it at the
 * page's exact caret once the page is ready. */
export function defer(v: VisualInput, win: Window, action: number, word = false) {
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
    behindCommands(v);
    if (
        !(continuation.open || continuation.begin(current.document, current.revision)) ||
        !continuation.appendAction(action, word)
    ) {
        interrupt(v, 'limit');
        // Typing it kept says so itself (interrupt).
        if (!continuation.kept) deps.message(say('input.retype'));
    }
}
