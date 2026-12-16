// Screen-only guides: frame outlines, inch rulers and the baseline grid. They are no hit surface
// and grant no editing authority (native text hit testing owns clicks, also in an empty frame);
// they never enter source, proof paint or caret authority.
import { frameTextStates, matrixAttribute, worldOf } from '../../edits/geometry';
import type { CanvasFrame } from '../../edits/object_change';
import type { PublishingState } from '../../protocol';
import type { Installation } from './installation';
import { inchesOf, setAttributes, svgFactory, type SvgFactory } from './svg';

function guideLayer(svg: SvgFactory, graph: PublishingState, node: number | null) {
    const layer = svg('g');
    setAttributes(layer, { 'aria-hidden': 'true', 'pointer-events': 'none' });
    const world = worldOf(graph, node);
    if (world) layer.setAttribute('transform', matrixAttribute(world));
    return layer;
}

// Where a frame refused visual text paints, a click says why instead of placing a caret
// somewhere else.
function refusing(inst: Installation, rect: SVGRectElement, frame: CanvasFrame) {
    rect.setAttribute('pointer-events', 'all');
    rect.style.cursor = 'not-allowed';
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

/** Every authored frame's outline, dashed. */
export function frameGuides(inst: Installation) {
    const graph = inst.context.graph;
    const refused = new Set(
        frameTextStates(graph)
            .filter((state) => state.state === 'refused')
            .map((state) => state.id),
    );
    for (const frame of graph.frames) {
        const page = inst.pages[frame.page];
        if (frame.generated || !page) continue;
        const layer = guideLayer(inst.svg, graph, frame.node),
            rect = inst.svg('rect');
        layer.dataset.publishingGuide = frame.id;
        if (refused.has(frame.id)) refusing(inst, rect, frame);
        for (const [i, field] of ['x', 'y', 'width', 'height'].entries())
            rect.setAttribute(field, String(inchesOf(frame.lengths[i]!)));
        setAttributes(rect, {
            fill: 'none',
            stroke: '#7c91b0',
            'stroke-width': '.0104167',
            'stroke-dasharray': '.04 .03',
        });
        layer.append(rect);
        page.append(layer);
        inst.add(layer);
    }
}

function rulerLabel(svg: SvgFactory, axis: number, value: number) {
    const label = svg('text');
    setAttributes(label, {
        x: axis ? 0.03 : value + 0.03,
        y: axis ? value + 0.13 : 0.13,
        'font-size': '.11',
        'font-family': 'sans-serif',
        fill: '#2254a2',
    });
    label.textContent = String(value);
    return label;
}

/** Inch rulers across every page: at most 33 ticks per axis, a large page choosing a coarser
 * power-of-two step. They read the native page's SVG coordinate system. */
export function inchRulers(inst: Installation) {
    for (const page of inst.pages) {
        const { width, height } = page.viewBox.baseVal;
        if (![width, height].every((v) => Number.isFinite(v) && v > 0)) continue;
        const step = Math.max(0.25, 2 ** Math.ceil(Math.log2(Math.max(width, height) / 32)));
        const layer = inst.svg('g'),
            path = inst.svg('path');
        layer.dataset.publishingGuides = 'inches';
        setAttributes(layer, { 'aria-hidden': 'true', 'pointer-events': 'none' });
        let d = '';
        for (let axis = 0; axis < 2; axis++) {
            const extent = axis ? height : width;
            for (let tick = 0; tick <= 32 && tick * step <= extent; tick++) {
                const value = tick * step;
                d += axis ? `M 0 ${value} H ${width} ` : `M ${value} 0 V ${height} `;
                layer.append(rulerLabel(inst.svg, axis, value));
            }
        }
        setAttributes(path, {
            d,
            stroke: '#2254a2',
            'stroke-width': '.005',
            'stroke-opacity': '.22',
            fill: 'none',
        });
        layer.append(path);
        page.append(layer);
        inst.add(layer);
    }
}

// A frame's grid lines as one path: down from its columns' top (after its inset), the first
// `start` below it, `increment` apart, across its inset box, in the frame's own coordinates.
function frameGridPath(frame: CanvasFrame, start: number, increment: number) {
    const inset = inchesOf(frame.lengths[4]!);
    const left = inchesOf(frame.lengths[0]!) + Number(frame.frameShape?.offset[0] ?? 0) / 2 ** 32,
        top = inchesOf(frame.lengths[1]!) + Number(frame.frameShape?.offset[1] ?? 0) / 2 ** 32;
    const x0 = left + inset,
        x1 = left + inchesOf(frame.lengths[2]!) - inset,
        y1 = top + inchesOf(frame.lengths[3]!) - inset;
    if (!(x1 > x0) || !(increment > 0)) return '';
    let d = '';
    for (
        let k = 0, y = top + inset + start;
        y <= y1 + 1e-9;
        y = top + inset + start + ++k * increment
    )
        d += `M${x0} ${y}H${x1}`;
    return d;
}

/** The document's baseline grid as screen-only lines down every frame (`baseline-grid`,
 * `baseline-grid-start`). A frame on a path sets one line along it and has none. Composition,
 * not this, stands lines on the grid. */
export function baselineGridLayers(
    graph: PublishingState,
    pages: SVGSVGElement[],
    root: Document,
): SVGGElement[] {
    const svg = svgFactory(root);
    const grid = graph.baselineGrid;
    if (!grid || grid.increment.numerator === '0') return [];
    const increment = inchesOf(grid.increment),
        start = inchesOf(grid.start);
    const out: SVGGElement[] = [];
    for (const frame of graph.frames) {
        const page = pages[frame.page];
        const kind = frame.frameShape?.kind;
        if (!page || kind === 'along' || kind === 'along-other') continue;
        const d = frameGridPath(frame, start, increment);
        if (!d) continue;
        const layer = guideLayer(svg, graph, frame.node),
            path = svg('path');
        layer.dataset.baselineGrid = frame.id || String(frame.page);
        setAttributes(path, {
            d,
            fill: 'none',
            stroke: '#2aa3c9',
            'stroke-opacity': '.55',
            'stroke-width': '.0052083',
        });
        layer.append(path);
        page.append(layer);
        out.push(layer);
    }
    return out;
}
