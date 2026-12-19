// The source queue and its one pump: typed source intentions go to the worker one at a time, in
// order, each acknowledged before the next; a render runs only when no source waits
// (EDITOR_APP "Source queue").
import { ChangeSet, Text } from '@codemirror/state';
import { fault, refusal, say, shown } from '../messages/say';
import type { Exchange } from '../transport';
import { adopt } from './session_adopt';
import type { Places } from './source_queue';
import {
    type Session,
    disconnect,
    releaseWaits,
    renderAsked,
    sectioned,
    waitQuery,
    waitTurn,
} from './session_state';

// Unacknowledged source intentions the editor holds before it stops taking more.
const PENDING_LIMIT = 256;

export function queueSource(
    s: Session,
    changes: ChangeSet,
    group = '',
    typing = 0,
    places?: Places,
) {
    const { state, deps } = s;
    // What was typed on the page before it lands first (core/source_following.ts).
    const follows = deps.input.active,
        queue = follows ? state.following : state.pending;
    let { items, bytes } = deps.source.changes(changes);
    if (!items.length) return;
    // Past the limit nothing more is sent, but every edit is still kept, for Save.
    const full = state.pending.length + state.following.length >= PENDING_LIMIT;
    if (full && !state.disconnected) disconnect(s, say('session.lost-text-kept'));
    let queuedAt = performance.now();
    const last = queue.at(-1);
    if (last && last !== state.inFlightSource && (full || (group && last.group === group))) {
        queuedAt = last.queuedAt;
        changes = last.set.compose(changes);
        places = last.places && places && { before: last.places.before, after: places.after };
        queue.pop();
        state.pendingBytes -= last.bytes;
        ({ items, bytes } = deps.source.changes(changes));
    }
    queue.push({ queuedAt, changes: items, set: changes, bytes, group, typing, places });
    state.pendingBytes += bytes;
    if (follows) return deps.status();
    deps.publication.retire();
    deps.status();
    void pump(s);
}

export function scheduleRender({ state }: Session, immediate = false) {
    // An untrusted document renders too, each Lua call a needs-trust stand-in (LANGUAGE §9);
    // proof and export stay refused until it is trusted.
    if (state.current) state.renderSchedule.request(immediate);
}

/** The oldest queued intention, sent and acknowledged; any doubt keeps the draft. */
async function sendSource(s: Session) {
    const { state, deps } = s;
    state.busy = true;
    deps.status();
    const item = state.pending[0],
        base = state.current!;
    state.inFlightSource = item;
    deps.stageTiming.sourceQueueWaitMs = performance.now() - item.queuedAt;
    // The render this acknowledgement makes eligible at once rides in its exchange: no other
    // intention waits and the schedule would not coalesce it.
    const renderAhead =
        state.pending.length === 1 &&
        !state.historyWaiting &&
        !state.trustWaiting &&
        state.renderSchedule.isolated();
    try {
        const expected = item.set.apply(Text.of(base.projection.split('\n'))).toString();
        const body = {
            document: base.document,
            sequence: String(BigInt(base.highWater) + 1n),
            revision: base.revision,
            kind: 'source',
            changes: item.changes,
            ...(item.typing ? { typing: item.typing } : {}),
            ...(item.places ? { places: item.places } : {}),
        };
        const exchange = renderAhead ? await deps.exchange({ ...body, ...renderAsked(s) }) : null;
        const next = exchange ? exchange.reply : await deps.post('command', body);
        if (next.status || next.document !== base.document || next.projection !== expected)
            throw Error('The session answered with other source than the edit sent.');
        state.pending.shift();
        state.pendingBytes -= item.bytes;
        adopt(s, next, false, true);
        scheduleRender(s);
        state.inFlightSource = null;
        if (exchange) await adoptCarried(s, exchange);
    } catch (error) {
        // Whether the edit was taken is unknown: nothing more is sent, the text is kept.
        fault(error);
        state.disconnected = true;
        deps.message(say('session.lost-text-kept'));
    } finally {
        state.inFlightSource = null;
        state.busy = false;
        state.busyYields = false;
        deps.status();
        void pump(s);
    }
}

/** The render a command's exchange carried, adopted as a render request's reply would be: the
 * render its reply made eligible is then done. Without one (a host rendering only on request),
 * that render is still owed and the pump sends it. */
