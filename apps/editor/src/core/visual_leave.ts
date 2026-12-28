// What was set on a paragraph with nothing typed in it goes as the person's caret does (EDITING
// "Settings before any text"). Only the session knows what that is and where it stands, so while
// its newest step is one (`provisional`) it is told each place the caret or selection they work at
// comes to, once: on the page, in Source or in no text.
import { caretOf } from './caret_formats';
import { selectionCommand } from './visual_formats';
import { type VisualInput, preview } from './visual_input_state';

/** The caret or selection now, null in no text (an object chosen, a press beside the text), with
 * its name, the same whatever publication of a revision shows it; null while it cannot be said: the
 * page that shows it is on its way, or it holds text being composed. */
function standing(v: VisualInput) {
    const { session, publication, source } = v.deps,
        { current } = session;
    if (!current || !publication.upToDate() || !source.ready) return null;
    const at = selectionCommand(v);
    if (!at && preview(v)?.selectionState().nativeSelection) return null;
    const name = at?.visual
        ? caretOf(v, at.target)
        : JSON.stringify([current.document, current.revision, at?.from, at?.to]);
    return { at, name };
}

/** Whether something set may have to go, the caret standing where the session was not told. */
function owed(v: VisualInput) {
    if (!v.deps.session.current?.provisional) return false;
    const now = standing(v);
    return !now || now.name !== v.state.told;
}

/** Tells the session where the caret stands, once nothing is in flight, until it stands where the
 * session was last told. */
async function tell(v: VisualInput) {
    const { session } = v.deps;
    while (owed(v)) {
        try {
            await session.settled();
        } catch {
            return; // Why the session cannot go on is said where it stopped.
        }
        if (session.busy || session.querying) continue;
        const now = standing(v);
        if (!now || !owed(v)) return;
        v.state.told = now.name;
        const from = session.current!,
            next = await session.command('paragraph-leave', now.at ?? {});
        // A double click whose first press took the caret away is one still.
        if (next?.committed)
            v.deps.publication.frame.contentWindow?.litrynPressBrought?.(
                `${from.document}:${from.revision}`,
                `${next.document}:${next.revision}`,
            );
    }
}

/** What tells the session where the caret has come to, null when there is nothing to tell. */
export function leaving(v: VisualInput) {
    const { state, deps } = v;
    if (state.telling || deps.publication.adoptingFrame || !owed(v)) return null;
    return async () => {
        state.telling = true;
        try {
            await tell(v);
        } finally {
            state.telling = false;
        }
    };
}
