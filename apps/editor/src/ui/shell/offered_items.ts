// What a right click's menu offers of a menu's items.
import type { MenuItem } from '../kit/menu';

/** Only what the object selected takes, as a right click's menu offers it: an item it cannot take
 * now (the Object menu shows it disabled, saying why) is left out unless it says why itself or
 * `keepDisabled` (the text menu keeps its formats in view, disabled until text is selected), and so
 * is a separator with nothing on one side. */
export function offered(items: MenuItem[], keepDisabled = false): MenuItem[] {
    const out: MenuItem[] = [];
    let gap = false;
    for (const i of items) {
        if (i === 'separator') gap = out.length > 0;
        else if ('note' in i || (!i.hidden && (keepDisabled || !i.disabled || i.says))) {
            if (gap) out.push('separator');
            out.push(i);
            gap = false;
        }
    }
    return out;
}
