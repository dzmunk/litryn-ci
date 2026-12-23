// The outlet on a text frame's handle (EDITOR_APP "GUI controls", Draw next frame): pressed, or
// Enter or Space on it, it chooses the frame and draws the frame threaded after it.
import type { CanvasFrame } from '../../edits/object_change';
import { say } from '../../messages/say';
import type { Box, Handles } from './object_handles';
import { setAttributes } from './svg';

/** The outlet of `frame`'s handle, at the middle of its box's right side; focused, its edge in
 * `focused`. */
export function outlet(h: Handles, frame: CanvasFrame, box: Box, focused: string) {
    const { inst } = h;
    const outlet = inst.svg('rect');
    setAttributes(outlet, {
        x: box.x + box.width - 0.14,
        y: box.y + box.height / 2,
        width: '.14',
        height: '.14',
        fill: '#315cc7',
        'stroke-width': '.01',
        role: 'button',
        tabindex: '0',
        'aria-label': 'Draw next threaded frame',
    });
    outlet.dataset.publishingOutlet = frame.id;
    outlet.style.outline = 'none';
    outlet.addEventListener('focus', () =>
        setAttributes(outlet, { stroke: focused, 'stroke-width': '.03' }),
    );
    outlet.addEventListener('blur', () => outlet.setAttribute('stroke-width', '.01'));
    const thread = () => {
        h.choose(frame);
        inst.ports.action?.('thread', frame, inst.context);
    };
    outlet.addEventListener(
        'pointerdown',
        (event) => {
            event.preventDefault();
            event.stopImmediatePropagation();
            if (!event.isTrusted) return;
            if (inst.current()) thread();
            else inst.report(say('editor.still-updating'));
        },
        { capture: true, signal: inst.signal },
    );
    outlet.addEventListener(
        'keydown',
        (event) => {
            if (!event.isTrusted || !['Enter', ' '].includes(event.key) || !inst.current()) return;
            event.preventDefault();
            event.stopImmediatePropagation();
            thread();
        },
        { signal: inst.signal },
    );
    return outlet;
}
