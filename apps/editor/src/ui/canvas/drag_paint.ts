// Display-only drag transforms. Use the handle's local axes in the painted element's
// parent, preserving any native groups, page translation, zoom and clipping.
import { paintedSource } from '../../edits/geometry';
import type { CanvasObject } from '../../edits/object_change';
import type { Box } from './free_drag';
import type { Installation } from './installation';

export function dragPaint(
    layer: SVGGraphicsElement,
    shape: SVGGraphicsElement,
    box: Box,
    group = false,
) {
    const parent = (shape.parentNode as SVGGraphicsElement).getScreenCTM()!.inverse();
    const local = DOMMatrix.fromMatrix(parent.multiply(layer.getScreenCTM()!));
    // A free object's group has its own native transform. A page leaf has none.
    // In particular a nested svg's viewport is already part of its placement.
    const original = group ? parent.multiply(shape.getScreenCTM()!) : new DOMMatrix();
    const back = local.inverse().multiply(original);
    const saved = shape.style.transform;
    return (next?: Box) => {
        if (!next) {
            shape.style.transform = saved;
            return;
        }
        shape.style.transform = local
            .translate(next.x, next.y)
            .scale(
                box.width ? next.width / box.width : 1,
                box.height ? next.height / box.height : 1,
            )
            .translate(-box.x, -box.y)
            .multiply(back)
            .toString();
    };
}

function pagePaint(inst: Installation, object: CanvasObject, layer: SVGGElement, box: Box) {
    const graph = inst.context.graph;
    if ('story' in object) return [];
    const image = 'digest' in object;
    const source = image
        ? paintedSource(graph, 'image', graph.images.indexOf(object))
        : paintedSource(graph, 'graphic', graph.graphics.indexOf(object));
    if (source === null) return [];
    const selector = image
        ? `svg[data-image^="1 ${source} "]`
        : `path[data-graphic^="1 ${source} "]`;
    const marks = [...inst.pages[object.page]!.querySelectorAll<SVGGraphicsElement>(selector)];
    if (image && marks.length !== 1) return [];
    if (marks.some((m) => m.hasAttribute('transform') || m.style.transform)) return [];
    return marks.map((m) => dragPaint(layer, m, box));
}

// Resolve the paint once on the first move. Merely opening a document or
// selecting an object does not scan the paint or force a layout.
export function pageDragPaint(
    inst: Installation,
    object: CanvasObject,
    layer: SVGGElement,
    box: Box,
) {
    let paint: ReturnType<typeof pagePaint> | undefined;
    function reset() {
        if (!paint) return;
        for (const mark of paint) mark();
        paint = undefined;
        inst.signal.removeEventListener('abort', reset);
    }
    return (next?: Box) => {
        if (!next) return reset();
        if (!paint) {
            paint = pagePaint(inst, object, layer, box);
            inst.signal.addEventListener('abort', reset, { once: true });
        }
        for (const mark of paint) mark(next);
    };
}
