// When the shell and its diagnostics are rebuilt (ui.ts statusNow). Several owners report in one
// task (an adoption, its pump, its commit); they are rebuilt once, before any later task can
// observe them. While typing on the page lands (its continuation active, from the key until the page
// with it is installed), they are rebuilt once that is painted: the typed character and the caret
// are drawn first (EDITOR_APP "Calm while typing"). What commitment decides (the history, Undo and
// Redo) is copied at every request (`commit`), never waiting for a page. Typing that has not landed
// STALL_MS after the rebuild was asked for (its transfer is slow, or more is typed) holds the rest
// no longer.

export const STALL_MS = 250;

/** A function that asks for one rebuild by `rebuild`, at the time the typing state allows. */
export function statusSchedule(
    rebuild: () => void,
    typing: { readonly continuation: { readonly active: boolean } },
    commit: () => void = () => {},
    now: () => number = () => performance.now(),
) {
    let queued = false;
    let asked = 0;
    const run = () => {
        queued = false;
        rebuild();
    };
    // After the next frame's paint; again while what is typed has not landed, for at most STALL_MS
    // from the request.
    const afterPaint = () =>
        requestAnimationFrame(() =>
            setTimeout(() => {
                if (typing.continuation.active && now() - asked < STALL_MS) afterPaint();
                else run();
            }),
        );
    return () => {
        commit();
        if (queued) return;
        queued = true;
        asked = now();
        if (typing.continuation.active) afterPaint();
        else queueMicrotask(run);
    };
}
