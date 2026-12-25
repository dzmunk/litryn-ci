// Both page objects and objects in text use the same local box and compass grips.
import { pageDragPaint } from './drag_paint';
import { boxMode, type BoxDrag } from '../../edits/box_resize';
import type { CanvasObject } from '../../edits/object_change';
import { objectKey } from '../../edits/geometry';
import { draggedBox, gripsOf, type Box, type FreeMode, type Grip } from './free_drag';
import type { Installation } from './installation';
import { setAttributes, setStyle } from './svg';

// A grip's side: a tenth of an inch, less on a small box, so that a quarter of the way in from
// each corner the box itself stays to be pressed.
export const gripSide = (box: Box, mode: FreeMode) => {
    const extent =
        mode === 'run' ? Math.max(box.width, box.height) : Math.min(box.width, box.height);
    return Math.min(0.1, Math.max(0.03, extent / 4));
};

// The grips of a box in `mode`, asked for in `layer`, the box's corner `corner` its bottom right
// one: a side too short for three grips takes none at its middle, so its box stays to be pressed.
export function addGrips(
    inst: Installation,
    layer: SVGGElement,
    key: string,
    box: Box,
    mode: FreeMode,
    corner?: SVGRectElement,
) {
    const square = gripSide(box, mode);
    const placed: [SVGRectElement, Grip][] = [];
    const shown = gripsOf(mode).filter(
        (g) => (g.across || box.width >= 3 * square) && (g.down || box.height >= 3 * square),
    );
    for (const grip of shown) {
        const g =
            grip.name === 'se' && corner ? corner : inst.take(layer, `grip/${grip.name}`, 'rect');
        setAttributes(g, {
            width: String(square),
            height: String(square),
            fill: '#fff',
            stroke: 'currentColor',
            'stroke-width': '.015625',
            'data-grip': grip.name,
            // The bottom right corner, as every resizable object's handle names it.
            'data-publishing-resize': grip.name === 'se' ? key : null,
        });
        setStyle(g, { cursor: grip.cursor });
        placed.push([g, grip]);
    }
    return placed;
}

export function drawGrips(placed: [SVGRectElement, Grip][], b: Box, square: number) {
    const at = (side: number, start: number, extent: number) => start + (extent * side) / 2;
    // Grips stand at its corners and the middles of its sides, as drawn the right way round.
    for (const [g, grip] of placed) {
        const across = grip.across === 1 ? 0 : grip.across === 2 ? 2 : 1,
            down = grip.down === 1 ? 0 : grip.down === 2 ? 2 : 1;
        setAttributes(g, {
            x: at(across, b.x, b.width) - square / 2,
            y: at(down, b.y, b.height) - square / 2,
        });
    }
}

// Keep the ordinary lower-right corner on unselected objects. Only the current
// selection has the other seven handles, even on a page with many objects.
export function pageGrips(
    inst: Installation,
    object: CanvasObject,
    layer: SVGGElement,
    box: Box,
    rect: SVGRectElement,
    corner: SVGRectElement,
) {
    const mode = boxMode(inst.context.graph, object);
    if (!mode) return null;
    const placed = addGrips(inst, layer, objectKey(object), box, mode, corner);
    const square = gripSide(box, mode);
    const paint = pageDragPaint(inst, object, layer, box);
    function draw(drag?: BoxDrag) {
        const { x, y, width, height } = drag ? draggedBox(box, drag, mode!) : box;
        paint(drag && (drag.dx || drag.dy) ? { x, y, width, height } : undefined);
        setAttributes(rect, { x, y, width, height });
        drawGrips(placed, { x, y, width, height }, square);
    }
    draw();
    return {
        draw,
        grips: new Map<EventTarget, Grip>(placed),
        remove() {
            paint();
            for (const [g] of placed) if (g !== corner) g.remove();
            setAttributes(corner, {
                'data-grip': null,
                x: box.x + box.width - 0.05,
                y: box.y + box.height - 0.05,
                width: '.1',
                height: '.1',
            });
        },
    };
}
