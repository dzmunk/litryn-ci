// Commands pressed on the page (a format, an insert, Undo and Redo, Copy and Cut) take their turn
// among the keys typed there (EDITOR_APP "One keyboard owner"): each runs once the keys before it
// have landed, at the selection the page then shows, and the keys after it wait until the page
// shows what it did.
import { say } from '../messages/say';
import { takeTurn } from './visual_continue';
import type { Turn } from './visual_continuation';
import { type VisualInput, interrupt, keyboardOnPage } from './visual_input_state';
import { beginHere } from './visual_pending';

/** Runs `run` in its turn; null when what is typed before it did not land, so it was not run. A
 * command pressed elsewhere than on the page, or while input is kept for recovery, runs at
 * once. */
export function inTurn<T>(v: VisualInput, run: () => Promise<T>, joins = false): Promise<T | null> {
    const { state } = v,
        { continuation } = state;
    const waits = continuation.open;
    // Pressed in Source after source typed there that still waits: it follows both.
    if (waits && !keyboardOnPage(v) && v.deps.session.following.length)
        return new Promise((resolve, reject) => {
            state.after.push(() => void run().then(resolve, reject));
        });
    if (!waits && !(keyboardOnPage(v) && beginHere(v))) return run();
    return new Promise((resolve, reject) => {
        const turn: Turn = {
            joins,
            run: () => run().then(resolve, reject),
            dropped: () => resolve(null),
        };
        const running = state.running;
        if (running?.joins && joins && !continuation.pending) running.commands.push(turn.run());
        else if (!waits && !running) void takeTurn(v, turn);
        else if (!continuation.appendTurn(turn)) {
            interrupt(v, 'limit');
            if (!continuation.recovery && !continuation.recoveryActions.length)
                v.deps.message(say('input.command-again'));
            turn.dropped();
        }
    });
}