export async function adoptCarried(s: Session, exchange: Exchange) {
    const { state, deps } = s;
    // Undo and Redo wait out a render, as they wait out a render request.
    state.busyYields = true;
    try {
        const next = await exchange.rendered;
        if (!next || state.disconnected) return;
        state.wantedRender = false;
        state.renderSchedule.consume();
        deps.publication.carry(next, exchange.update);
        adopt(s, next);
        if (state.current!.preview !== 'current') deps.input.interrupt('render-failed');
    } catch (error) {
        deps.message(shown(error));
    }
}

/** The render the schedule made eligible, of the current revision. */
async function sendRender(s: Session) {
    const { state, deps } = s;
    const current = state.current!;
    state.busy = true;
    state.busyYields = true;
    state.wantedRender = false;
    state.renderSchedule.consume();
    deps.status();
    try {
        const next = await deps.post('render', {
            document: current.document,
            revision: current.revision,
            sections: sectioned(s),
        });
        adopt(s, next);
        if (state.current!.preview !== 'current') deps.input.interrupt('render-failed');
    } catch (error) {
        deps.message(shown(error));
    } finally {
        state.busy = false;
        state.busyYields = false;
        deps.status();
        void pump(s);
    }
}

/** Sends the next queued work; with none to send, the waits for the session go on. Every end of
 * work and of a composition runs it. */
export async function pump(s: Session) {
    const { state, deps } = s;
    awaitQuiet(s);
    if (state.disconnected) return releaseWaits(s);
    if (state.busy || state.querying || deps.source.composing || !state.current) return;
    if (state.pending.length) await sendSource(s);
    else if (state.wantedRender && !state.historyWaiting && !state.trustWaiting)
        await sendRender(s);
    else releaseWaits(s);
}

// Pages left pending (PUBLISHING "Pending pages") are completed once the session has been quiet
// this long, in batches that double the exact pages, the last one whole: a batch runs between
// requests, so input waits at most for the one in flight. A page the view holds is asked for as
// soon as nothing waits on the session: the person sees it and may press it. How often it looks again while the
// publication it answers installs, and how many times.
export const QUIET = 250;
const LOOK = 25;
const LOOKS = 400;

/** Restarts the wait for quiet: every turn of the pump is activity. */
function awaitQuiet(s: Session) {
    const { completion } = s.state;
    clearTimeout(completion.timer);
    completion.looks = LOOKS;
    completion.timer = window.setTimeout(
        () => void completeBatch(s),
        completion.inView ? 0 : QUIET,
    );
}

/** The shown page told whether its view holds a page left pending: one that does is asked for
 * now, unless something waits on the session, whose next turn asks for it. */
export function pendingInView(s: Session, pending: boolean) {
    const { completion } = s.state;
    completion.inView = pending;
    if (pending && quiet(s)) awaitQuiet(s);
}

/** Whether nothing waits on the session: no input, request, render or query. */
function quiet({ state, deps }: Session) {
    return (
        !state.busy &&
        !state.querying &&
        !state.disconnected &&
        !deps.source.composing &&
        !!state.current &&
        !state.pending.length &&
        !state.wantedRender &&
        !state.renderSchedule.pending &&
        !state.historyWaiting &&
        !state.trustWaiting &&
        !deps.input.active &&
        !deps.input.holding
    );
}

/** Asks for the next batch of the shown publication's pending pages, while all is quiet. */
async function completeBatch(s: Session) {
    const { state, deps } = s;
    state.completion.timer = 0;
    const pending = deps.publication.pendingPages();
    const held = !!window.litrynCompletionHeld || state.completion.held();
    if (held || !quiet(s)) {
        // Not every end of activity turns the pump (typing on the page that waits for its caret
        // ends without a request), so while pages are pending it looks again later.
        if (held || (pending && state.current && !state.disconnected))
            state.completion.timer = window.setTimeout(() => void completeBatch(s), QUIET);
        return;
    }
    if (pending && state.completion.failed === state.current!.artifact?.publication) return;
    if (!pending) {
        // The publication may still be installing: look again, for a while.
        if (!deps.publication.upToDate() && state.completion.looks-- > 0)
            state.completion.timer = window.setTimeout(() => void completeBatch(s), LOOK);
        return;
    }
    const twice = Math.max(1, pending.exact) * 2;
    await sendCompletion(s, twice >= pending.pages ? 0 : twice);
}

