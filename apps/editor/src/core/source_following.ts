// Source typed while what the person typed on the page still lands (EDITOR_APP "One keyboard
// owner"): it follows those keys, so it is held here, shown in the source pane at once, until the
// last of them has landed or been refused, then queued as any source input is.
import type { ChangeSet } from '@codemirror/state';
import { pump } from './session_queue';
import { querySourceAt } from './session_queries';
import type { Session } from './session_state';

/** Queues the source held, its turn come: what was typed on the page has ended. */
export function follow(s: Session) {
    const { state, deps } = s;
    if (deps.input.open) return;
    if (state.following.length) {
        state.pending.push(...state.following.splice(0));
        deps.publication.retire();
        deps.status();
        void pump(s);
    }
    for (const run of state.behind.splice(0)) run();
}

/** Resolves once the source held, if any, is queued. */
export const followed = ({ state }: Session) =>
    new Promise<void>((resolve) =>
        state.following.length ? state.behind.push(resolve) : resolve(),
    );

/** Whether `changes` touch the paragraph of `text` holding `from` to `to`, or the break either
 * side of it, which a deletion there takes. */
export function touches(
    changes: readonly ChangeSet[],
    text: string,
    { from, to }: { from: number; to: number },
) {
    const before = from > 0 ? text.lastIndexOf('\n\n', from - 1) : -1,
        after = text.indexOf('\n\n', to);
    const start = Math.max(0, before - 1),
        end = after < 0 ? text.length : Math.min(text.length, after + 3);
    let touched = false;
    changes
        .reduce((all, next) => all.compose(next))
        .iterChangedRanges((a, b) => (touched ||= a <= end && b >= start));
    return touched;
}

/** Whether the source held touches the text at the page's `target`, where what is typed there
 * would be written; a place no source names counts as touched. */
export async function typedOver(s: Session, target: string[]) {
    const { current, following } = s.state;
    if (!current || !following.length) return false;
    const at = await querySourceAt(s, target, false, current.document, current.revision);
    if (at.status || !at.postSelection) return true;
    const held = s.state.following.map((item) => item.set);
    return held.length > 0 && touches(held, current.projection, at.postSelection);
}

/** What the session offers of these. */
export const followers = (s: Session) => ({
    follow: () => follow(s),
    followed: () => followed(s),
    typedOver: (target: string[]) => typedOver(s, target),
});
