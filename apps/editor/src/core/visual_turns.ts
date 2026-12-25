// Commands pressed on the page (a format, an insert, Undo and Redo, Copy and Cut) take their turn
// among the keys typed there (EDITOR_APP "One keyboard owner"): each runs once the keys before it
// have landed, at the selection the page then shows, and the keys after it wait until the page
// shows what it did. What is typed in Source after a command, wherever it was pressed, waits for it
// too, and so does a command pressed there (core/session_given.ts).
import { say } from '../messages/say';
import { takeTurn } from './visual_continue';
import type { Turn } from './visual_continuation';
import { type VisualInput, interrupt, keyboardOnPage } from './visual_input_state';
import { leaving } from './visual_leave';
import { beginHere } from './visual_pending';

/** How long a command waits for its turn before the person is told it waits. */
const PATIENCE = 10000;

/** A command waiting for its turn: the person is told should that take long, and no longer once
 * it runs or is dropped. */
function awaiting(v: VisualInput) {
    const timer = setTimeout(() => v.deps.message(say('input.command-waits')), PATIENCE);
    return () => clearTimeout(timer);
}

/** The command's target can outlive focus, as when a dialog returns to the page. */
export interface TurnOptions {
    joins?: boolean;
    onPage?: boolean;
}

/** Runs `run` in its turn; null when what is typed before it did not land, so it was not run. A
 * command follows what was typed only as far as the session, once nothing typed waits to be sent,
 * not waiting for the pages that brings: pressed elsewhere than on the page, or one that `joins`
 * (Undo, Redo), which acts on no selection. On the page the keys typed after it still wait for
 * the page it brings. While input is kept for recovery it runs at once. */
export function inTurn<T>(
    v: VisualInput,
    run: () => Promise<T>,
    { joins = false, onPage = keyboardOnPage(v) }: TurnOptions = {},
): Promise<T | null> {
    // The session itself takes Undo and Redo in order.
    if (joins) return amongKeys(v, run, joins, onPage);
    return v.deps.session.give(() => amongKeys(v, run, joins, onPage), !onPage);
}

function amongKeys<T>(
    v: VisualInput,
    run: () => Promise<T>,
    joins: boolean,
    onPage: boolean,
): Promise<T | null> {
    const { state } = v,
        { continuation } = state;
    const { session } = v.deps;
    const waits = continuation.open && (continuation.pending > 0 || (onPage && !joins));
    // Pressed in Source after source typed there that still waits: it follows both.
    if (!onPage && session.following.length) {
        const waited = awaiting(v);
        return session.followed().then(() => (waited(), run()));
    }
    if (!waits && !(onPage && (continuation.open || beginHere(v)))) return run();
    return new Promise((resolve, reject) => {
        const waited = awaiting(v);
        const turn: Turn = {
            joins,
            run: () => (waited(), run().then(resolve, reject)),
            dropped: () => (waited(), resolve(null)),
        };
        const running = state.running;
        if (running?.joins && joins && !continuation.pending) running.commands.push(turn.run());
        else if (!waits && !running) void takeTurn(v, turn);
        else if (!continuation.appendTurn(turn)) {
            interrupt(v, 'limit');
            if (!continuation.kept) v.deps.message(say('input.command-again'));
            turn.dropped();
        }
    });
}

/** The caret or selection the person works at has come somewhere: what was set on the paragraph it
 * left, with nothing typed there, goes in its turn, ahead of what is typed next. */
export function leave(v: VisualInput) {
    const run = leaving(v);
    if (run) void inTurn(v, run);
}
