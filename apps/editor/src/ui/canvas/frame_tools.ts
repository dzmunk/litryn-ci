// The frame mode's tools, one part the canvas fetches when the page first shows its objects
// (overlay.ts): the select tool's handles, the free shapes' and in-text objects' handles, which the
// Text tool draws too, and the drawing tools, ready by the time one is chosen.
import type { Gestures, Installation } from './installation';
import { installFreeHandles } from './free_handles';
import { installInTextHandles } from './in_text_handles';
import { installHandles } from './object_handles';

export { installHandles };
export { takeArrows } from './arrow_keys';
export { installDrawTool } from './draw_tool';
export { onHandle } from './placed_press';
export { installFreeHandles, installInTextHandles };

/** The handles standing in while a publication's graph is read, Select's or with `reach` the Text
 * tool's: those of the objects in text the pages paint, and those of the page's objects on the
 * pages that stand as the graph drew them (`inst.standIn`). A press on one waits for that graph's
 * installation, which takes it (`inst` is never current). */
export function installStandIns(inst: Installation, gestures: Gestures, reach: boolean) {
    if (reach) return void installReach(inst, gestures);
    installHandles(inst, gestures);
    installFreeHandles(inst, gestures);
    installInTextHandles(inst, gestures);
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
