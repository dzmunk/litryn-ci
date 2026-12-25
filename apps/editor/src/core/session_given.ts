// What the person gives the session to do, an Undo, a Redo or a command at the caret, is answered in
// the order given, and what they do in Source meanwhile waits for it (EDITOR_APP "One keyboard
// owner"): until then the pane shows the text before it, so a key goes on from the place it
// leaves, as it would had it been answered at once.
import { pump } from './session_queue';
import type { Given, Session } from './session_state';

/** Notes what is given now: a `step` of history, or else a command. */
export function note({ state }: Session, step: boolean): Given {
    const given = { moves: state.sourceMoves, step, typed: [], answered: false };
    state.given.push(given);
    return given;
}

/** `given` is answered, or refused: what was done in Source behind it goes on once all given before
 * it is answered too, then the next of them. */
export function answered(s: Session, given: Given) {
    const { state, deps } = s;
    given.answered = true;
    while (state.given[0]?.answered) for (const run of state.given.shift()!.typed) run();
    for (const next of state.givenWaiters.splice(0)) next();
    deps.status();
    void pump(s);
}

/** Runs a command at the caret, `inOrder` only once what was given before it is answered. */
export async function give<T>(s: Session, run: () => Promise<T>, inOrder: boolean) {
    const { state } = s,
        given = note(s, false);
    try {
        while (inOrder && state.given[0] !== given)
            await new Promise<void>((resolve) => state.givenWaiters.push(resolve));
        return await run();
    } finally {
        answered(s, given);
    }
}

/** Runs `run`, what the person did in Source, once the last thing given is answered, ahead of the
 * next; false when nothing given waits for its answer. */
export function behindGiven({ state }: Session, run: () => void) {
    const last = state.given.at(-1);
    last?.typed.push(run);
    return !!last;
}

/** What the session offers of these. */
export const givers = (s: Session) => ({
    give: <T>(run: () => Promise<T>, inOrder: boolean) => give(s, run, inOrder),
    behindGiven: (run: () => void) => behindGiven(s, run),
});
