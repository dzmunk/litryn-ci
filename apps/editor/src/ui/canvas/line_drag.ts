// A drag of one part of a line (line_ends.ts): an end, its label or the piece after its first turn.
import type { Handles } from './object_handles';
import type { ObjectHandle } from './object_gestures';
import { placesOf } from './page_places';

type Held = NonNullable<Handles['gestures']['drag']>;

/** How far, in pixels, a press on a part of a line goes before it takes it anywhere. */
const STILL = 3;

/** Takes the part of a line `drag` holds to `at`, drawn there, and keeps the change that puts it
 * there; false where the line's far end goes as any object's corner does. */
export function followPart(
    h: Handles,
    o: ObjectHandle,
    drag: Held,
    at: { x: number; y: number },
): boolean {
    if (!drag.part || !h.ends) return false;
    const pixel = Math.abs(placesOf(h.gestures).toPage(h.inst, o.page).a);
    if (Math.hypot(at.x - drag.x, at.y - drag.y) < STILL * pixel) {
        drag.put = null;
        drag.dx = drag.dy = 0;
        o.draw();
        return true;
    }
    drag.put = h.ends.follow(drag.part, drag, at, pixel);
    return !!drag.put;
}
