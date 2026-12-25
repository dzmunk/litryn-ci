// The chosen object's text wrap, for what shows it (Properties, the toolbar). While the object's
// next reading is on its way what was read last stands, in use: a field keeps the keyboard and what
// is typed in it, and a write names the object it showed, which its command checks. A reading
// without the object, another choice or another document ends that.
import { type TextWrap, wrapReading } from '../../commands/text_wrap';
import type { UiContext } from '../shell/context';

/** `render` is given the wrap to show, null for none, and whether it is another object's than the
 * one before. Returns what ends it. */
export function watchWrap(
    ui: UiContext,
    render: (wrap: TextWrap | null, another: boolean) => void,
) {
    let shown = '';
    return ui.store.watch(
        wrapReading,
        ({ wrap, object, waiting }) => {
            if (!wrap && waiting && object === shown) return;
            const another = object !== shown;
            shown = wrap ? object : '';
            render(wrap, another);
        },
        (a, b) => JSON.stringify(a) === JSON.stringify(b),
    );
}
