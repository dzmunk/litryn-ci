// A free object's handle as drawn (free_handles.ts): its box, which only shows as quiet_handle.ts
// says, its grips, a line's run in place of a box, and, while a drag runs, what the drag draws.
import { addGrips, drawGrips, gripSide } from './box_grips';
import {
    draggedBox,
    draggedRun,
    vanishedBox,
    type Box,
    type FreeDrag,
    type FreeMode,
    type Grip,
} from './free_drag';
import type { Installation } from './installation';
import { lineParts, thin } from './quiet_handle';
import { setAttributes } from './svg';

export type Drag = FreeDrag & { pointer: number; x: number; y: number };
export type Handle = {
    inst: Installation;
    page: SVGSVGElement;
    story: string;
    figure: number;
    mode: FreeMode;
    layer: SVGGElement;
    box: Box;
    grips: Map<Element, Grip>;
    draw(drag?: FreeDrag): void;
    drag: Drag | null;
    /** While a drag runs: draws it, the paint following; called with nothing, puts it back. */
    preview?: (drag?: FreeDrag) => void;
};

const LABEL: Record<FreeMode, string> = {
    move: 'Object in text. Drag to move.',
    size: 'Object in text. Drag to move; drag a grip to size it, with Shift to keep its proportions, with Alt about its centre.',
    scale: 'Object in text. Drag to move; drag a grip to scale it, with Alt about its centre.',
    run: 'Line in text. Drag to move; drag an end to move it, with Shift along the line, with Alt both ends.',
};

// Its box, its grips and, while a drag runs, what the drag draws: the box moved or sized (a line
// its two ends), or the line or dot left of a box with nothing left.
export function freeHandle(
    inst: Installation,
    page: SVGSVGElement,
    story: string,
    figure: number,
    box: Box,
    mode: FreeMode,
): Handle {
    const layer = inst.svg('g'),
        rect = inst.svg('rect'),
        mark = inst.svg('path');
    layer.dataset.publishingFree = `${story} ${figure}`;
    layer.dataset.freeMode = mode;
    setAttributes(layer, {
        role: 'button',
        tabindex: '0',
        'aria-label': LABEL[mode],
        stroke: '#2254a2',
    });
    layer.style.touchAction = 'none';
    setAttributes(rect, { fill: 'transparent' });
    thin(rect);
    rect.dataset.outline = '';
    layer.style.cursor = 'move';
    // A line's run, or what is left of a box with no extent: drawn, never pressed.
    setAttributes(mark, {
        fill: 'none',
        'stroke-width': '0.03125',
        'stroke-linecap': 'square',
        'pointer-events': 'none',
    });
    mark.dataset.freeMark = '';
    layer.append(rect, mark);
    // A line has no box: a thin stroke along it shows it pointed at, and its run takes a press.
    const run = mode === 'run' ? lineParts(inst, layer, rect) : [];
    const placed = addGrips(inst, layer, `${story} ${figure}`, box, mode);
    const grips = new Map<Element, Grip>(placed);
    page.append(layer);
    inst.add(layer);
    const draw = drawer(rect, mark, placed, box, mode, run);
    draw();
    return { inst, page, story, figure, mode, layer, box, grips, draw, drag: null };
}

// What draws the handle: its box and grips as painted, or as a drag `drag` would leave them (a
// line its two ends), with the line or dot left of a box with nothing left.
function drawer(
    rect: SVGRectElement,
    mark: SVGPathElement,
    placed: [SVGRectElement, Grip][],
    box: Box,
    mode: FreeMode,
    lines: SVGPathElement[],
) {
    const square = gripSide(box, mode);
    return (drag?: FreeDrag) => {
        if (mode === 'run') {
            const run = { x1: box.x, y1: box.y, x2: box.x + box.width, y2: box.y + box.height };
            const r = drag ? draggedRun(run, drag) : run;
            const d = `M${r.x1} ${r.y1}L${r.x2} ${r.y2}`;
            for (const line of lines) line.setAttribute('d', d);
            // Its box, never shown nor pressed, still measures it.
            setAttributes(rect, {
                x: Math.min(r.x1, r.x2),
                y: Math.min(r.y1, r.y2),
                width: Math.abs(r.x2 - r.x1),
                height: Math.abs(r.y2 - r.y1),
            });
            if (drag) mark.setAttribute('d', d);
            else mark.removeAttribute('d');
            for (const [g, grip] of placed)
                setAttributes(g, {
                    x: (grip.across === 1 ? r.x1 : r.x2) - square / 2,
                    y: (grip.down === 1 ? r.y1 : r.y2) - square / 2,
                });
            return;
        }
        const b = drag ? draggedBox(box, drag, mode) : box;
        setAttributes(rect, b);
        if (drag && (drag.grip.across || drag.grip.down) && vanishedBox(b))
            mark.setAttribute('d', `M${b.x} ${b.y}L${b.x + b.width} ${b.y + b.height}`);
        else mark.removeAttribute('d');
        drawGrips(placed, b, square);
    };
}
