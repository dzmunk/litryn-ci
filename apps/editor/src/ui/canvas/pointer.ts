// The pointer on the page: whether a handle holds it, its events as the page sees them, and whether
// the one that pressed there is still down (docs/EDITOR_APP.md "A drag reads no layout").

/** Whether `element` now holds `pointer`. For a press made on another handle, a browser may refuse
 * it (Firefox does, on a new page frame and on a handle drawn anew in the same page) or take it back
 * (Chrome does, on a new page frame), which is no sign that the button came up. */
export function captured(element: Element, pointer: number) {
    try {
        element.setPointerCapture(pointer);
    } catch {
        return false;
    }
    return element.hasPointerCapture(pointer);
}

/** A pointer event as the page sees it: at `x`, `y` in its coordinates. */
export const pointerSeen = (
    e: PointerEvent | null,
    x: number,
    y: number,
    type: string,
    pointerId: number,
    buttons: number,
) =>
    ({
        type,
        pointerId,
        buttons,
        clientX: x,
        clientY: y,
        altKey: e?.altKey ?? false,
        shiftKey: e?.shiftKey ?? false,
        isTrusted: e?.isTrusted ?? true,
        target: e?.target ?? null,
        preventDefault: () => e?.preventDefault(),
        stopImmediatePropagation: () => e?.stopImmediatePropagation(),
    }) as unknown as PointerEvent;

const ENDS = ['pointerup', 'pointercancel', 'pointermove'];

/** The pointer that pressed on the page, heard there and around its frame until it is up: a move
 * with no button says so where its release went unheard. */
export function pressedPointer() {
    let pointer = 0;
    let down: AbortController | null = null;
    const waiting: (() => void)[] = [];
    function up() {
        down?.abort();
        down = null;
        const acts = waiting.splice(0);
        // What it pressed hears that it came up first.
        if (acts.length) setTimeout(() => acts.forEach((act) => act()));
    }
    const heard = (event: Event) => {
        const { type, pointerId, buttons } = event as PointerEvent;
        if (pointerId === pointer && (type !== 'pointermove' || !(buttons & 1))) up();
    };
    /** Hears it on `page` too, the page shown from now on. */
    function follow(page: Document) {
        const host = page.defaultView?.frameElement?.ownerDocument;
        if (!down) return;
        for (const root of host ? [page, host] : [page])
            for (const type of ENDS)
                root.addEventListener(type, heard, { capture: true, signal: down.signal });
    }
    return {
        pressed(event: Event) {
            const { button, isPrimary, pointerId, target } = event as PointerEvent;
            if (button !== 0 || isPrimary === false) return;
            down?.abort();
            pointer = pointerId;
            down = new AbortController();
            follow((target as Node).ownerDocument!);
        },
        follow,
        /** Runs `act`, which moves the pages in their view: while the pointer is held down on them,
         * once it is up, else at once. */
        whenUp(act: () => void) {
            if (down) waiting.push(act);
            else act();
        },
    };
}
