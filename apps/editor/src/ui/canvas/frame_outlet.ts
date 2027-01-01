// The outlet of the chosen text frame (EDITOR_APP "GUI controls", Draw next frame): pressed, or
// Enter or Space on it, it draws the frame threaded after it. It stands past the frame's right side,
// at its foot, where the text goes on, and covers none of its text.
import { worldOf } from '../../edits/geometry';
import type { CanvasFrame } from '../../edits/object_change';
import { say } from '../../messages/say';
import type { Installation } from './installation';
import type { Box } from './object_box';
import type { Handles } from './object_handles';
import { pageSize, setAttributes, setStyle } from './svg';

const SIDE = 0.14;
/** From the frame's edge, which the outer half of its grips stands past. */
const CLEAR = 0.07;

/** The outlet's top left corner, in the units of the box `box` that `frame`'s handle draws: past
 * its right side, or in its own bottom right corner where the page ends before that, as the page
 * beside it, or the window's edge, would cover it there. */
function outletAt({ inst }: Handles, frame: CanvasFrame, box: Box) {
    const { graph } = inst.context;
    const page = pageSize(graph, frame.page, inst.pages[frame.page]!);
    const world = worldOf(graph, frame.node) ?? { a: 1, b: 0, c: 0, d: 1, e: 0, f: 0 };
    const right = box.x + box.shift[0]! + box.width,
        y = box.y + box.shift[1]! + box.height - SIDE;
    const onPage = ([dx, dy]: number[]) => {
        const [u, v] = [right + CLEAR + dx!, y + dy!];
        const across = world.a * u + world.c * v + world.e,
            down = world.b * u + world.d * v + world.f;
        return across >= 0 && across <= page.width && down >= 0 && down <= page.height;
    };
    const corners = [
        [0, 0],
        [SIDE, 0],
        [0, SIDE],
        [SIDE, SIDE],
    ];
    if (corners.every(onPage)) return { x: right + CLEAR, y };
    return { x: right - CLEAR - SIDE, y: y - CLEAR };
}

/** Runs `thread` for a press on `outlet`, and for Enter or Space on it, while `inst` is current. */
function pressed(outlet: SVGRectElement, inst: Installation, thread: () => void) {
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
}

/** The outlet of `frame`, chosen, on its handle `layer`, a square with an arrow; focused, its edge
 * in `focused`. None where the canvas draws no threads. */
export function outlet(
    h: Handles,
    layer: SVGGElement,
    frame: CanvasFrame,
    box: Box,
    focused: string,
) {
    const { inst } = h;
    if (!inst.ports.action) return null;
    const square = inst.take(layer, 'outlet', 'rect'),
        arrow = inst.take(layer, 'outlet/arrow', 'path');
    const { x, y } = outletAt(h, frame, box);
    const edge = (on: boolean) =>
        setAttributes(square, {
            stroke: on ? focused : 'currentColor',
            'stroke-width': on ? '.03' : '.01',
        });
    setAttributes(square, {
        x,
        y,
        width: SIDE,
        height: SIDE,
        fill: '#315cc7',
        role: 'button',
        tabindex: '0',
        'aria-label': 'Draw next threaded frame',
        'data-publishing-outlet': frame.id,
    });
    setAttributes(arrow, {
        d: `M${x + 0.03} ${y + SIDE / 2}h.08m-.035 -.035l.035 .035l-.035 .035`,
        fill: 'none',
        stroke: '#fff',
        'stroke-width': '.014',
        'pointer-events': 'none',
        'aria-hidden': 'true',
    });
    edge(square.ownerDocument.activeElement === square);
    setStyle(square, { cursor: 'pointer', 'outline-style': 'none' });
    square.addEventListener('focus', () => edge(true), { signal: inst.signal });
    square.addEventListener('blur', () => edge(false), { signal: inst.signal });
    pressed(square, inst, () => inst.ports.action?.('thread', frame, inst.context));
    const parts = [square, arrow];
    return {
        /** Shown, but while a drag moves or resizes the frame it stands by. */
        show(on: boolean) {
            for (const part of parts) setAttributes(part, { visibility: on ? null : 'hidden' });
        },
        remove() {
            for (const part of parts) part.remove();
        },
    };
}
