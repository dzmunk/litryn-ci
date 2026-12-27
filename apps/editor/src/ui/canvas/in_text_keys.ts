// An object in text's keys on its focused handle, whatever tool drew it (EDITOR_APP "Objects in
// text"): Delete removes it, Enter and Space choose it, the Menu key or Shift+F10 open its menu as a
// right click does (object_menu_keys.ts), the arrows move a free one by a sixty-fourth of an inch
// (Shift an eighth) and Alt with them sizes it from its bottom right, one Undo step each
// (arrow_keys.ts), and Escape gives the text its caret back. Delete on one a call made (`made`)
// says where it changes instead.
import { say } from '../../messages/say';
import { arrowOf } from './arrow_keys';
import { inTextObjectMenu } from './object_menu_keys';
import type { Arrow, Installation } from './installation';

/** A free object's arrow (free_handles.ts). */
type Nudge = (arrow: Arrow) => unknown;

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
            const arrow = arrowOf(event);
            if (arrow && typeof nudge === 'function') {
                event.preventDefault();
                event.stopPropagation();
                nudge(arrow);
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
