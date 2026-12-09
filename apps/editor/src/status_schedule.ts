// When the shell and its diagnostics are rebuilt (ui.ts statusNow). Several owners report in one
// task (an adoption, its pump, its commit); they are rebuilt once, before any later task can
// observe them. While typing on the page lands (its continuation active), they are rebuilt once its
// page is installed and painted: the typed character and the caret are drawn first
// (EDITOR_APP "Calm while typing").

/** A function that asks for one rebuild by `rebuild`, at the time the typing state allows. */
export function statusSchedule(
    rebuild: () => void,
    typing: {
        readonly continuation: { readonly active: boolean };
        readonly installation: unknown;
    },
) {
    let queued = false;
    const run = () => {
        queued = false;
        rebuild();
    };
    // After the next frame's paint; again while the typed page is still being installed.
    const afterPaint = () =>
        requestAnimationFrame(() =>
            setTimeout(() => {
                if (typing.continuation.active && typing.installation) afterPaint();
                else run();
            }),
        );
    return () => {
        if (queued) return;
        queued = true;
        if (typing.continuation.active) afterPaint();
        else queueMicrotask(run);
    };
}
