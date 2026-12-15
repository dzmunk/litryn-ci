// A Crop or drawing press made while the publication is on its way to the page waits for it
// (installation.ts `Press`): the next installation's part of the same key takes it, still down
// or with the drag the pointer made and released meanwhile.
import { ordinalShape, treeShape } from '../../edits/geometry';
import { say } from '../../messages/say';
import type { Gestures, Installation, Press } from './installation';

/** The page and the document around its frame, each with the offset that maps a pointer there into
 * the page's coordinates. */
function pageAndAround(page: Document) {
    const frame = page.defaultView?.frameElement as HTMLElement | null | undefined;
    const roots = [page, ...(frame ? [frame.ownerDocument] : [])];
    return roots.map((root) => ({
        root,
        offset: () => {
            if (root === page || !frame) return { x: 0, y: 0 };
            const r = frame.getBoundingClientRect();
            return { x: r.left + frame.clientLeft, y: r.top + frame.clientTop };
        },
    }));
}

/** Watches the press waiting on `layer`, on the page and around it; returns what ends the watch.
 * Escape ends the press without a word. The way its pointer goes is noted on the press wherever it
 * goes, since its handle may be drawn anew before the press is taken: a move with the button down is
 * where the drag has gone, a release or a move with no button says it came up, and a cancel leaves
 * nothing to commit. The layer has no keyboard yet: the press takes it once it is taken. */
export function watchPress(gestures: Gestures, layer: SVGGraphicsElement) {
    const ended = new AbortController();
    const signal = ended.signal;
    for (const { root, offset } of pageAndAround(layer.ownerDocument)) {
        root.addEventListener(
            'keydown',
            (event) => {
                if (event.key !== 'Escape' || gestures.waiting?.layer !== layer) return;
                event.preventDefault();
                event.stopImmediatePropagation();
                gestures.release();
            },
            { capture: true, signal },
        );
        for (const type of ['pointermove', 'pointerup', 'pointercancel'])
            root.addEventListener(
                type,
                (event) => {
                    const e = event as PointerEvent;
                    const waiting = gestures.waiting;
                    if (waiting?.layer !== layer || waiting.pointer !== e.pointerId) return;
                    if (!waiting.down) return;
                    if (type === 'pointercancel') {
                        waiting.down = false;
                        delete waiting.to;
                    } else if (type === 'pointermove' && !(e.buttons & 1)) waiting.down = false;
                    else {
                        const o = offset();
                        waiting.to = { x: e.clientX - o.x, y: e.clientY - o.y };
                        if (type === 'pointerup') waiting.down = false;
                    }
                },
                { capture: true, signal },
            );
    }
    return () => ended.abort();
}

/** Holds `event`'s press on `layer` for the next installation's start of `key`. */
export function waitPress(
    gestures: Gestures,
    inst: Installation,
    layer: SVGGraphicsElement,
    key: string,
    event: PointerEvent,
) {
    const { context } = inst;
    gestures.release();
    layer.setAttribute('aria-busy', 'true');
    const watch = watchPress(gestures, layer);
    const waiting: Press = {
        key,
        shape: treeShape(context.graph),
        ordinals: ordinalShape(context.graph),
        document: context.document,
        context,
        layer,
        pointer: event.pointerId,
        x: event.clientX,
        y: event.clientY,
        resize: false,
        down: true,
        keyboard: false,
        timer: setTimeout(() => {
            if (gestures.waiting === waiting) gestures.release(say('editor.still-updating'));
        }, 10000),
        restore() {
            watch();
            layer.removeAttribute('aria-busy');
            if (layer.hasPointerCapture(waiting.pointer))
                layer.releasePointerCapture(waiting.pointer);
        },
    };
    gestures.waiting = waiting;
    try {
        layer.setPointerCapture(event.pointerId);
    } catch {
        // Without capture, the watch still hears the pointer on the page and around it.
    }
}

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

/** Carries a press taken still down, which its new handle may not hold (`captured`) and whose
 * release may have gone with the old page or handle: the next event of its pointer, on the page or
 * around it, says where the gesture is, before the handle hears it. A move with the button down goes
 * on with it (`move`); its release ends it there (`move`, then `end`); a move with no button, or
 * another press, ends it where the pointer last went; a cancel `cancel`s it. The handle losing the
 * pointer ends nothing. `live` says whether the gesture still runs. */
export function carryPress(
    inst: Installation,
    page: Document,
    press: Press,
    live: () => boolean,
    move: (event: PointerEvent) => void,
    end: (event: PointerEvent) => void,
    cancel: (event: PointerEvent) => void,
) {
    const ended = new AbortController();
    const done = () => ended.abort();
    inst.signal.addEventListener('abort', done, { signal: ended.signal });
    let last = press.to ?? { x: press.x, y: press.y };
    const released = () => {
        done();
        end(seen(null, last.x, last.y, 'pointerup', press.pointer, 0));
    };
    for (const { root, offset } of pageAndAround(page)) {
        for (const type of [
            'pointerdown',
            'pointermove',
            'pointerup',
            'pointercancel',
            'lostpointercapture',
        ])
            root.addEventListener(
                type,
                (event) => {
                    const e = event as PointerEvent;
                    if (!live()) return done();
                    if (type === 'pointerdown') return released(); // The new press goes on.
                    if (e.pointerId !== press.pointer) return;
                    if (type === 'lostpointercapture') return e.stopImmediatePropagation();
                    const o = offset();
                    const at = seen(
                        e,
                        e.clientX - o.x,
                        e.clientY - o.y,
                        type,
                        e.pointerId,
                        e.buttons,
                    );
                    if (type === 'pointermove' && !(e.buttons & 1)) return released();
                    if (type === 'pointermove') {
                        last = { x: at.clientX, y: at.clientY };
                        return move(at);
                    }
                    done();
                    if (type === 'pointercancel') return cancel(at);
                    move(at);
                    end(at);
                },
                { capture: true, signal: ended.signal },
            );
    }
}

/** A pointer event as the page sees it: at `x`, `y` in its coordinates. */
const seen = (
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
        isTrusted: e?.isTrusted ?? true,
        target: e?.target ?? null,
        preventDefault: () => e?.preventDefault(),
        stopImmediatePropagation: () => e?.stopImmediatePropagation(),
    }) as unknown as PointerEvent;
