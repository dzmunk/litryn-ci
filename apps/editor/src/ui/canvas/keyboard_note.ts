// Which of the canvas's handles has the keyboard (EDITOR_APP "Handles drawn again"), noted as each
// sync of the canvas begins (`noteKeyboard`), before anything it drew is removed, so that a handle
// whose layer then goes (its page drawn anew by a publication, the canvas drawn again or stood in
// while a graph is read) has the keyboard again once an installation draws its object's handle anew
// (`followKeyboard`). The note goes once its handle stands without the keyboard (gone to anything
// else on the page or outside the page frame, which then forgets what had it, or to nothing), and
// with a press on anything but that object's handle after its layer went (`notePress`, told every
// press on the page). It reads no focus event, which a page without the system's focus is never
// sent.
import type { Gestures } from './installation';

const HANDLES = '[data-publishing-object], [data-publishing-free], [data-publishing-in-text]';

/** The handle `target` is: its object's key, and whether that object stands in text. */
function handleOf(target: EventTarget | null) {
    const set = (target as unknown as HTMLOrSVGElement | null)?.dataset;
    const text = set?.publishingFree ?? set?.publishingInText;
    if (text) return { key: text, text: true };
    return set?.publishingObject ? { key: set.publishingObject, text: false } : undefined;
}

/** Whether `layer` stands in a page frame still shown. */
const standing = (layer?: Element) => !!layer?.isConnected && !!layer.ownerDocument.defaultView;

/** Notes which handle of `root`, the page frame the canvas stands on, has the keyboard: the one
 * focused; with none, the one noted stays, by its key alone, once its layer has gone. */
export function noteKeyboard(gestures: Gestures, root: Document | undefined) {
    if (!root) return;
    const focused = root.activeElement;
    const handle = handleOf(focused);
    const noted = gestures.keyboard;
    if (handle) gestures.keyboard = { ...handle, layer: focused! };
    else if (standing(noted?.layer)) delete gestures.keyboard;
    else if (noted?.layer) gestures.keyboard = { key: noted.key, text: noted.text };
}

/** Asks the installation about to draw to give the handle noted the keyboard again: the select
 * tool's handles take an object's (`focusFrame`), an object in text's its own (`focusFree`). */
export function followKeyboard(gestures: Gestures) {
    const { keyboard } = gestures;
    if (keyboard?.text) gestures.focusFree ??= keyboard.key;
    else if (keyboard) gestures.focusFrame ||= keyboard.key;
}

/** A press on the page, told before anything drawn over it takes it: while the handle noted is
 * gone, one on anything but its object's handle drawn anew gives the note up. */
export function notePress(gestures: Gestures, event: Event) {
    const noted = gestures.keyboard;
    if (!noted || standing(noted.layer)) return;
    const on = (event.target as Element | null)?.closest?.(HANDLES) ?? null;
    if (handleOf(on)?.key !== noted.key) delete gestures.keyboard;
}
