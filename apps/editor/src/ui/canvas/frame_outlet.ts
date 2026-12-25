// The outlet on a text frame's handle (EDITOR_APP "GUI controls", Draw next frame): pressed, or
// Enter or Space on it, it chooses the frame and draws the frame threaded after it.
import type { CanvasFrame } from '../../edits/object_change';
import { say } from '../../messages/say';
import type { Box, Handles } from './object_handles';
import { setAttributes, setStyle } from './svg';

/** The outlet of `frame`'s handle `layer`, at the middle of its box's right side; focused, its edge
 * in `focused`. */
export function outlet(
    h: Handles,
    layer: SVGGElement,
    frame: CanvasFrame,
    box: Box,
    focused: string,
) {
    const { inst } = h;
    const outlet = inst.take(layer, 'outlet', 'rect');
    const edge = (on: boolean) =>
        setAttributes(outlet, {
            stroke: on ? focused : 'currentColor',
            'stroke-width': on ? '.03' : '.01',
        });
    setAttributes(outlet, {
        x: box.x + box.width - 0.14,
        y: box.y + box.height / 2,
        width: '.14',
        height: '.14',
        fill: '#315cc7',
        role: 'button',
        tabindex: '0',
        'aria-label': 'Draw next threaded frame',
        'data-publishing-outlet': frame.id,
    });
    edge(outlet.ownerDocument.activeElement === outlet);
    setStyle(outlet, { 'outline-style': 'none' });
    outlet.addEventListener('focus', () => edge(true), { signal: inst.signal });
    outlet.addEventListener('blur', () => edge(false), { signal: inst.signal });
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
