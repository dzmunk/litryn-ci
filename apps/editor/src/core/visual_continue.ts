// Typing that waits for the exact next caret goes on once the page shows it: one intention at a
// time, each a visual command at that caret (EDITOR_APP "Typing and Undo").
import { chooseBlock, dropBlock, takeBlock } from './visual_block';
import type { Following } from './visual_actions';
import type { Snapshot } from '../protocol';
import { say, shown } from '../messages/say';
import type { CaretMove, Intention, Turn } from './visual_continuation';
import { formatsAt, onlyBreaks } from './caret_formats';
import { pastedPlain } from './copied_source';
import {
    type VisualInput,
    interrupt,
    keyboardOnPage,
    notTaken,
    preview,
    settling,
} from './visual_input_state';
import type { Given } from './session';
import { onePage } from './session_completion';
import { leaving } from './visual_leave';
import {
    type PagePress,
    awaitsCanvas,
    followPresses,
    pressLost,
    takeText,
} from './visual_text_press';

/** A visual command at `target`; typed text or a typed deletion names the typing run it extends
 * (Enter, action 1, is never typed). Text typed, composed or pasted takes the formats chosen at its
 * caret, but for line ends alone, which leave them to what is typed after. */
export function visualCommand(
    v: VisualInput,
    target: string[],
    action: number,
    text: string,
    typed: boolean,
    following?: Following,
    source = '',
    given?: Given,
) {
    const { deps, state } = v;
    if (state.block) {
        if ((action === 2 || action === 3) && !text) return takeBlock(v);
        dropBlock(v);
    }
    const chosen = formatsAt(v, target);
    // What was chosen at another caret has gone.
    if (!chosen.length) state.caretFormats = null;
    const formats = !action && text && (source || !onlyBreaks(text)) ? chosen : [];
    // Backspace or Delete over the selection the last key made beside a call standing apart.
    const { apart } = state;
    const taking =
        apart &&
        action !== 1 &&
        !text &&
        target.length === apart.length &&
        target.every((part, i) => part === apart[i]);
    state.apart = null;
    const { document } = deps.session.current ?? {};
    const sent = {
        target,
        action,
        text,
        ...(formats.length ? { formats } : {}),
        ...(taking ? { taking } : {}),
        ...(following && !formats.length && !taking ? { following } : {}),
        ...(typed && action !== 1 ? { typing: state.typing } : {}),
        ...(source ? { source } : {}),
    };
    const answer = deps.session.command('visual', sent, given);
    if (source)
        void answer.then(async (result) => {
            if (result?.status !== 0 || !result.paste) return;
            const why = await pastedPlain(result.paste, text);
            if (deps.session.current?.document === document)
                deps.message(why, text ? 'confirmation' : 'refusal');
        });
    return answer;
}

/** An accepted command moves the continuation to its revision; whether it was accepted. */
export function carried(v: VisualInput, result: Snapshot | null) {
    if (result?.status !== 0) return false;
    v.state.continuation.revision = result.revision;
    if (!result.committed) {
        if (result.reveal) showLeft(v, result.reveal);
        else if (result.postSelection && v.state.continuation.open) {
            const publication = v.deps.session.current?.artifact?.publication;
            if (publication)
                v.state.block = {
                    ...result.postSelection,
                    document: v.state.continuation.document,
                    revision: result.revision,
                    publication,
                };
        }
        resumeUnchanged(v);
    }
    return true;
}

/** What an edit that changed nothing leaves on the page: the selection over a call standing apart
 * which Backspace or Delete beside it chose instead of taking it (EDITING "The general edit"), for
 * a key after it to take, or the caret after text a selection already showed. */
function showLeft(v: VisualInput, reveal: string[]) {
    const p = preview(v);
    if (!p || p.identity.publication !== reveal[4]) return;
    const [story, anchor, focus] = reveal.slice(7) as [string, string, string];
    // The continuation's own move, as a carried caret key's is.
    v.state.moving = true;
    try {
        if (!p.revealSelection(p.publication, story, anchor, focus)) return;
    } finally {
        v.state.moving = false;
    }
    v.state.continuation.moved = true;
    if (anchor !== focus) v.state.apart = reveal;
}

/** A successful no-op still owns the same exact caret: the continuation goes on once the page's
 * submit has released its input controller. A replacement publication resumes it through its
 * adoption instead. */