/** One completing publication of the current revision, exact through `stop` pages (0: every
 * page), or exact on the asked page `ask` besides the viewport's, adopted as a render's. */
async function sendCompletion(s: Session, stop: number, ask?: number) {
    const { state, deps } = s;
    const current = state.current!;
    state.busy = true;
    state.busyYields = true;
    deps.status();
    const before = current.artifact?.publication ?? null;
    try {
        const completed = await deps.post('render', {
            document: current.document,
            revision: current.revision,
            sections: true,
            ...(ask === undefined ? { complete: stop } : { ask: [ask, ask + 1] }),
        });
        // A gesture begun while it was asked keeps the publication it started on: a new one
        // would end it. Input waits behind it as behind the request.
        while (state.completion.gesture())
            await new Promise<void>((resolve) => setTimeout(resolve, LOOK));
        adopt(s, completed);
    } catch (error) {
        deps.message(shown(error));
    } finally {
        // A completion that left the shown publication as it was is not asked for again.
        if (ask === undefined)
            state.completion.failed =
                state.current?.artifact?.publication === before ? before : null;
        state.busy = false;
        state.busyYields = false;
        deps.status();
        void pump(s);
    }
}

/** Resolves once the session is idle (no source, render, command or query in flight or queued)
 * with no publication on its way to the frame: awaited on the session's own transitions and the
 * installation's end, never looked for again later. Refuses as sourceBarrier does. */
export async function settled(s: Session) {
    const { state, deps } = s;
    for (;;) {
        await sourceBarrier(s);
        // Work that started as the wait ended is waited out in turn.
        if (state.busy || state.querying) continue;
        if (!deps.publication.installation && !deps.publication.preparedFrame) return;
        await deps.publication.installed();
    }
}

/** Completes the shown publication's pending pages at once, for what reads every page (export,
 * print, save, Find, a page it goes to): waits for the session to settle, then asks for every
 * page, and resolves once that publication is shown with the session idle (`settled`), so an
 * action that awaits it never finds its own completion still installing. Refuses when the page
 * cannot show the current revision. With `page`, asks for that page alone (EDITOR_APP "Exact
 * source reveal"), as a reveal refused for a place on a pending page does. */
export async function completePages(s: Session, page?: number) {
    const { state, deps } = s;
    let completed: string | null = null;
    for (;;) {
        await settled(s);
        if (state.disconnected) throw refusal('session.lost-text-kept');
        if (!state.current) throw refusal('editor.no-document');
        if (deps.publication.upToDate()) {
            if (!deps.publication.pendingPages()) return;
            // Every page of the publication it asked for is exact: one still pending is not
            // asked for again.
            const shown = state.current.artifact?.publication ?? null;
            if (shown === completed) throw refusal('editor.still-updating');
            await sendCompletion(s, 0, page);
            if (page !== undefined) return settled(s);
            if (state.completion.failed) throw refusal('editor.still-updating');
            completed = state.current?.artifact?.publication ?? null;
            continue;
        }
        // The render the revision is owed is sent now, not after the schedule's coalescing; its
        // end is the next transition waited for.
        if (state.wantedRender || state.renderSchedule.pending) scheduleRender(s, true);
        if (!state.busy)
            throw refusal(
                state.current.preview !== 'current'
                    ? 'editor.not-current'
                    : 'editor.still-updating',
            );
    }
}

/** Waits until every queued intention is acknowledged; refuses while that cannot happen. */
export async function sourceBarrier({ state, deps }: Session) {
    if (state.disconnected) throw refusal('session.lost-text-kept');
    if (deps.source.composing) throw refusal('editor.composing');
    if (state.busy || state.querying || state.pending.length)
        await new Promise<void>((resolve) => state.barrierWaiters.push(resolve));
    if (state.disconnected || deps.source.composing || state.pending.length)
        throw refusal(
            state.disconnected
                ? 'session.lost-text-kept'
                : deps.source.composing
                  ? 'editor.composing'
                  : 'editor.still-updating',
        );
}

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
