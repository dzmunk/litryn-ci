// An object's menu opened on the page (EDITOR_APP "Object menu"): a right click, the Menu key or
// Shift+F10 choose the object and open its menu, at the pointer or, from the keys, below the
// object. During a gesture, or while the page is about to change, they do nothing.
import type { CanvasChoice } from '../../edits/object_change';
import type { Installation } from './installation';
import type { Handles } from './object_handles';

type At = { clientX: number; clientY: number };

/** The keys that open a menu: the Menu key and Shift+F10. */
const menuKey = (event: KeyboardEvent) =>
    event.key === 'ContextMenu' || (event.key === 'F10' && event.shiftKey);

/** Where a menu opened from the keys stands: below the start of `layer`. */
function below(layer: Element): At {
    const r = layer.getBoundingClientRect();
    return { clientX: r.left, clientY: r.bottom };
}

/** `open` at a trusted right click on `layer`, or the keys' menu at `layer`, the browser's own
 * menu kept away. */
function onMenu(layer: SVGGElement, open: (at: At, pointed: boolean) => void, signal: AbortSignal) {
    layer.addEventListener(
        'contextmenu',
        (event) => {
            if (!event.isTrusted) return;
            event.preventDefault();
            event.stopImmediatePropagation();
            open(event, true);
        },
        { signal },
    );
    layer.addEventListener(
        'keydown',
        (event) => {
            if (!menuKey(event)) return;
            event.preventDefault();
            event.stopImmediatePropagation();
            open(below(layer), false);
        },
        { signal },
    );
}

/** A page object's or group's menu: it is chosen first. */
export function pageObjectMenu(h: Handles, object: CanvasChoice, layer: SVGGElement) {
    const { inst } = h;
    onMenu(
        layer,
        (at, pointed) => {
            if (h.gestures.drag || !inst.kept()) return;
            const choosing = h.choose(object);
            if (pointed) layer.focus({ preventScroll: true });
            // Its menu offers the commands of the selection it then is.
            void Promise.resolve(choosing).then((chosen) => {
                if (chosen !== false) inst.ports.menu?.(at, layer);
            });
        },
        inst.signal,
    );
}

/** An object in text's menu: it opens once the object is the selection, whose commands it offers. */
export function inTextObjectMenu(inst: Installation, layer: SVGGElement, key: string) {
    onMenu(
        layer,
        (at, pointed) => {
            if ((!pointed && !inst.current()) || !inst.kept()) return;
            layer.focus({ preventScroll: true });
            void Promise.resolve(inst.ports.selectInText?.(key)).then(() => {
                if (inst.kept()) inst.ports.menu?.(at, layer);
            });
        },
        inst.signal,
    );
}
