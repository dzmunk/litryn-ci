// An object in text's keys on its focused handle, whatever tool drew it (EDITOR_APP "Objects in
// text"): Delete removes it, Enter and Space choose it, the Menu key or Shift+F10 open its menu as a
// right click does (object_menu_keys.ts), the arrows move a free one by a sixty-fourth of an inch
// (Shift an eighth) and Alt with them sizes it from its bottom right, one Undo step each, and Escape
// gives the text its caret back. Delete on one a call made (`made`) says where it changes instead.
import { STEPS } from '../../edits/geometry';
import { say } from '../../messages/say';
import { inTextObjectMenu } from './object_menu_keys';
import type { Installation } from './installation';

const ARROWS = ['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'];

/** A free object's nudge: the grip word (free_drag.ts `dragWord`) and the steps across and down. */
type Nudge = (grip: number, dx: number, dy: number) => void;

export function objectKeys(
    inst: Installation,
    layer: SVGGElement,
    key: string,
    nudge?: Nudge | 'made',
) {
    inTextObjectMenu(inst, layer, key);
    layer.addEventListener(
        'keydown',
        (event) => {
            if (!event.isTrusted || event.isComposing || event.ctrlKey || event.metaKey) return;
            const arrow = ARROWS.indexOf(event.key);
            if (arrow >= 0 && typeof nudge === 'function') {
                event.preventDefault();
                event.stopPropagation();
                const step = event.shiftKey ? STEPS / 8 : STEPS / 64;
                const dx = arrow === 0 ? -step : arrow === 1 ? step : 0;
                const dy = arrow === 2 ? -step : arrow === 3 ? step : 0;
                // Alt holds the bottom right corner: across 2 and down 2 (free_drag.ts).
                nudge(event.altKey ? 2 | (2 << 2) : 0, dx, dy);
                return;
            }
            if (event.key === 'Escape') {
                event.preventDefault();
                event.stopPropagation();
                // The page's text takes the keyboard at once; keys typed there wait for the caret.
                layer.blur();
                const p = inst.context.root.defaultView?.litrynPreview;
                p?.focusInput(p.publication);
                inst.ports.leaveInText?.(key);
                return;
            }
            const remove = event.key === 'Delete' || event.key === 'Backspace';
            if (!inst.current() || (!remove && event.key !== 'Enter' && event.key !== ' ')) return;
            event.preventDefault();
            event.stopPropagation();
            if (event.repeat) return;
            if (remove && nudge === 'made') inst.report(say('canvas.made-object'));
            else if (remove) inst.ports.deleteInText?.(key);
            else inst.ports.selectInText?.(key);
        },
        { signal: inst.signal },
    );
}
