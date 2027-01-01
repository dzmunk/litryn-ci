// Commands pressed on the page (a format, an insert, Undo and Redo, Copy and Cut) take their turn
// among the keys typed there (EDITOR_APP "One keyboard owner"): each runs once the keys before it
// have landed, at the selection the page then shows, and the keys after it wait until the page
// shows what it did. What is done in Source, and a command pressed there, takes its turn too, after
// all that was given before it (core/session_given.ts).
import { say } from '../messages/say';
import { takeTurn } from './visual_continue';
import type { Turn } from './visual_continuation';
import { type VisualInput, beginHere, interrupt, keyboardOnPage } from './visual_input_state';
import { leaving } from './visual_leave';

/** How long a command waits for its turn before the person is told it waits. */
const PATIENCE = 10000;

/** A command waiting for its turn: the person is told should that take long, and no longer once
 * it runs or is dropped. */
function awaiting(v: VisualInput) {
    const timer = setTimeout(() => v.deps.message(say('input.command-waits')), PATIENCE);
    return () => clearTimeout(timer);
}

/** `onPage`: whether the command acts on the page, where the keyboard and the pane in use do not say:
 * its target can outlive focus, as when a dialog returns to the page. */
export interface TurnOptions {
    joins?: boolean;
    onPage?: boolean;
}

/** Runs `run` in its turn; null when what is typed before it did not land, so it was not run. A
 * command follows what was typed only as far as the session, once nothing typed waits to be sent,
 * not waiting for the pages that brings: pressed elsewhere than on the page, or one that `joins`
 * (Undo, Redo), which acts on no selection. The keys typed on the page after it still wait for
 * the page it brings. While input is kept for recovery it runs at once. It acts in the pane it was
 * given in, wherever the person goes meanwhile (`actsOnPage`). */
export function inTurn<T>(
    v: VisualInput,
    run: () => Promise<T>,
    { joins = false, onPage }: TurnOptions = {},
): Promise<T | null> {
    const keys = onPage ?? keyboardOnPage(v);
    return v.deps.session.give(run, (start) => amongKeys(v, start, joins, keys), {
        step: joins,
        page: onPage ?? v.deps.onPage(),
    });
}

/** A turn that only waits for all given before it: what is done after it goes on then. */
const pass = (v: VisualInput, onPage: boolean) =>
    void v.deps.session.give(
        async () => {},
        (start) => amongKeys(v, start, false, onPage, true),
    );

/** What the person did in Source goes on (`run`) once all they gave before it is answered: behind
 * what is typed on the page it has a turn, ahead of what is typed there after it. False when
 * nothing waits. */
export function behind(v: VisualInput, run: () => void) {
    const { continuation, running } = v.state;
    if (continuation.open && (continuation.pending ? !continuation.endsInTurn : !running))
        pass(v, false);
    return v.deps.session.behindGiven(run);
}

/** What is typed on the page behind a command given elsewhere waits until that is answered;
 * whether it does. */
export function behindCommands(v: VisualInput) {
    if (v.state.continuation.open || !v.deps.session.giving) return false;
    pass(v, true);
    return v.state.continuation.open;
}

function amongKeys<T>(
    v: VisualInput,
    run: () => Promise<T>,
    joins: boolean,
    onPage: boolean,
    quiet = false,
): Promise<T | null> {
    const { state } = v,
        { continuation } = state;
    const waits = continuation.open && (continuation.pending > 0 || (onPage && !joins));
    if (!continuation.open && !(onPage && beginHere(v))) return run();
    return new Promise((resolve, reject) => {
        const waited = quiet ? () => {} : awaiting(v);
        const turn: Turn = {
            joins,
            quiet,
            run: () => (waited(), run().then(resolve, reject)),
            dropped: () => (waited(), resolve(null)),
        };
        if (!waits) {
            // With one running, what is typed after them waits for both.
            if (state.running) state.running.commands.push(turn.run());
            else void takeTurn(v, turn);
        } else if (!continuation.appendTurn(turn)) {
            interrupt(v, 'limit');
            if (!continuation.kept && !quiet) v.deps.message(say('input.command-again'));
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
