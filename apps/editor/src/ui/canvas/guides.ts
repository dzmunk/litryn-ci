// Screen-only guides: frame outlines and the baseline grid. They are no hit surface
// and grant no editing authority (native text hit testing owns clicks, also in an empty frame);
// they never enter source, proof paint or caret authority.
import { frameTextStates, matrixAttribute, objectKey, worldOf } from '../../edits/geometry';
import type { CanvasFrame } from '../../edits/object_change';
import type { Installation } from './installation';
import { nearPage } from './near_pages';
import { inchesOf, setAttributes, setStyle } from './svg';

/** The layer `key` on page `page` over the object of node `node`, under its matrix. */
function guideLayer(inst: Installation, page: SVGSVGElement, key: string, node: number | null) {
    const layer = inst.take(page, key, 'g');
    const world = worldOf(inst.context.graph, node);
    setAttributes(layer, {
        'aria-hidden': 'true',
        'pointer-events': 'none',
        transform: world ? matrixAttribute(world) : null,
    });
    return layer;
}

/** A frame's own key among the layers drawn over frames, its index where it has none. */
const frameKey = (frame: CanvasFrame, index: number) => objectKey(frame) || String(index);

// Where a frame refused visual text paints, a click says why instead of placing a caret
// somewhere else.
function refusing(inst: Installation, rect: SVGRectElement, frame: CanvasFrame) {
    setAttributes(rect, { 'pointer-events': 'all' });
    setStyle(rect, { cursor: 'not-allowed' });
    rect.addEventListener(
        'pointerdown',
        (event) => {
            event.preventDefault();
            event.stopImmediatePropagation();
            if (event.isTrusted) inst.ports.refusedText?.(frame, inst.context);
        },
        { capture: true, signal: inst.signal },
    );
}

/** Every authored frame's outline on the pages drawn over (near_pages.ts), dashed. */
export function frameGuides(inst: Installation) {
    const graph = inst.context.graph;
    const refused = new Set(
        frameTextStates(graph)
            .filter((state) => state.state === 'refused')
            .map((state) => state.id),
    );
    for (const [index, frame] of graph.frames.entries()) {
        const page = nearPage(inst, frame.page);
        if (frame.generated || !page) continue;
        const layer = guideLayer(inst, page, `guide/${frameKey(frame, index)}`, frame.node);
        setAttributes(layer, { 'data-publishing-guide': frame.id });
        const rect = inst.take(layer, 'edge', 'rect');
        const [x, y, width, height] = frame.lengths.slice(0, 4).map((q) => String(inchesOf(q)));
        setAttributes(rect, {
            x: x!,
            y: y!,
            width: width!,
            height: height!,
            fill: 'none',
            stroke: '#7c91b0',
            'stroke-width': '.0104167',
            'stroke-dasharray': '.04 .03',
        });
        if (refused.has(frame.id)) refusing(inst, rect, frame);
    }
}

// A frame's grid lines as one path: down from its columns' top (after its inset), the first
// `start` below it, `increment` apart, across its inset box, in the frame's own coordinates.
function frameGridPath(frame: CanvasFrame, start: number, increment: number) {
    const [above, right, below, leading] = frame.lengths.slice(4, 8).map(inchesOf);
    const left = inchesOf(frame.lengths[0]!) + Number(frame.frameShape?.offset[0] ?? 0) / 2 ** 32,
        top = inchesOf(frame.lengths[1]!) + Number(frame.frameShape?.offset[1] ?? 0) / 2 ** 32;
    const x0 = left + leading!,
        x1 = left + inchesOf(frame.lengths[2]!) - right!,
        y0 = top + above! + start,
        y1 = top + inchesOf(frame.lengths[3]!) - below!;
    if (!(x1 > x0) || !(increment > 0)) return '';
    let d = '';
    for (let k = 0, y = y0; y <= y1 + 1e-9; y = y0 + ++k * increment) d += `M${x0} ${y}H${x1}`;
    return d;
}

/** The document's baseline grid as screen-only lines down every frame of the pages drawn over
 * (near_pages.ts), from `baseline-grid` and `baseline-grid-start`. A frame on a path sets one
 * line along it and has none. Composition, not this, stands lines on the grid. */
export function baselineGrid(inst: Installation) {
    const { graph } = inst.context;
    const grid = graph.baselineGrid;
    if (!grid || grid.increment.numerator === '0') return;
    const increment = inchesOf(grid.increment),
        start = inchesOf(grid.start);
    for (const [index, frame] of graph.frames.entries()) {
        const page = nearPage(inst, frame.page);
        const kind = frame.frameShape?.kind;
        if (!page || kind === 'along' || kind === 'along-other') continue;
        const d = frameGridPath(frame, start, increment);
        if (!d) continue;
        const layer = guideLayer(inst, page, `grid/${frameKey(frame, index)}`, frame.node);
        setAttributes(layer, { 'data-baseline-grid': frame.id || String(frame.page) });
        setAttributes(inst.take(layer, 'lines', 'path'), {
            d,
            fill: 'none',
            stroke: '#2aa3c9',
            'stroke-opacity': '.55',
            'stroke-width': '.0052083',
        });
    }
}
