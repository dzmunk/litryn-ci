// A Crop or drawing press made while the publication is on its way to the page waits for it
// (installation.ts `Press`): the next installation's part of the same key takes it, still down
// or with the drag the pointer made and released meanwhile.
import { ordinalShape, treeShape } from '../../edits/geometry';
import { say } from '../../messages/say';
import type { Gestures, Installation, Press } from './installation';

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
