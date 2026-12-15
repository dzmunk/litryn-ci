// Commands pressed on the page (a format, an insert, Undo and Redo, Copy and Cut) take their turn
// among the keys typed there (EDITOR_APP "One keyboard owner"): each runs once the keys before it
// have landed, at the selection the page then shows, and the keys after it wait until the page
// shows what it did.
import { say } from '../messages/say';
import { takeTurn } from './visual_continue';
import type { Turn } from './visual_continuation';
import { type VisualInput, interrupt } from './visual_input_state';
import { beginHere } from './visual_pending';

/** Whether the keyboard is on the page. */
const keyboardOnPage = ({ deps }: VisualInput) => document.activeElement === deps.publication.frame;

/** Runs `run` in its turn; null when what is typed before it did not land, so it was not run. A
 * command pressed elsewhere than on the page, or while input is kept for recovery, runs at
 * once. */
export function inTurn<T>(v: VisualInput, run: () => Promise<T>, joins = false): Promise<T | null> {
    const { state } = v,
        { continuation } = state;
    const waits = continuation.open;
    const ae = document.activeElement;
    ((globalThis as any).__trail ??= []).push(['inTurn', performance.now() | 0, waits, keyboardOnPage(v), ae?.tagName, ae?.id, continuation.pending, v.deps.session.busy]);
    if (!waits && !(keyboardOnPage(v) && beginHere(v))) return (((globalThis as any).__trail ??= []).push(['runs-at-once']), run());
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
            if (!continuation.kept) v.deps.message(say('input.command-again'));
            turn.dropped();
        }
    });
}
