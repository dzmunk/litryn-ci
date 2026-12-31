// The part that shows problems (ui/shell/problem_parts.ts: their items with the fixes they offer,
// and a mark's offer on the page), fetched once a document first has a problem: one without never
// loads it (docs/EDITOR_APP.md, Loading).
import { heldPart, loadPart } from '../state/code_parts';

type ProblemParts = typeof import('../ui/shell/problem_parts');

let here: ProblemParts | undefined;
const waiting = new Set<() => void>();

/** The part, fetched at the first wish. */
export const loadProblemParts = heldPart(async () => {
    here = await loadPart(() => import('../ui/shell/problem_parts'));
    return here;
});

/** The part once it is here; until then none, fetching it and running `then` when it comes, so
 * that what waits for it is drawn once. */
export function problemParts(then: () => void) {
    if (here) return here;
    waiting.add(then);
    loadProblemParts().then(
        () => {
            const drawn = [...waiting];
            waiting.clear();
            for (const draw of drawn) draw();
        },
        () => undefined, // said where it failed (state/code_parts.ts); the next drawing asks again
    );
    return undefined;
}
