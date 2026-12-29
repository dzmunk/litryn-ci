// What the person gives the session to do, an edit on the page, an Undo, a Redo or any other command
// that may change the text, is answered in the order given, and what they do in Source meanwhile
// waits for it (EDITOR_APP "One keyboard owner"): until then the pane shows the text before it, so
// a key goes on from the place it leaves, as it would had it been answered at once.
import { fault } from '../messages/say';
import { pump } from './session_queue';
import type { Given, Session } from './session_state';

/** How something is given: as a `step` of history or any other command, on the `page` or in Source. */
export interface How {
    step?: boolean;
    page?: boolean;
}

/** Notes what is given now. */
function note({ state }: Session, { step = false, page }: How = {}): Given {
    const given: Given = {
        moves: state.sourceMoves,
        step,
        page: page ?? null,
        held: [],
        running: false,
        answered: false,
    };
    state.given.push(given);
    return given;
}

/** What runs now, of all given. */
export const running = ({ state }: Session) => state.given.find(({ running }) => running);

/** Notes a command sent now, whether given now or run for what was given before: an Undo or a Redo
 * (`step`) is the press it runs for, answered with it. */
export function noted(s: Session, step = false): Given {
    const runs = running(s);
    if (step && runs?.step) return runs;
    const given = note(s, { step: step && !runs });
    given.running = true;
    return given;
}

/** `given` is answered, or refused: what was done in Source behind it goes on once all given before
 * it is answered too, then the next of them. */
export function answered(s: Session, given: Given) {
    if (given.answered) return;
    const { state, deps } = s;
    given.answered = true;
    given.running = false;
    while (state.given[0]?.answered)
        for (const goOn of state.given.shift()!.held) {
            const { sourceMoves } = state;
            try {
                goOn();
            } catch (error) {
                fault(error);
            }
            // The caret was moved before what was given since.
            for (const later of state.given) later.moves += state.sourceMoves - sourceMoves;
        }
    for (const next of state.givenWaiters.splice(0)) next();
    // While it ran the selection read was the one of its pane.
    if (given.page !== null && given.page !== deps.input.onPage) deps.input.refreshFormats();
    deps.status();
    void pump(s);
}

/** Runs a command given now, once what was given before it is answered; `turn` starts it when it has
 * its turn among the keys typed on the page. Null when another document has taken the place of the
 * one it was given in. */
export async function give<T>(
    s: Session,
    run: () => Promise<T>,
    turn: (start: () => Promise<T | null>) => Promise<T | null>,
    how?: How,
): Promise<T | null> {
    const { state } = s,
        document = state.current?.document,
        given = note(s, how);
    const start = async () => {
        given.running = true;
        while (state.given[0] !== given)
            await new Promise<void>((resolve) => state.givenWaiters.push(resolve));
        try {
            if (state.current?.document !== document) return null;
            return await run();
        } finally {
            answered(s, given);
        }
    };
    try {
        return await turn(start);
    } finally {
        answered(s, given);
    }
}

/** What the person did in Source goes on (`run`) once the last thing given is answered, ahead of
 * the next; false when nothing given waits for its answer. */
export function behindGiven({ state }: Session, run: () => void) {
    const last = state.given.at(-1);
    last?.held.push(run);
    return !!last;
}

/** What the session offers of these. */
export const givers = (s: Session) => ({
    note: () => note(s),
    answered: (given: Given) => answered(s, given),
    give: <T>(
        run: () => Promise<T>,
        turn: (start: () => Promise<T | null>) => Promise<T | null>,
        how?: How,
    ) => give(s, run, turn, how),
    behindGiven: (run: () => void) => behindGiven(s, run),
});
