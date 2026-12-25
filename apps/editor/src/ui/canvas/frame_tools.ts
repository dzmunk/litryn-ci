// The frame mode's tools, one part the canvas fetches when the page first shows its objects
// (overlay.ts): the select tool's handles, the free shapes' and in-text objects' handles, which the
// Text tool draws too, and the drawing tools, ready by the time one is chosen.
import type { Gestures, Installation } from './installation';
import { installFreeHandles } from './free_handles';
import { installInTextHandles } from './in_text_handles';
import { installHandles } from './object_handles';

export { installHandles };
export { installDrawTool } from './draw_tool';
export { installFreeHandles, installInTextHandles };

/** The handles of the objects in text the pages paint, Select's or with `reach` the Text tool's,
 * standing in while a publication's graph is read: a press on one waits for it (`inst` is never
 * current). */
export function installInTextStandIns(inst: Installation, gestures: Gestures, reach: boolean) {
    installFreeHandles(inst, gestures, reach);
    installInTextHandles(inst, gestures, reach);
}

/** The Text tool's reach to shapes and pictures, on the page and in text: their handles, pressed
 * on their paint; what draws the page's chosen one chosen, or null when a page is not drawn. */
export function installReach(inst: Installation, gestures: Gestures) {
    // The Text tool shows chosen only what is chosen with it; Select's choice, kept meanwhile,
    // comes back with Select where the Text tool chose nothing.
    const [held, shown] = [gestures.selected, inst.context.selected ?? ''];
    gestures.selected = shown;
    const back = () => void (gestures.selected === shown && (gestures.selected = held));
    inst.signal.addEventListener('abort', back, { once: true });
    const handles = installHandles(inst, gestures, true);
    installFreeHandles(inst, gestures, true);
    installInTextHandles(inst, gestures, true);
    delete gestures.focusFree;
    return handles?.follow;
}
