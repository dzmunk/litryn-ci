// Display-only drag paint. A move, and a picture's resize, is a transform along the handle's local
// axes in the painted element's parent, preserving any native groups, page translation, zoom and
// clipping. A rectangle or an ellipse resized has its outlines' points moved instead
// (outline_points.ts): a transform would widen its stroke and stretch its corners.
import { paintedSource } from '../../edits/geometry';
import type { CanvasObject } from '../../edits/object_change';
import type { Box } from './free_drag';
import type { Installation } from './installation';
import { setAttributes } from './kept';
import { mappedOutline, resizedPoints, through, type OutlineShape } from './outline_points';

type Matrices = { layer: Element; group: boolean; local: DOMMatrix; back: DOMMatrix };
/** What a drag paints `shape` with from its handle's `layer`, read once for the two (at the press)
 * and kept while they stand: the handles a reading draws again mid-drag read none, and neither a
 * scroll nor a zoom changes it, the two standing on one page. */
const read = new WeakMap<Element, Matrices>();

/** Reads, at a press, what a drag of `layer` paints `shape` with (`dragPaint`). */
export function paintMatrices(layer: SVGGraphicsElement, shape: SVGGraphicsElement, group = false) {
    const known = read.get(shape);
    if (known?.layer === layer && known.group === group) return known;
    const parent = (shape.parentNode as SVGGraphicsElement).getScreenCTM()!.inverse();
    const local = DOMMatrix.fromMatrix(parent.multiply(layer.getScreenCTM()!));
    // A free object's group has its own native transform. A page leaf has none.
    // In particular a nested svg's viewport is already part of its placement.
    const original = group ? parent.multiply(shape.getScreenCTM()!) : new DOMMatrix();
    const matrices = { layer, group, local, back: local.inverse().multiply(original) };
    read.set(shape, matrices);
    return matrices;
}

/** `from`, then what takes `box` to `next`. */
const scaled = (from: DOMMatrix, box: Box, next: Box) =>
    from
        .translate(next.x, next.y)
        .scale(box.width ? next.width / box.width : 1, box.height ? next.height / box.height : 1)
        .translate(-box.x, -box.y);

type Paint = (next?: Box) => void;
export function dragPaint(
    layer: SVGGraphicsElement,
    shape: SVGGraphicsElement,
    box: Box,
    group = false,
): Paint {
    const { local, back } = paintMatrices(layer, shape, group);
    const saved = shape.style.transform;
    return (next) => {
        shape.style.transform = next ? scaled(local, box, next).multiply(back).toString() : saved;
    };
}

/** An attribute as painted, which a drag writes and puts back. */
const drawn = (element: Element, name: string) => ({ element, was: element.getAttribute(name) });

/** Paints a rectangle or an ellipse `shape`, its outlines `marks`: `moves` draw it elsewhere, and
 * another size moves the outlines' points, those of the clip an inside or outside stroke is drawn
 * through, and the gradients that span them. `space` maps the marks' own space to the box's. */
export function outlinePaint(
    shape: OutlineShape,
    marks: readonly SVGElement[],
    space: DOMMatrix,
    box: Box,
    moves: readonly Paint[],
): Paint {
    const named = (mark: SVGElement, name: string) => {
        const id = /^url\(#(.+)\)$/.exec(mark.getAttribute(name) ?? '')?.[1];
        return id ? mark.ownerSVGElement?.querySelector(`[id="${CSS.escape(id)}"]`) : null;
    };
    const clips = marks.map((m) => named(m, 'clip-path')?.firstElementChild);
    const outlines = [...marks, ...clips].flatMap((e) => (e ? [drawn(e, 'd')] : []));
    const gradients = marks
        .flatMap((m) => [named(m, 'fill'), named(m, 'stroke')])
        .flatMap((e) => (e ? [drawn(e, 'gradientTransform')] : []));
    const { a, b, c, d, e, f } = space;
    const inBox = marks.map((m) =>
        mappedOutline(m.getAttribute('d') ?? '', (x, y) => [a * x + c * y + e, b * x + d * y + f]),
    );
    return (next) => {
        const sized = next && (next.width !== box.width || next.height !== box.height);
        for (const move of moves) move(sized ? undefined : next);
        const at = sized && through(space, resizedPoints(shape, inBox, box, next));
        for (const { element, was } of outlines)
            setAttributes(element, { d: at ? mappedOutline(was ?? '', at) : was });
        const spread = sized && scaled(space.inverse(), box, next).multiply(space);
        for (const { element, was } of gradients)
            setAttributes(element, {
                gradientTransform: spread ? `${spread.toString()} ${was ?? ''}`.trim() : was,
            });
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
    const moves = marks.map((m) => dragPaint(layer, m, box));
    const shape = 'shape' in object ? object.shape : null;
    if (!marks[0] || (shape !== 'rectangle' && shape !== 'ellipse')) return moves;
    return [outlinePaint(shape, marks, paintMatrices(layer, marks[0]).back, box, moves)];
}

// Resolve the paint once, at the press (`ready`) before the press draws anything, else on the first
// move. Merely opening a document or selecting an object does not scan the paint or read layout.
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
    function ready() {
        if (paint) return paint;
        inst.signal.addEventListener('abort', reset, { once: true });
        return (paint = pagePaint(inst, object, layer, box));
    }
    const moved = (next?: Box) => {
        if (!next) return reset();
        for (const mark of ready()) mark(next);
    };
    return Object.assign(moved, { ready });
}
