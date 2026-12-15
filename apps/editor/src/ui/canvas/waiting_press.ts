// A Crop or drawing press made while the publication is on its way to the page waits for it
// (installation.ts `Press`): the next installation's part of the same key takes it, still down
// or with the drag the pointer made and released meanwhile.
import { ordinalShape, treeShape } from '../../edits/geometry';
import { say } from '../../messages/say';
import type { Gestures, Installation, Press } from './installation';

/** Escape, on the page or around it, ends the press waiting on `layer` without a word; returns what
 * ends the watch. The layer has no keyboard yet: the press takes it once it is taken. */
export function watchEscape(gestures: Gestures, layer: SVGGraphicsElement) {
    const page = layer.ownerDocument,
        around = page?.defaultView?.frameElement?.ownerDocument;
    const ended = new AbortController();
    for (const root of new Set([page, around]))
        root?.addEventListener(
            'keydown',
            (event) => {
                if (event.key !== 'Escape' || gestures.waiting?.layer !== layer) return;
                event.preventDefault();
                event.stopImmediatePropagation();
                gestures.release();
            },
            { capture: true, signal: ended.signal },
        );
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
    const escape = watchEscape(gestures, layer);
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
            escape();
            layer.removeAttribute('aria-busy');
            if (layer.hasPointerCapture(waiting.pointer))
                layer.releasePointerCapture(waiting.pointer);
        },
    };
    gestures.waiting = waiting;
    try {
        layer.setPointerCapture(event.pointerId);
    } catch {
        // Without capture, a release elsewhere leaves the press down: it is taken as a press.
    }
}

/** Notes a release (`pointerup`) or a cancellation of the press waiting on `layer`. */
export function waitingEnded(gestures: Gestures, layer: SVGGraphicsElement, event: PointerEvent) {
    const waiting = gestures.waiting;
    if (waiting?.layer !== layer || waiting.pointer !== event.pointerId) return;
    if (event.type === 'pointerup') waiting.to = { x: event.clientX, y: event.clientY };
    if (event.type === 'pointerup' || event.type === 'pointercancel') waiting.down = false;
}

/** Whether `element` now holds `pointer`. A browser may refuse it to a handle that took a press
 * made on another (Firefox does, on a new page frame and on a handle drawn anew in the same page),
 * which is no sign that the button came up. */
export function captured(element: Element, pointer: number) {
    try {
        element.setPointerCapture(pointer);
    } catch {
        return false;
    }
    return element.hasPointerCapture(pointer);
}

/** Carries a press still down whose new handle could not take its pointer (`captured`), and whose
 * release may have gone with the old page or handle: the next event of its pointer, on the page or
 * around it, says where the gesture is. A move with the button down goes on with it (`move`); its release ends it there
 * (`move`, then `end`); a move with no button, or another press, ends it where the pointer last
 * went; a cancel `cancel`s it. `live` says whether the gesture still runs. */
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
    const frame = page.defaultView?.frameElement as HTMLElement | null | undefined;
    for (const root of new Set([page, frame?.ownerDocument])) {
        // Around the page, its frame's offset maps the pointer into the page's coordinates.
        const offset = () => {
            if (root === page || !frame) return { x: 0, y: 0 };
            const r = frame.getBoundingClientRect();
            return { x: r.left + frame.clientLeft, y: r.top + frame.clientTop };
        };
        for (const type of ['pointerdown', 'pointermove', 'pointerup', 'pointercancel'])
            root?.addEventListener(
                type,
                (event) => {
                    const e = event as PointerEvent;
                    if (!live()) return done();
                    if (type === 'pointerdown') return released(); // The new press goes on.
                    if (e.pointerId !== press.pointer) return;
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
