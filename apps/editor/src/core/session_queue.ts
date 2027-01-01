// The source queue and its one pump: typed source intentions go to the worker one at a time, in
// order, each acknowledged before the next; a render runs only when no source waits
// (EDITOR_APP "Source queue").
import { ChangeSet, Text } from '@codemirror/state';
import { outdated } from '../messages/outdated';
import { fault, refusal, say, shown } from '../messages/say';
import type { Snapshot } from '../protocol';
import type { Exchange, Looks } from '../transport';
import { type Pages, askedFor, awaitQuiet, holdsSelection, onePage } from './session_completion';
import { adopt } from './session_adopt';
import type { Places } from './source_queue';
import {
    type Session,
    disconnect,
    releaseWaits,
    renderAsked,
    sectioned,
    stepNext,
} from './session_state';

// Unacknowledged source intentions the editor holds before it stops taking more.
const PENDING_LIMIT = 256;

export function queueSource(
    s: Session,
    changes: ChangeSet,
    group = '',
    typing = 0,
    places?: Places,
    written?: number,
) {
    const { state, deps } = s,
        { pending } = state;
    let { items, bytes } = deps.source.changes(changes);
    if (!items.length) return;
    // Past the limit nothing more is sent, but every edit is still kept, for Save.
    const full = pending.length >= PENDING_LIMIT;
    if (full && !state.disconnected) disconnect(s, say('session.lost-text-kept'));
    let queuedAt = performance.now();
    const last = pending.at(-1);
    if (last && last !== state.inFlightSource && (full || (group && last.group === group))) {
        queuedAt = last.queuedAt;
        changes = last.set.compose(changes);
        places = last.places && places && { before: last.places.before, after: places.after };
        pending.pop();
        state.pendingBytes -= last.bytes;
        ({ items, bytes } = deps.source.changes(changes));
    }
    pending.push({
        queuedAt,
        changes: items,
        set: changes,
        bytes,
        group,
        typing,
        places,
        ...(written === undefined ? {} : { written }),
    });
    state.pendingBytes += bytes;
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
        !stepNext(state) &&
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
        // An object in text it wrote is named, as a command's receipt names one (session_command).
        if (item.written !== undefined)
            deps.events.emit('object-written', { start: item.written, revision: next.revision });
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
        deps.status();
        void pump(s);
    }
}

/** The render a command's exchange carried, adopted as a render request's reply would be: the
 * render its reply made eligible is then done. Without one (a host rendering only on request),
 * that render is still owed and the pump sends it. */
export async function adoptCarried(s: Session, exchange: Exchange) {
    const { state, deps } = s;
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
        deps.status();
        void pump(s);
    }
}

/** Sends the next queued work; with none to send, the waits for the session go on. Every end of
 * work and of a composition runs it. */
export async function pump(s: Session) {
    const { state, deps } = s;
    awaitQuiet(s, sendCompletion);
    if (state.disconnected) return releaseWaits(s);
    if (state.busy || state.querying || deps.source.composing || !state.current) return;
    if (state.pending.length) await sendSource(s);
    else if (state.wantedRender && !stepNext(state) && !state.trustWaiting) await sendRender(s);
    else releaseWaits(s);
}

/** The shown page, its view still, told whether it holds a page left pending: one that does is
 * asked for now, unless something waits on the session, whose next turn asks for it; one near it
 * once the session is quiet. */
export function pendingInView(s: Session, pending: boolean) {
    s.state.completion.inView = pending;
    awaitQuiet(s, sendCompletion);
}

/** The Pages list shows other pages. */
export function listsPages(s: Session, pages: Pages) {
    s.deps.publication.lists(pages);
    awaitQuiet(s, sendCompletion);
}

const GESTURE_CHECK = 25;

/** Render the current viewport. A batch or explicit action can also require the pages near where
 * the page looks (1) or every page (0), or a specific range outside the view. */
async function sendCompletion(s: Session, request?: { complete: number } | { ask: Pages }) {
    const { state, deps } = s;
    const current = state.current!;
    state.busy = true;
    deps.status();
    const before = current.artifact?.publication ?? null;
    try {
        let completed: Snapshot, asked: Looks;
        do {
            asked = deps.publication.looks();
            completed = await deps.post('render', {
                document: current.document,
                revision: current.revision,
                sections: true,
                ...request,
            });
            // A gesture begun while it was asked keeps the publication it started on: a new one
            // would end it. Input waits behind it as behind the request.
            while (state.completion.gesture() || deps.publication.selecting())
                await new Promise<void>((resolve) => setTimeout(resolve, GESTURE_CHECK));
            // A caret the gesture placed on a page this answer let go would be lost with it.
        } while (!holdsSelection(asked, deps.publication.looks(), request));
        adopt(s, completed);
        if (request && 'complete' in request) state.completion.asked = askedFor(s);
    } catch (error) {
        deps.message(shown(error));
    } finally {
        // A completion that left the shown publication as it was is not asked for again.
        if (!request || !('ask' in request))
            state.completion.failed =
                state.current?.artifact?.publication === before ? before : null;
        state.busy = false;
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
        if (!deps.publication.installation) return;
        await deps.publication.installed();
    }
}

/** Completes the shown publication's pending pages at once, for what reads every page (export,
 * print, save, Find, a page it goes to): waits for the session to settle, then asks for every
 * page, and resolves once that publication is shown with the session idle (`settled`), so an
 * action that awaits it never finds its own completion still installing. Refuses when the page
 * cannot show the current revision. With `asked` for that alone: the pages a key or a press
 * reaches, or a page a place is shown on, with the nearby ones its scroll can expose. */
export async function completePages(s: Session, asked?: number | Pages) {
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
            if (asked !== undefined) {
                const { contentWindow } = deps.publication.frame;
                const ask =
                    typeof asked === 'number'
                        ? (contentWindow?.litrynRevealWindow?.(asked) ?? onePage(asked))
                        : asked;
                await sendCompletion(s, { ask });
                return settled(s);
            }
            await sendCompletion(s, { complete: 0 });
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
                    ? outdated(state.current)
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

/** The shown publication's pages still pending, completed (PUBLISHING "Pending pages"). */
export const pendingPages = (s: Session): PropertyDescriptorMap => ({
    completePages: { value: () => completePages(s), enumerable: true },
    askPage: { value: (page: number | Pages) => completePages(s, page), enumerable: true },
    pendingInView: { value: (pending: boolean) => pendingInView(s, pending), enumerable: true },
    listsPages: { value: (pages: Pages) => listsPages(s, pages), enumerable: true },
});