function resumeUnchanged(v: VisualInput) {
    const { deps } = v;
    window.setTimeout(() => {
        void (async () => {
            await deps.session.waitSlot();
            if (v.state.continuation.open && !deps.session.busy && deps.publication.upToDate())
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

/** The page's exact caret at the continuation's revision, or null; a range only as carried
 * caret keys made it. */
function freshTarget(v: VisualInput) {
    const { continuation } = v.state,
        { session, publication } = v.deps;
    const p = preview(v);
    const current = session.current;
    const selection = p?.selectionState().nativeSelection;
    if (
        !current ||
        current.document !== continuation.document ||
        current.revision !== continuation.revision ||
        !publication.upToDate() ||
        !selection ||
        !(selection.collapsed || continuation.moved)
    )
        return null;
    return p.commandSelection(p.publication);
}

/** Holds `intention`, which reaches a page still pending, before everything typed after it until
 * the pages it names are exact (PUBLISHING "Pending pages"), then goes on: its caret or deletion is
 * found on exact pages only. What ends the continuation meanwhile (a press, a move) drops it. */
export async function afterCompletion(v: VisualInput, intention: Intention) {
    const { state, deps } = v;
    const { continuation } = state;
    if (!continuation.hold(intention)) return;
    state.completing = true;
    // The pages it reaches are asked for alone, once: one still waiting for them after they came
    // is not made, the input after it kept as an interruption keeps it. Another that reaches the
    // same pages asks again: far from the view they may be pending once more.
    const ask = intention.move?.ask ?? intention.ask;
    const current = deps.session.current;
    const asked = ask === undefined ? null : `${current?.document}:${current?.revision}:${ask}`;
    if (asked === null || (continuation.waited && state.askedPage === asked)) {
        state.completing = false;
        interrupt(v, 'pages-pending');
        if (intention.move) deps.message(say('editor.still-updating'));
        return;
    }
    state.askedPage = asked;
    try {
        await deps.session.askPage(ask!);
    } catch (error) {
        interrupt(v, 'pages-pending');
        deps.message(shown(error));
        return;
    } finally {
        state.completing = false;
    }
    await continueVisual(v);
}

/** Goes on with a continuation begun while the session answered other work, once that work and
 * the page it brought have ended: nothing else resumes it when no new page came. */
export async function continueWhenSettled(v: VisualInput) {
    const { continuation } = v.state;
    try {
        await v.deps.session.settled();
    } catch {
        // Why the session cannot go on is said where it stopped; the input is kept.
        interrupt(v, 'unsettled');
        return;
    }
    if (continuation.open) await continueVisual(v);
}

/** A carried caret key or press moves the page's caret, as it would have had the page taken it;
 * the continuation goes on with what follows it. A press on text that has gone, or given up, is
 * said, and what is typed after it is written nowhere else (`pressLost`). */
function carryMove(v: VisualInput, move: CaretMove) {
    const p = preview(v),
        press = move.press as PagePress | undefined;
    v.state.moving = true;
    let moved;
    try {
        moved = !press?.ended && !!p?.moveCaret?.(p.publication, move);
        if (!moved && (!press || pressLost(v, move))) return interrupt(v, 'no-caret');
    } finally {
        v.state.moving = false;
    }
    // It waits for a page still pending, and what follows it with it.
    if (v.state.completing) return;
    if (moved) takeText(v, move);
    // A press gives what follows it a caret on the page shown, whatever its text was changed by.
    const { current } = v.deps.session;
    if (moved && press && current?.document === v.state.continuation.document)
        v.state.continuation.revision = current.revision;
    // What was set on the paragraph it left goes before what follows it.
    const run = leaving(v);
    if (run) return void takeTurn(v, { joins: false, run, dropped() {} });
    // With nothing typed after it, the press was all there was to carry: the continuation ends
    // with it, so a panel takes a press at once (EDITOR_APP "A press that meets pending work").
    // One on no text took the caret away; one on text leaves its caret or range to the page.
    if (!v.state.continuation.pending) {
        v.state.continuation.finish();
        if (p?.selectionState().nativeSelection && keyboardOnPage(v)) p.focusInput(p.publication);
        return;
    }
    v.state.continuation.moved = true;
    v.state.again = true;
}

/** Runs the turn, with those queued straight after it that join it, then goes on with what
 * follows at the revision and the selection they left. */
export async function takeTurn(v: VisualInput, turn: Turn) {
    const { state, deps } = v,
        { continuation } = state;
    const running = { joins: turn.joins, commands: [] as Promise<void>[] };
    state.running = running;
    // Set before it runs: the command looks at once whether typed input still waits.
    continuation.commanding = true;
    running.commands.push(turn.run());
    while (turn.joins) {
        const next = continuation.takeJoining();
        if (!next) break;
        running.commands.push(next.run());
    }
    let shows = true;
    while (running.commands.length) {
        await running.commands.shift();
        if (running.commands.length) continue;
        shows = await deps.session.settled().then(
            () => true,
            () => false,
        );
    }
    state.running = null;
    continuation.commanding = false;
    if (!continuation.open) return;
    const { current } = deps.session;
    if (!shows || !current) return interrupt(v, 'unsettled');
    if (!continuation.pending) return continuation.finish();
    continuation.document = current.document;
    continuation.revision = current.revision;
    continuation.moved = preview(v)?.selectionState().nativeSelection?.collapsed === false;
    state.anywhere = true;
    await continueVisual(v);
}

/** Whether the continuation goes on later, or not at all: it ended, or a command having its turn
 * or the pages being completed go on with what follows when they end. */
const stopped = ({ state }: VisualInput) =>
    !state.continuation.open || state.continuation.commanding || state.completing;

async function continueOnce(v: VisualInput) {
    const { continuation } = v.state;
    if (stopped(v) || !v.deps.session.current) return;
    // What is typed is taken only once the session is free to land it: a reading ends first, and
    // other work on the text shown that took the session then.
    if (v.deps.session.querying) {
        await v.deps.session.waitSlot();
        if (stopped(v)) return;
    }
    if (settling(v)) return void continueWhenSettled(v);
    if (v.state.block && !v.state.block.selected) return chooseBlock(v);
    // A command finds its own selection; it is not awaited, for it may wait for the installation
    // that asked for this.
    const pressing = continuation.pressNext && v.deps.publication.upToDate();
    if (freshTarget(v) || pressing) followPresses(v);
    const turn = continuation.takeTurn();
    if (turn) return void takeTurn(v, turn);
    const p = preview(v);
    // A page not yet placed (its frames unknown) has no exact caret yet, and a deletion's
    // neighbour may stand in a frame it has not placed: the input waits for the page to be ready
    // (litrynEditorFrame.ready), as the page's own Backspace does.
    if (p?.inputReady?.(p.publication) === false) return;
    if (pressing && awaitsCanvas(v)) return;
    if (pressing) return carryMove(v, continuation.takeCommand()!.move!);
    const target = freshTarget(v);
    if (!target) return interrupt(v, 'no-caret');
    const intention = continuation.takeCommand();
    if (!intention) {
        continuation.finish();
        if (keyboardOnPage(v)) p?.focusInput(p.publication);
        return;
    }
    if (intention.move) {
        dropBlock(v);
        return carryMove(v, intention.move);
    }
    return carryEdit(v, intention, target);
}

/** Apply a waiting key to the selection at its turn, once its page is exact. */
async function carryEdit(v: VisualInput, intention: Intention, target: string[]) {
    const { continuation } = v.state;
    const p = preview(v);
    const { text, paste, word = false, source } = intention;
    let action = intention.action;
    // Text typed over a range the caret keys made replaces it; Backspace or Delete deletes it.
    const range = !p?.selectionState().nativeSelection?.collapsed;
    const caret = !range && !word && !v.state.block && !v.state.apart && target[8] === target[9];
    const offered = caret ? continuation.offer(intention) : null;
    let edges = 0;
    continuation.moved = false;
    if (range && (action === 2 || action === 3)) action = 0;
    else if (!v.state.block && (action === 2 || action === 3)) {
        const waits = p?.deletionWaits?.(p.publication, action === 3, word) ?? null;
        if (waits !== null) return void afterCompletion(v, { ...intention, ask: onePage(waits) });
        const deletion = p?.deletionSelection(
            p.publication,
            action === 3,
            1 + (offered?.following.count ?? 0),
            word,
        );
        if (!deletion) return interrupt(v, 'no-deletion');
        // This is a proposed range. Its extra presses stay queued until
        // the worker confirms the edit, just like those it proves itself.
        edges = deletion.consumed - 1;
        target = deletion.target;
        action = deletion.action;
    }
    // Pending keys typed name the typing run (EDITOR_APP "Typing and Undo"); a pending paste
    // names none, so it is an Undo step of its own and closes the run.
    const { document } = continuation;
    // A selection already includes its edges. At a caret the worker can
    // prove a longer prefix for Enter, Backspace or text.
    const following =
        !edges && action !== 3 && target[8] === target[9] ? offered?.following : undefined;
    const result = await visualCommand(v, target, action, text, !paste, following, source);
    const taken = edges || result?.repeated;
    if (result?.committed && taken) offered?.accept(taken);
    if (!carried(v, result)) {
        notTaken(v, 'edit-refused', text, document);
        if (keyboardOnPage(v)) p?.focusInput(p.publication);
    }
}
