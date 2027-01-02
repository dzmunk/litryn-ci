/** `run` behind a function that asks for it: it runs once for all who ask in one task, right after
 * it, when everything the task changes has changed. */
export function onceATask(run: () => void) {
    let asked = false;
    return () => {
        if (asked) return;
        asked = true;
        queueMicrotask(() => {
            asked = false;
            run();
        });
    };
}
