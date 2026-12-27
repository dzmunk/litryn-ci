// What opens over the page against a control: a menu or a popover, a fixed box (menu.css). It
// stands under its control, or over it where the window has more room above, inside the window at
// every width, and follows the control while it is open as anything scrolls or the window changes
// size. So no container clips it, and opening it changes no layout (a toolbar fits its controls to
// its width, and would move the control away).
import { standsOpen } from './stands_open';

/** Places the open `box` against `control`: under it, or over it where the window has more room
 * above and the box does not fit below, within the window and no higher than the room on its side.
 * Measured from where it stands at the window's corner, so an ancestor that holds fixed boxes (a
 * transform) does not move it. */
function place(box: HTMLElement, control: HTMLElement) {
    Object.assign(box.style, { top: '0px', left: '0px', maxHeight: '' });
    const origin = box.getBoundingClientRect();
    const at = control.getBoundingClientRect();
    const gap = parseFloat(getComputedStyle(box).getPropertyValue('--s-1')) || 0;
    const below = innerHeight - at.bottom - gap;
    const above = at.top - gap;
    const down = origin.height <= below || below >= above;
    const room = Math.max(0, down ? below : above);
    const top = down ? at.bottom + gap : at.top - gap - Math.min(origin.height, room);
    const left = Math.max(0, Math.min(at.left, innerWidth - origin.width));
    Object.assign(box.style, {
        top: `${top - origin.top}px`,
        left: `${left - origin.left}px`,
        maxHeight: `${room}px`,
    });
}

/** Stands the open `box` against `control`, a part of `root`, until what is returned is aborted;
 * `close` is asked for as the person turns to something else (stands_open.ts). */
export function standAt(
    box: HTMLElement,
    control: HTMLElement,
    root: HTMLElement,
    close: () => void,
) {
    const held = standsOpen(box, root, close);
    const on = { capture: true, signal: held.signal };
    const stand = () => place(box, control);
    stand();
    document.addEventListener(
        'scroll',
        (event) => box.contains(event.target as Node) || stand(),
        on,
    );
    addEventListener('resize', stand, on);
    return held;
}
