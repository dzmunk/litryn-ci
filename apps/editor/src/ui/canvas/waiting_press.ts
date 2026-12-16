// A press made while the publication is on its way to the page waits for it (installation.ts
// `Press`): the next installation's part of the same key takes it, still down or with the drag the
// pointer made and released meanwhile. The press owns its lifetime, never an installation: it is
// heard on every page drawn while it lasts, and ends when it is released, cancelled or given up
// (Escape, another tool, its wait's ten seconds) or its document is replaced.
import { ordinalShape, treeShape } from '../../edits/geometry';
import { say } from '../../messages/say';
import type { Carrier, Gestures, Installation, ObjectPress, Press } from './installation';

/** A new press's own lifetime, first heard on `page`. */
export const pressLife = (page: Document) => ({
    ended: new AbortController(),
    page,
    heard: new Set<Document>(),
    carrier: null,
});

const POINTER = ['pointerdown', 'pointermove', 'pointerup', 'pointercancel', 'lostpointercapture'];

/** Hears `press`'s pointer on `page` and around its frame from now on, besides wherever it was
 * heard before: each installation drawn while the press lasts follows it onto its page, so a release
 * there is heard whether or not the press is taken yet. While it waits, the way its pointer goes is
 * noted on it: a move with the button down is where the drag has gone, a release or a move with no
 * button says it came up, and a cancel leaves nothing to commit; Escape gives it up without a word.
 * Carried, each is told to its carrier (`carryPress`). */
export function followPress(gestures: Gestures, press: Press, page: Document) {
    press.page = page;
    const frame = () => press.page.defaultView?.frameElement as HTMLElement | null | undefined;
    const host = frame()?.ownerDocument;
    for (const root of [page, ...(host ? [host] : [])]) {
        if (press.heard.has(root)) continue;
        press.heard.add(root);
        const signal = press.ended.signal;
        // A page's own events are in its coordinates; those around it are mapped through the frame
        // the press is now on.
        const offset = () => {
            const f = frame();
            if (root !== host || !f) return { x: 0, y: 0 };
            const r = f.getBoundingClientRect();
            return { x: r.left + f.clientLeft, y: r.top + f.clientTop };
        };
        root.addEventListener(
            'keydown',
            (event) => {
                if ((event as KeyboardEvent).key !== 'Escape' || gestures.waiting !== press) return;
                event.preventDefault();
                event.stopImmediatePropagation();
                gestures.release('', true);
            },
            { capture: true, signal },
        );
        for (const type of POINTER)
            root.addEventListener(
                type,
                (event) => heard(gestures, press, event as PointerEvent, offset()),
                { capture: true, signal },
            );
    }
}

function heard(gestures: Gestures, press: Press, e: PointerEvent, o: { x: number; y: number }) {
    const { carrier } = press,
        type = e.type;
    if (!carrier && gestures.waiting !== press) return;
    if (carrier && !carrier.live()) return endPress(gestures, press);
    // Another press ends a carried one where its pointer went; the new press goes on.
    if (type === 'pointerdown') return carrier ? cameUp(gestures, press, carrier) : undefined;
    if (e.pointerId !== press.pointer) return;
    // The handle losing the pointer ends nothing.
    if (type === 'lostpointercapture') return carrier ? e.stopImmediatePropagation() : undefined;
    if (!press.down) return;
    const at = seen(e, e.clientX - o.x, e.clientY - o.y, type, e.pointerId, e.buttons);
    if (type === 'pointercancel') {
        press.down = false;
        delete press.to;
        if (!carrier) return;
        endPress(gestures, press);
        return carrier.cancel(at);
    }
    if (type === 'pointermove' && !(e.buttons & 1)) {
        press.down = false;
        return carrier ? cameUp(gestures, press, carrier) : cameUpWaiting(press);
    }
    press.to = {
        x: at.clientX,
        y: at.clientY,
        ...(e.altKey ? { alt: true } : {}),
        ...(e.shiftKey ? { shift: true } : {}),
    };
    if (type === 'pointerup') press.down = false;
    if (!carrier) return cameUpWaiting(press);
    carrier.move(at);
    if (type !== 'pointerup') return;
    endPress(gestures, press);
    carrier.end(at);
}

/** Ends a carried press where its pointer last went. */
function cameUp(gestures: Gestures, press: Press, carrier: Carrier) {
    const last = press.to ?? { x: press.x, y: press.y };
    endPress(gestures, press);
    carrier.end(seen(null, last.x, last.y, 'pointerup', press.pointer, 0));
}

/** A press in text that came up while it waits keeps where, as a place in the text. */
function cameUpWaiting(press: Press) {
    if (press.kind !== 'text' || press.down) return;
    const to = press.to ?? { x: press.x, y: press.y };
    press.released(press.page, to.x, to.y);
}

/** Ends `press`: nothing hears its pointer any more. */
export function endPress(gestures: Gestures, press: Press) {
    press.ended.abort();
    press.carrier = null;
    if (gestures.carried === press) gestures.carried = null;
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
    const waiting: ObjectPress = {
        kind: 'object',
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
            layer.removeAttribute('aria-busy');
            if (layer.hasPointerCapture(waiting.pointer))
                layer.releasePointerCapture(waiting.pointer);
        },
        ...pressLife(layer.ownerDocument),
    };
    gestures.waiting = waiting;
    followPress(gestures, waiting, layer.ownerDocument);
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
 * release may have gone with the old page or handle: the next event of its pointer, on any page it
 * was followed onto or around it, says where the gesture is, before the handle hears it. A move with
 * the button down goes on with it (`move`); its release ends it there (`move`, then `end`); a move
 * with no button, or another press, ends it where the pointer last went; a cancel `cancel`s it. A
 * new installation adopts it (`waitAgain`). */
export function carryPress(gestures: Gestures, page: Document, press: Press, carrier: Carrier) {
    press.carrier = carrier;
    gestures.carried = press;
    followPress(gestures, press, page);
}

/** The carried press of an installation that ends waits again, still down, for the next one's part
 * of its key, which takes it up from where its pointer last went; true if there was one. A press made
 * since, waiting, has replaced it. */
export function waitAgain(gestures: Gestures) {
    const press = gestures.carried;
    // A press in text is carried on whichever page is shown, by no installation.
    if (press?.kind !== 'object') return false;
    if (gestures.waiting) {
        endPress(gestures, press);
        return false;
    }
    gestures.carried = null;
    press.carrier = null;
    press.restore = () => {};
    press.timer = setTimeout(() => {
        if (gestures.waiting === press) gestures.release(say('editor.still-updating'));
    }, 10000);
    gestures.waiting = press;
    return true;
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
        altKey: e?.altKey ?? false,
        shiftKey: e?.shiftKey ?? false,
        isTrusted: e?.isTrusted ?? true,
        target: e?.target ?? null,
        preventDefault: () => e?.preventDefault(),
        stopImmediatePropagation: () => e?.stopImmediatePropagation(),
    }) as unknown as PointerEvent;
