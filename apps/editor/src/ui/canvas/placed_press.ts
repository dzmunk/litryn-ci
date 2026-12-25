// A press made where the canvas had yet to draw (press_turns.ts), once it has: the handle now
// standing where it was made takes it, by the part of the handle there, as one that waited on it.
import type { CanvasContext, Gestures, ObjectPress, TextPress } from './installation';
import { placesOf } from './page_places';
import { textOwnsAt } from './quiet_handle';
import { pressOn } from './waiting_press';

const HANDLES = '[data-publishing-object], [data-publishing-free], [data-publishing-in-text]';

/** `press` as the press on the handle drawn for `context` where it was made, on that page's place
 * now; null where none stands there, or the text owns it (quiet_handle.ts `textOwns`). */
export function onHandle(
    gestures: Gestures,
    press: TextPress,
    context: CanvasContext,
): ObjectPress | null {
    const { page: index, x, y, keys } = press.described;
    const pages = [...context.root.querySelectorAll<SVGSVGElement>('svg.page')];
    const page = pages[index];
    const matrix = page?.getScreenCTM();
    if (!page || !matrix) return null;
    const { x: clientX, y: clientY } = new DOMPoint(x, y).matrixTransform(matrix);
    const on = context.root.elementFromPoint(clientX, clientY);
    const layer = on?.closest<SVGGElement>(HANDLES);
    if (!on || !layer) return null;
    const { publishingObject, publishingFree, publishingInText } = layer.dataset;
    const key = publishingObject ?? `in-text/${publishingFree ?? publishingInText}`;
    const at = { clientX, clientY, altKey: keys.altKey, target: on, pointerId: press.pointer };
    if (!gestures.starts.has(key) || textOwnsAt(layer, at)) return null;
    // What a drag reads of the page's layout it reads now, before the press draws anything.
    placesOf(gestures).press({ pages, context }, page, at);
    return Object.assign(pressOn(context, layer, key, at), {
        on,
        adds: keys.shiftKey || keys.ctrlKey || keys.metaKey,
        down: press.down,
        ...(press.to ? { to: press.to } : {}),
    });
}
