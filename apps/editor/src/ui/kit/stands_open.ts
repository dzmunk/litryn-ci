// What stands open over the page, a menu or a popover, closes as the person turns to something
// else: a press outside it, or Escape pressed outside it, which then does nothing more. The page
// is a document of its own whose events the editor's does not hear, so the shell has each page
// document heard as well (`hearIn`), and one that a pointer opened closes with Escape while the
// text keeps the keyboard. Escape pressed inside is the box's own (kit/menu.ts).

interface Open {
    box: HTMLElement;
    /** What opened it: a press there is its own. */
    from: HTMLElement;
    close(): void;
}

/** What stands open, the last opened last. */
const open = new Set<Open>();
let hears = false;

/** Whether anything stands open. */
export const anyOpen = () => [...open].some(({ box }) => box.isConnected);

function heard(event: Event) {
    const { key } = event as KeyboardEvent;
    const press = event.type === 'pointerdown';
    if (!press && key !== 'Escape') return;
    const at = event.target as Node;
    const left = [...open].filter(
        ({ box, from }) => !box.contains(at) && !(press && from.contains(at)),
    );
    if (press) for (const each of left) each.close();
    else {
        // One taken away with the control it stood on stands no more.
        const last = left.filter(({ box }) => box.isConnected).at(-1);
        if (!last) return;
        event.preventDefault();
        event.stopImmediatePropagation();
        last.close();
    }
}

/** What stands open closes with a press and Escape in `view` too, before `view` acts on them. */
export function hearIn(view: Window, signal?: AbortSignal) {
    for (const type of ['pointerdown', 'keydown'])
        view.addEventListener(type, heard, { capture: true, signal });
}

/** `box`, opened from `from`, stands open until what is returned is aborted; `close` is asked for
 * as the person turns to something else. */
export function standsOpen(box: HTMLElement, from: HTMLElement, close: () => void) {
    if (!hears) hearIn(window);
    hears = true;
    const held = new AbortController();
    const each = { box, from, close };
    open.add(each);
    held.signal.addEventListener('abort', () => open.delete(each));
    return held;
}
