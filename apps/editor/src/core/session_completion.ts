// Scheduling of pending pages (PUBLISHING "Pending pages"). A batch runs between
// requests, so input waits at most for the one already in flight.
import { LIMIT } from '../../host/protocol_constants.mjs';
import type { Looks } from '../transport';
import { type Session, stepsWaiting } from './session_state';

export const QUIET = 250;

/** Pages of the document asked for: the first and the last plus one. */
export type Pages = readonly [first: number, end: number];
export const onePage = (page: number): Pages => [page, page + 1];

/** The pages near where the page looks, or some asked for, beside those in view. */
export type Completion = { complete: true } | { ask: Pages };
type Send = (session: Session, request?: Completion) => Promise<void>;

/** What a completion was asked for: the publication shown and where the page looked. */
export const askedFor = ({ state, deps }: Session) =>
    `${state.current?.artifact?.publication} ${JSON.stringify(deps.publication.looks())}`;

/** Whether the answer to a request made where the page looked `asked` has the pages the selection
 * stands on `now`. One placed meanwhile, far from there, can stand on a page the answer let go. */
export function holdsSelection(asked: Looks, now: Looks, request?: Completion) {
    const [first, end] = asked.viewport;
    if (!end) return true;
    const kept: Pages[] = [[first - LIMIT.near_pages, end + LIMIT.near_pages], asked.list];
    if (request && 'ask' in request) kept.push(request.ask);
    return now.ends.every(
        (page) =>
            !page ||
            asked.ends.includes(page) ||
            kept.some(([from, to]) => page > from && page <= to),
    );
}

/** Every turn of the pump and every still view restarts the quiet period. Visible pages take
 * priority. */
export function awaitQuiet(s: Session, send: Send) {
    const { completion } = s.state;
    clearTimeout(completion.timer);
    completion.timer = 0;
    if (s.state.current && !s.state.disconnected)
        completion.timer = window.setTimeout(
            () => void completeBatch(s, send),
            completion.inView ? 0 : QUIET,
        );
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
        !stepsWaiting(state) &&
        !state.trustWaiting &&
        !deps.input.active &&
        !deps.input.holding &&
        !deps.publication.selecting()
    );
}

async function completeBatch(s: Session, send: Send): Promise<void> {
    const { state, deps } = s;
    const { completion } = state;
    completion.timer = 0;
    if (state.disconnected || !state.current) return;
    // One waiter covers replacements, whichever frame they go to.
    // A newer timer owns its full quiet period even when the wait ends first.
    if (deps.publication.installation) {
        if (completion.waiting) return;
        completion.waiting = true;
        await deps.publication.installed();
        completion.waiting = false;
        if (!completion.timer) void completeBatch(s, send);
        return;
    }
    if (completion.failed === state.current.artifact?.publication) return;
    if (!completion.inView && !deps.publication.pendingNear()) return;
    if (window.litrynCompletionHeld || completion.held() || !quiet(s)) {
        // Some activities, such as a press waiting for its caret, can end without
        // another turn of the pump. Recheck only while there are pending pages.
        completion.timer = window.setTimeout(() => void completeBatch(s, send), QUIET);
        return;
    }
    // A scroll or reveal requests only the viewport; the quiet batch the pages near where the page
    // looks, once for each publication and place.
    if (completion.inView) return send(s);
    if (completion.asked === askedFor(s)) return;
    await send(s, { complete: true });
}
