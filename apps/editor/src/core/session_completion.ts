// Scheduling of pending pages (PUBLISHING "Pending pages"). A batch runs between
// requests, so input waits at most for the one already in flight.
import { type Session, stepsWaiting } from './session_state';

export const QUIET = 250;

/** Pages of the document asked for: the first and the last plus one. */
export type Pages = [first: number, end: number];
export const onePage = (page: number): Pages => [page, page + 1];

type Send = (session: Session, request?: { complete: number }) => Promise<void>;

/** Every turn of the pump restarts the quiet period. Visible pages take priority. */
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
        !deps.input.holding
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
    const pending = deps.publication.pendingPages();
    if (!pending || completion.failed === state.current.artifact?.publication) return;
    if (window.litrynCompletionHeld || completion.held() || !quiet(s)) {
        // Some activities, such as a press waiting for its caret, can end without
        // another turn of the pump. Recheck only while there are pending pages.
        completion.timer = window.setTimeout(() => void completeBatch(s, send), QUIET);
        return;
    }
    // A scroll or reveal requests only the viewport. The quiet batch doubles
    // the exact prefix of the publication now shown, the last batch whole.
    if (completion.inView) return send(s);
    const twice = Math.max(1, pending.exact) * 2;
    await send(s, { complete: twice >= pending.pages ? 0 : twice });
}
