// A drag that begins on a row or a source of Layers. The pointer is `element`'s from the press on,
// and the drag ends once: let go, cancelled, or its element gone with another document, which only
// the document hears.
export function followDrag(
    press: PointerEvent,
    element: HTMLElement,
    move: (event: PointerEvent) => void,
    end: (released: boolean) => void,
) {
    const drag = new AbortController();
    const finish = (event: PointerEvent) => {
        if (event.pointerId !== press.pointerId) return;
        drag.abort();
        end(event.type === 'pointerup');
    };
    element.setPointerCapture(press.pointerId);
    element.addEventListener('pointermove', move, { signal: drag.signal });
    element.addEventListener('pointerup', finish, { signal: drag.signal });
    element.ownerDocument.addEventListener('lostpointercapture', finish, { signal: drag.signal });
}
