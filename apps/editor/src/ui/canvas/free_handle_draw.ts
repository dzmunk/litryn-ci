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
import { lineParts, paintHits, thin } from './quiet_handle';
import { setAttributes, setStyle } from './svg';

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
// its two ends), or the line or dot left of a box with nothing left. Reached from the Text tool
// (`reach`, its paint), an object not chosen takes a press on its paint alone.
export function freeHandle(
    inst: Installation,
    page: SVGSVGElement,
    story: string,
    figure: number,
    box: Box,
    mode: FreeMode,
    reach: SVGGElement | null,
): Handle {
    const layer = inst.take(page, `free/${story} ${figure}`, 'g');
    setAttributes(layer, {
        'data-publishing-free': `${story} ${figure}`,
        'data-free-mode': mode,
        role: 'button',
        tabindex: '0',
        'aria-label': LABEL[mode],
        color: '#2254a2',
    });
    setStyle(layer, { 'touch-action': 'none' });
    // A line's run takes the press as it is.
    const hits = reach && mode !== 'run' ? paintHits(inst, layer, [reach]) : null;
    setAttributes(layer, {
        'data-reach': !reach ? null : hits || mode === 'run' ? 'paint' : 'box',
    });
    const rect = inst.take(layer, 'box', 'rect');
    setAttributes(rect, { fill: 'transparent', stroke: 'currentColor', 'data-outline': '' });
    thin(rect);
    // A line has no box: a thin stroke along it shows it pointed at, and its run takes a press.
    const run = mode === 'run' ? lineParts(inst, layer, rect) : [];
    // A line's run, or what is left of a box with no extent: drawn, never pressed.
    const mark = inst.take(layer, 'mark', 'path');
    setAttributes(mark, {
        fill: 'none',
        stroke: 'currentColor',
        'stroke-width': '0.03125',
        'stroke-linecap': 'square',
        'pointer-events': 'none',
        'data-free-mark': '',
    });
    const placed = addGrips(inst, layer, `${story} ${figure}`, box, mode);
    const grips = new Map<Element, Grip>(placed);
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
            for (const line of lines) setAttributes(line, { d });
            // Its box, never shown nor pressed, still measures it.
            setAttributes(rect, {
                x: Math.min(r.x1, r.x2),
                y: Math.min(r.y1, r.y2),
                width: Math.abs(r.x2 - r.x1),
                height: Math.abs(r.y2 - r.y1),
            });
            setAttributes(mark, { d: drag ? d : null });
            for (const [g, grip] of placed)
                setAttributes(g, {
                    x: (grip.across === 1 ? r.x1 : r.x2) - square / 2,
                    y: (grip.down === 1 ? r.y1 : r.y2) - square / 2,
                });
            return;
        }
        const b = drag ? draggedBox(box, drag, mode) : box;
        setAttributes(rect, b);
        const vanished = drag && (drag.grip.across || drag.grip.down) && vanishedBox(b);
        setAttributes(mark, {
            d: vanished ? `M${b.x} ${b.y}L${b.x + b.width} ${b.y + b.height}` : null,
        });
        drawGrips(placed, b, square);
    };
}
