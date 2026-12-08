// Typing that waits for the exact next caret goes on once the page shows it: one intention at a
// time, each a visual command at that caret (EDITOR_APP "Typing and Undo").
import type { Snapshot } from '../protocol';
import { type VisualInput, interrupt, preview } from './visual_input_state';

/** A visual command at `target`; typed text or a typed deletion names the typing run it extends
 * (Enter, action 1, is never typed). */
export function visualCommand(
    { deps, state }: VisualInput,
    target: string[],
    action: number,
    text: string,
    typed: boolean,
) {
    return deps.session.command('visual', {
        target,
        action,
        text,
        ...(typed && action !== 1 ? { typing: deps.session.sourceBoundary + 1 } : {}),
    });
}

/** An accepted command moves the continuation to its revision; whether it was accepted. */
export function carried(v: VisualInput, result: Snapshot | null) {
    if (result?.status !== 0) return false;
    v.state.continuation.revision = result.revision;
    if (!result.committed) resumeUnchanged(v);
    return true;
}

/** A successful no-op still owns the same exact caret: the continuation goes on once the page's
 * submit has released its input controller. A replacement publication resumes it through its
 * adoption instead. */
function resumeUnchanged(v: VisualInput) {
    const { deps } = v;
    window.setTimeout(() => {
        void (async () => {
            await deps.session.waitSlot();
            if (v.state.continuation.active && !deps.session.busy && deps.publication.upToDate())
                await continueVisual(v);
        })();
    }, 0);
}

// One dispatch at a time: adoption, a no-op's resumption and a page becoming ready can each
// ask. A request made while one runs is kept and served when it ends (an adoption can come
// before the command that brought it returns), never dropped.
export async function continueVisual(v: VisualInput) {
    const { state } = v;
    if (state.dispatching) {
        state.again = true;
        return;
    }
    state.dispatching = true;
    try {
        do {
            state.again = false;
            await continueOnce(v);
        } while (state.again);
    } finally {
        state.dispatching = false;
    }
}

/** The page's exact collapsed caret at the continuation's revision, or null. */
function freshTarget(v: VisualInput) {
    const { continuation } = v.state,
        { session, publication } = v.deps;
    const p = preview(v);
    const current = session.current;
    if (
        !current ||
        current.document !== continuation.document ||
        current.revision !== continuation.revision ||
        !publication.upToDate() ||
        !p?.selectionState().nativeSelection?.collapsed
    )
        return null;
    return p.commandSelection(p.publication);
}

async function continueOnce(v: VisualInput) {
    const { continuation } = v.state;
    if (!continuation.active || !v.deps.session.current) return;
    const p = preview(v);
    // A page not yet placed (its frames unknown) has no exact caret yet, and a deletion's
    // neighbour may stand in a frame it has not placed: the input waits for the page to be ready
    // (litrynEditorFrame.ready), as the page's own Backspace does.
    if (p?.inputReady?.(p.publication) === false) return;
    let target = freshTarget(v);
    if (!target) return interrupt(v, 'no-caret');
    const intention = continuation.takeCommand();
    if (!intention) {
        continuation.finish();
        p?.focusInput(p.publication);
        return;
    }
    const { text, paste } = intention;
    let action = intention.action;
    if (action === 2 || action === 3) {
        const deletion = p?.deletionSelection(
            p.publication,
            action === 3,
            1 + continuation.countAction(action),
        );
        if (!deletion) return interrupt(v, 'no-deletion');
        continuation.consumeActions(action, deletion.consumed - 1);
        target = deletion.target;
        action = deletion.action;
    }
    // With the host slot free the command is sent in this turn.
    if (v.deps.session.querying) {
        await v.deps.session.waitSlot();
        if (!continuation.active) {
            continuation.recovery = text + continuation.recovery;
            return;
        }
    }
    // Pending keys typed name the typing run (EDITOR_APP "Typing and Undo"); a pending paste
    // names none, so it is an Undo step of its own and closes the run.
    if (!carried(v, await visualCommand(v, target, action, text, !paste))) {
        interrupt(v, 'edit-refused', text);
        p?.focusInput(p.publication);
    }
}
