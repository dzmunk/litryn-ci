// Exclusive access to the session's host for revision-bound reads.
import { refusal } from '../messages/say';
import { pump } from './session_queue';
import { type Session, waitQuery, waitTurn } from './session_state';

/** The host slot passes on: its waiters go on. */
function releaseSlot({ state, deps }: Session) {
    state.querying = false;
    state.queryWaiters.splice(0).forEach((resolve) => resolve());
    deps.status();
}

/** Resolves once no query holds the host slot. */
export async function untilSlot(s: Session) {
    while (s.state.querying) await waitQuery(s);
}

/** Resolves once no request is in flight: a query, or a source edit, render, completion or
 * command. A caller that takes the session checks again in the turn it takes it. */
export async function untilFree(s: Session) {
    while (s.state.querying || s.state.busy) await (s.state.querying ? waitQuery(s) : waitTurn(s));
}

/** The revision a read is of. */
export type ReadAt = { document: string; revision: string };

/** Refuses a read of a revision an edit replaced while the read waited its turn: the host no
 * longer answers for it, so it is never sent. */
export function stillAt({ state: { current } }: Session, at?: ReadAt) {
    if (at && (current?.document !== at.document || current.revision !== at.revision))
        throw refusal('editor.changed-meanwhile');
}

/** Holds the host slot for a read another owner makes (a page's format states, the text it
 * copies), of the revision `at` when it names one; when that settles the slot passes on and the
 * queue resumes. It takes the slot in the same turn as its last check that the slot is free: a
 * caller's own earlier wait leaves a turn in which another read can take it. */
export async function inSlot<T>(s: Session, run: () => Promise<T>, at?: ReadAt): Promise<T> {
    // The slot passes on with the queue resumed in the same turn: a source edit or render it
    // sent holds the host, and the read waits that out as well.
    while (s.state.querying || s.state.busy) await (s.state.querying ? waitQuery(s) : waitTurn(s));
    stillAt(s, at);
    s.state.querying = true;
    s.deps.status();
    try {
        return await run();
    } finally {
        releaseSlot(s);
        void pump(s);
    }
}

/** A query's end: its waiters go on, formats refresh and the queue resumes. */
export function finishQuery(s: Session) {
    const { deps } = s;
    releaseSlot(s);
    // A selection that changed during this query skipped its format refresh. Typed input
    // still in its continuation goes first; its next publication refreshes these.
    if (!deps.input.active) void deps.input.refreshFormats();
    void pump(s);
}
