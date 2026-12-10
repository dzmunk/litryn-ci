import {
    add,
    cropEdge,
    cropFrame,
    cropMove,
    cropScale,
    cropWorld,
    fittingGroup,
    grid,
    imageUpdate,
    inchesOf,
    localSteps,
    matrixAttribute,
    paintedExtent,
    paintedOutline,
    paintedImage,
    paintedSource,
    rational,
    moveWorld,
    objectKey,
    ownlyTransformed,
    treeShape,
    worldOf,
    frameTextStates,
    type CropCorner,
    type CropEdge,
    type CropFrame,
    type Rational,
} from './composition_geometry';
import type { ExactInches, FrameField, PublishingChange, PublishingState } from './protocol';

type Frame = PublishingState['frames'][number];
export type CanvasObject =
    | Frame
    | PublishingState['graphics'][number]
    | PublishingState['images'][number];
export type CanvasTool = 'select' | 'frame' | 'image' | 'rectangle' | 'ellipse' | 'line' | 'crop';
const signed = (value: ExactInches & { negative?: boolean }) =>
    (value.negative ? -1n : 1n) * BigInt(value.numerator);
function displace(value: ExactInches & { negative?: boolean }, delta: number) {
    if (!Number.isSafeInteger(delta) || Math.abs(delta) > 64000000)
        throw Error('Frame displacement exceeds the supported range.');
    let numerator = signed(value) * 64n + BigInt(delta) * BigInt(value.denominator);
    let denominator = BigInt(value.denominator) * 64n;
    const negative = numerator < 0n;
    if (negative) numerator = -numerator;
    let a = numerator,
        b = denominator;
    while (b) [a, b] = [b, a % b];
    numerator /= a;
    denominator /= a;
    if (numerator > (1n << 64n) - 1n || denominator > (1n << 64n) - 1n)
        throw Error('Exact frame displacement exceeds the native range.');
    return { numerator: String(numerator), denominator: String(denominator), negative };
}
// A move writes the image's x and y. A resize writes one side, the one written when a drag moves
// along it, and the other follows the picture's proportions; at its natural size the side starts
// from the size native placed. A group that fits the image places it, so that group is what moves:
// the drag translates the group, as Layers' move of it would, and the image's bytes stay.
function imageChange(
    object: PublishingState['images'][number],
    graph: PublishingState,
    dx: number,
    dy: number,
    resize: boolean,
): PublishingChange {
    const fitting = fittingGroup(graph, object);
    if (fitting !== null && !resize)
        return {
            kind: 'page-tree',
            action: 'translate',
            ids: [objectKey({ id: graph.nodes[fitting]?.id ?? '', node: fitting })],
            dx: inchesOf(grid(dx)),
            dy: inchesOf(grid(dy)),
        };
    if ((dx || dy) && fitting !== null)
        throw Error(
            'A group fits this image to its box: resize the group in Layers, or use Fit once to write the placement on the image.',
        );
    const lengths = [...object.lengths];
    if (!resize) {
        lengths[0] = displace(object.lengths[0]!, dx);
        lengths[1] = displace(object.lengths[1]!, dy);
        return imageUpdate(object, graph, lengths);
    }
    const side = (object.lengths[3] ? dy !== 0 : dx === 0) ? 3 : 2;
    const size = object.lengths[side] ?? object.placed[side];
    const next = add(rational(size), grid(side === 2 ? dx : dy));
    if (next.n <= 0n || !positive(size)) throw Error('Object size must be positive.');
    lengths[2] = lengths[3] = null;
    lengths[side] = inchesOf(next);
    return imageUpdate(object, graph, lengths);
}
const positive = (q: ExactInches & { negative?: boolean }) => !q.negative && q.numerator !== '0';
// The fields a gesture would overwrite that read a shared value. A gesture never replaces a
// relationship by itself: the author chooses, and the native planners refuse regardless.
export function gestureRelationships(
    object: CanvasObject,
    graph: PublishingState,
    dx: number,
    dy: number,
    resize: boolean,
) {
    const wanted = [
        ...(dx ? [resize ? 'width' : 'x'] : []),
        ...(dy ? [resize ? 'height' : 'y'] : []),
    ];
    return graph.bindings.filter((b) => b.owner === objectKey(object) && wanted.includes(b.field));
}

// Existing source transactions remain the owner. The canvas contributes only
// exact displacements; retained immutable resource/style fields stay fixed.
export function objectChange(
    object: CanvasObject,
    graph: PublishingState,
    dx: number,
    dy: number,
    resize: boolean,
): PublishingChange {
    if (!resize && 'node' in object && ownlyTransformed(graph, object.node))
        return {
            kind: 'page-tree',
            action: 'translate',
            ids: [objectKey(object)],
            dx: inchesOf(grid(dx)),
            dy: inchesOf(grid(dy)),
        };
    if ('story' in object)
        return {
            kind: 'frame-geometry',
            frame: object.id,
            values: frameDisplacement(object, dx, dy, resize),
        };
    if ('digest' in object) return imageChange(object, graph, dx, dy, resize);
    if (object.shape === 'shape' || object.shape === 'path') {
        if (resize)
            throw Error(
                object.shape === 'path'
                    ? 'A path takes its size from its segments. Edit them in Source.'
                    : 'A shape takes its size from its declaration. Edit it in Source.',
            );
        return {
            kind: 'page-tree',
            action: 'translate',
            ids: [objectKey(object)],
            dx: inchesOf(grid(dx)),
            dy: inchesOf(grid(dy)),
        };
    }
    const lengths = object.lengths.map((q) => ({
        ...q,
        negative: 'negative' in q && q.negative === true,
    }));
    const line = object.shape === 'line';
    [dx, dy].forEach((delta, i) => {
        const at = i + (resize ? 2 : 0),
            q = displace(lengths[at], delta);
        if (resize && !line && (q.negative || q.numerator === '0'))
            throw Error('Object size must be positive.');
        lengths[at] = q;
    });
    if (line && lengths[2].numerator === '0' && lengths[3].numerator === '0')
        throw Error('A line needs distinct endpoints.');
    return {
        kind: 'graphic-edit',
        operation: 'update',
        graphicId: objectKey(object),
        pageId: graph.pages[object.page].id,
        shape: object.shape,
        lengths,
        rgb: [...object.rgb],
    };
}

export type CanvasContext = {
    key: string;
    document: string;
    revision: string;
    graph: PublishingState;
    root: Document;
    tool?: CanvasTool;
    guidesOnly?: boolean;
    // View → Baseline grid lines: the document's grid drawn down every frame, screen-only.
    gridLines?: boolean;
    cropTarget?: string; // The image the Crop tool holds.
    selected?: string; // The workspace's selected object, by its key.
};
// A pointer displacement is an authored 1/64-inch grid intention, not inferred
// text geometry. Preserve the original exact fraction when adding that delta.
export function frameDisplacement(frame: Frame, dx: number, dy: number, resize: boolean) {
    const values: Partial<Record<FrameField, ExactInches>> = {};
    for (const [index, delta] of [
        [resize ? 2 : 0, dx],
        [resize ? 3 : 1, dy],
    ]) {
        // An auto-size frame's height is its text's (`grow`): a resize sets its width alone.
        if (resize && index === 3 && frame.grow) continue;
        const q = displace(frame.lengths[index], delta);
        if (q.negative || (resize && q.numerator === '0'))
            throw Error('Frame position must be nonnegative and size must be positive.');
        values[(['x', 'y', 'width', 'height'] as const)[index]] = {
            numerator: q.numerator,
            denominator: q.denominator,
        };
    }
    return values;
}

// The document's baseline grid (LANGUAGE_12 §4) as screen-only lines: down every frame from its
// columns' top (after its inset), the first `baseline-grid-start` below it, `baseline-grid` apart,
// across its inset box, in the frame's own coordinates. They are no hit surface and no authority;
// a frame on a path sets one line along it and has none. Composition, not this, stands lines on it.
export function baselineGridLayers(
    graph: PublishingState,
    pages: SVGSVGElement[],
    root: Document,
): SVGGElement[] {
    const svgElement = <T extends keyof SVGElementTagNameMap>(name: T) =>
        root.createElementNS('http://www.w3.org/2000/svg', name);
    const grid = graph.baselineGrid;
    const value = (q: ExactInches & { negative?: boolean }) =>
        ((q.negative ? -1 : 1) * Number(q.numerator)) / Number(q.denominator);
    if (!grid || grid.increment.numerator === '0') return [];
    const increment = value(grid.increment),
        start = value(grid.start);
    const out: SVGGElement[] = [];
    for (const frame of graph.frames) {
        const svg = pages[frame.page];
        const kind = frame.frameShape?.kind;
        if (!svg || kind === 'along' || kind === 'along-other') continue;
        const inset = value(frame.lengths[4]!);
        const left = value(frame.lengths[0]!) + Number(frame.frameShape?.offset[0] ?? 0) / 2 ** 32,
            top = value(frame.lengths[1]!) + Number(frame.frameShape?.offset[1] ?? 0) / 2 ** 32;
        const x0 = left + inset,
            x1 = left + value(frame.lengths[2]!) - inset,
            y1 = top + value(frame.lengths[3]!) - inset;
        if (!(x1 > x0) || !(increment > 0)) continue;
        let d = '';
        for (
            let k = 0, y = top + inset + start;
            y <= y1 + 1e-9;
            y = top + inset + start + ++k * increment
        )
            d += `M${x0} ${y}H${x1}`;
        if (!d) continue;
        const layer = svgElement('g'),
            path = svgElement('path');
        layer.dataset.baselineGrid = frame.id || String(frame.page);
        layer.setAttribute('aria-hidden', 'true');
        layer.setAttribute('pointer-events', 'none');
        const world = worldOf(graph, frame.node);
        if (world) layer.setAttribute('transform', matrixAttribute(world));
        path.setAttribute('d', d);
        path.setAttribute('fill', 'none');
        path.setAttribute('stroke', '#2aa3c9');
        path.setAttribute('stroke-opacity', '.55');
        path.setAttribute('stroke-width', '.0052083');
        layer.append(path);
        svg.append(layer);
        out.push(layer);
    }
    return out;
}

// Owns only temporary SVG controls and an uncommitted gesture. The native graph
// remains read-only; the session's checked command owns all source/history work.
export function createPublishingCanvas(ports: {
    context: () => CanvasContext | null;
    select: (frame: CanvasObject) => void;
    layerBlocked?: (id: string) => boolean;
    edit?: (frame: CanvasObject) => void;
    change: (intention: PublishingChange, context: CanvasContext) => Promise<void>;
    // A gesture that would overwrite these fields: nothing is sent until the author chooses.
    relationship?: (
        bound: PublishingState['bindings'],
        intention: PublishingChange,
        context: CanvasContext,
    ) => void;
    report: (text: string, context: CanvasContext) => void;
    // A click where a frame refused visual text paints: its text is edited in Source.
    refusedText?: (frame: Frame, context: CanvasContext) => void;
    create?: (page: number, bounds: number[], context: CanvasContext) => void;
    action?: (
        action: 'delete' | 'duplicate' | 'thread',
        object: CanvasObject,
        context: CanvasContext,
    ) => void;
}) {
    let installed: CanvasContext | null = null;
    let lifetime: AbortController | null = null;
    let layers: SVGGElement[] = [];
    let selected = '';
    let focusFrame = '';
    let documentId = '';
    let shape = '';
    let drag: {
        pointer: number;
        frame: CanvasObject;
        resize: boolean;
        x: number;
        y: number;
        dx: number;
        dy: number;
    } | null = null;
    let cropDrag: { pointer: number; x: number; y: number } | null = null;
    // A press on an object while the canvas has no current graph (an edit's graph not yet read,
    // or another query in flight, while the handles drawn from the last graph still stand) waits
    // for it, shown as busy on what was pressed: the next installation selects the object of the
    // same key, and takes up the gesture if the pointer is still down. An object without an id is
    // `#N` of its revision, so it is found only in a graph of the same tree shape. It is never
    // dropped silently: a press that cannot be taken says why on the canvas line.
    type Press = {
        key: string;
        shape: string;
        document: string;
        context: CanvasContext;
        layer: SVGGElement;
        pointer: number;
        x: number;
        y: number;
        resize: boolean;
        down: boolean;
        timer: ReturnType<typeof setTimeout>;
        restore: () => void;
    };
    let waiting: Press | null = null;
    // The current installation's objects by key, each taking a press that waited.
    let starts = new Map<string, (press: Press) => void>();
    function release(message = '') {
        const press = waiting;
        if (!press) return;
        waiting = null;
        clearTimeout(press.timer);
        press.restore();
        if (message) ports.report(message, press.context);
    }
    // A press that waited is taken by `context`, the current installation of the select tool, once
    // it is still current after the sync that made it so (a fresh installation, or the same one
    // current again after a query ended).
    function take(context: CanvasContext) {
        const press = waiting;
        if (!press) return;
        queueMicrotask(() => {
            if (waiting !== press || installed !== context || !current(context)) return;
            release();
            if (press.document !== context.document) return;
            const start =
                press.key.startsWith('#') && treeShape(context.graph) !== press.shape
                    ? undefined
                    : starts.get(press.key);
            if (start) start(press);
            else
                ports.report(
                    'Object not selected: it is not in the current publication. Select it again.',
                    context,
                );
        });
    }
    const current = (context: CanvasContext) => {
        const now = ports.context();
        return (
            now?.key === context.key &&
            now.root === context.root &&
            now.graph === context.graph &&
            now.tool === context.tool &&
            now.cropTarget === context.cropTarget &&
            now.guidesOnly === context.guidesOnly &&
            now.gridLines === context.gridLines
        );
    };
    function clear() {
        if (drag && installed)
            ports.report(
                'Object gesture cancelled because the current publication changed.',
                installed,
            );
        if (cropDrag && installed)
            ports.report(
                'Crop gesture cancelled because the current publication changed.',
                installed,
            );
        drag = null;
        cropDrag = null;
        lifetime?.abort();
        lifetime = null;
        for (const layer of layers) layer.remove();
        layers = [];
        starts = new Map();
        installed = null;
    }
    const number = (value: ExactInches & { negative?: boolean }) =>
        ((value.negative ? -1 : 1) * Number(value.numerator)) / Number(value.denominator);
    function sync(
        context: CanvasContext | null,
        keepPaint = false,
        mode?: Pick<CanvasContext, 'tool' | 'guidesOnly'>,
    ) {
        if (!context) {
            // Keep inert handles through publication refresh. Event handlers recheck
            // current(context); retained outlines never authorize an object edit. A
            // tool change is not a refresh: unchanged pages keep their SVG nodes, so
            // stale handles must be removed explicitly. The press itself can start a short
            // query (focus left the text), which must not cancel a gesture that has not moved.
            if (
                keepPaint &&
                installed &&
                (!drag || (!drag.dx && !drag.dy)) &&
                (!mode ||
                    (mode.tool === installed.tool && mode.guidesOnly === installed.guidesOnly))
            )
                return;
            release('Object not selected: the publication changed. Select it again.');
            clear();
            return;
        }
        if (
            installed?.key === context.key &&
            installed.root === context.root &&
            installed.graph === context.graph &&
            installed.tool === context.tool &&
            installed.cropTarget === context.cropTarget &&
            installed.guidesOnly === context.guidesOnly &&
            installed.gridLines === context.gridLines &&
            // A preview retired and installed again under the same publication may have
            // dropped them: then they are drawn again.
            layers.every((layer) => layer.isConnected)
        ) {
            if (!installed.guidesOnly && (!installed.tool || installed.tool === 'select'))
                take(installed);
            return;
        }
        clear();
        if (documentId !== context.document) {
            selected = focusFrame = '';
            documentId = context.document;
        }
        // An object with no id is `#N` of one revision: after the tree changes shape, N may be
        // another object, so that choice is dropped.
        const now = treeShape(context.graph);
        if (now !== shape || (selected.startsWith('#') && context.selected !== selected)) {
            if (selected.startsWith('#')) selected = '';
            if (focusFrame.startsWith('#')) focusFrame = '';
            shape = now;
        }
        installed = context;
        if (context.guidesOnly || (context.tool && context.tool !== 'select'))
            release('Object not selected: the tool changed.');
        const root = context.root;
        const report = (message: string) => ports.report(message, context);
        lifetime = new AbortController();
        const signal = lifetime.signal;
        const svgElement = <T extends keyof SVGElementTagNameMap>(name: T) =>
            root.createElementNS('http://www.w3.org/2000/svg', name);
        const pages = [...root.querySelectorAll<SVGSVGElement>('svg.page')];
        if (context.gridLines) layers.push(...baselineGridLayers(context.graph, pages, root));
        if (context.guidesOnly) {
            // Screen-only guides have no hit surface or editing authority. Native
            // text hit testing still owns clicks, including in an empty frame.
            const refused = new Set(
                frameTextStates(context.graph)
                    .filter((state) => state.state === 'refused')
                    .map((state) => state.id),
            );
            for (const frame of context.graph.frames) {
                const svg = pages[frame.page];
                if (frame.generated || !svg) continue;
                const layer = svgElement('g'),
                    rect = svgElement('rect');
                layer.dataset.publishingGuide = frame.id;
                layer.setAttribute('aria-hidden', 'true');
                layer.setAttribute('pointer-events', 'none');
                const world = worldOf(context.graph, frame.node);
                if (world) layer.setAttribute('transform', matrixAttribute(world));
                if (refused.has(frame.id)) {
                    // Where this frame paints, a click says why its text is refused instead of
                    // placing a caret somewhere else.
                    rect.setAttribute('pointer-events', 'all');
                    rect.style.cursor = 'not-allowed';
                    rect.addEventListener(
                        'pointerdown',
                        (event) => {
                            event.preventDefault();
                            event.stopImmediatePropagation();
                            if (event.isTrusted) ports.refusedText?.(frame, context);
                        },
                        { capture: true, signal },
                    );
                }
                for (const [i, field] of ['x', 'y', 'width', 'height'].entries())
                    rect.setAttribute(field, String(number(frame.lengths[i])));
                rect.setAttribute('fill', 'none');
                rect.setAttribute('stroke', '#7c91b0');
                rect.setAttribute('stroke-width', '.0104167');
                rect.setAttribute('stroke-dasharray', '.04 .03');
                layer.append(rect);
                svg.append(layer);
                layers.push(layer);
            }
            return;
        }
        if (context.tool === 'crop') {
            installCrop(context, pages, svgElement, signal, report);
            return;
        }
        if (context.tool && context.tool !== 'select') {
            for (const [page, svg] of pages.entries()) {
                // A generated page holds only its paginate's text and decorations (LANGUAGE_12 §4).
                if (context.graph.pages[page]?.flow != null) continue;
                const layer = svgElement('g'),
                    surface = svgElement('rect'),
                    ghost = svgElement('rect');
                layer.dataset.publishingDraw = context.tool;
                surface.setAttribute('width', String(svg.viewBox.baseVal.width));
                surface.setAttribute('height', String(svg.viewBox.baseVal.height));
                surface.setAttribute('fill', 'transparent');
                surface.style.cursor = 'crosshair';
                surface.style.touchAction = 'none';
                ghost.setAttribute('fill', '#315cc722');
                ghost.setAttribute('stroke', '#315cc7');
                ghost.setAttribute('stroke-width', '.02');
                ghost.setAttribute('pointer-events', 'none');
                layer.append(surface, ghost);
                svg.append(layer);
                layers.push(layer);
                let start: { pointer: number; x: number; y: number } | null = null;
                let bounds: number[] | null = null;
                const reset = () => {
                    start = null;
                    bounds = null;
                    ghost.setAttribute('width', '0');
                    ghost.setAttribute('height', '0');
                };
                const point = (event: PointerEvent) => {
                    const matrix = svg.getScreenCTM();
                    if (!matrix) throw Error('Current page transform unavailable.');
                    const p = svg.createSVGPoint();
                    p.x = event.clientX;
                    p.y = event.clientY;
                    const q = p.matrixTransform(matrix.inverse());
                    return {
                        x: Math.max(
                            0,
                            Math.min(
                                Math.round(q.x * 64),
                                Math.floor(svg.viewBox.baseVal.width * 64),
                            ),
                        ),
                        y: Math.max(
                            0,
                            Math.min(
                                Math.round(q.y * 64),
                                Math.floor(svg.viewBox.baseVal.height * 64),
                            ),
                        ),
                    };
                };
                surface.addEventListener(
                    'pointerdown',
                    (event) => {
                        if (!event.isTrusted || event.button !== 0) return;
                        event.preventDefault();
                        event.stopImmediatePropagation();
                        if (!current(context)) {
                            report('Finish pending input before drawing.');
                            return;
                        }
                        try {
                            const p = point(event);
                            start = { pointer: event.pointerId, ...p };
                            surface.setPointerCapture(event.pointerId);
                        } catch (error) {
                            reset();
                            report(String(error));
                        }
                    },
                    { capture: true, signal },
                );
                surface.addEventListener(
                    'pointermove',
                    (event) => {
                        if (!start || start.pointer !== event.pointerId) return;
                        event.preventDefault();
                        event.stopImmediatePropagation();
                        if (!current(context)) {
                            reset();
                            report('Drawing cancelled: publication changed.');
                            return;
                        }
                        try {
                            const p = point(event);
                            bounds = [
                                Math.min(start.x, p.x),
                                Math.min(start.y, p.y),
                                Math.abs(p.x - start.x),
                                Math.abs(p.y - start.y),
                            ];
                            ['x', 'y', 'width', 'height'].forEach((field, i) =>
                                ghost.setAttribute(field, String(bounds![i] / 64)),
                            );
                        } catch (error) {
                            reset();
                            report(String(error));
                        }
                    },
                    { signal },
                );
                surface.addEventListener(
                    'pointerup',
                    (event) => {
                        if (!start || start.pointer !== event.pointerId) return;
                        event.preventDefault();
                        event.stopImmediatePropagation();
                        // An image takes its width from a drag, and its height follows; a click
                        // places it at its natural size, width zero here.
                        const image = context.tool === 'image';
                        const proposed =
                            image && (!bounds || bounds[2] < 4) ? [start.x, start.y, 0, 0] : bounds;
                        reset();
                        if (surface.hasPointerCapture(event.pointerId))
                            surface.releasePointerCapture(event.pointerId);
                        if (!proposed || (!image && (proposed[2] < 4 || proposed[3] < 4))) {
                            report(
                                'Drag a rectangle at least 1/16 inch wide and high. Source unchanged.',
                            );
                            return;
                        }
                        // The press itself can start a short query (focus left the text). A
                        // finished gesture waits for it, and is only cancelled by real change.
                        void (async () => {
                            for (let wait = 0; wait < 100 && !ports.context(); wait++)
                                await new Promise((done) => setTimeout(done, 20));
                            if (current(context)) ports.create?.(page, proposed, context);
                            else report('Drawing cancelled: publication changed.');
                        })();
                    },
                    { signal },
                );
                for (const event of ['pointercancel', 'lostpointercapture'])
                    surface.addEventListener(event, reset, { signal });
                root.addEventListener(
                    'keydown',
                    (event) => {
                        if (event.key === 'Escape') {
                            reset();
                            report('Drawing cancelled; source unchanged.');
                        }
                    },
                    { signal },
                );
            }
            return;
        }
        // Generated flow body frames are derived: no handles, only flow edits.
        const frames: CanvasObject[] = [
            ...context.graph.frames.filter((frame) => !frame.generated),
            ...context.graph.graphics,
            ...context.graph.images,
        ]
            // Hidden and locked layers are workspace state: no handle, no accidental drag.
            .filter((object) => !ports.layerBlocked?.(objectKey(object)))
            .sort((a, b) => a.page - b.page || a.paint - b.paint);
        const groups = new Map<string, SVGGElement>();
        const choose = (frame: CanvasObject) => {
            selected = objectKey(frame);
            for (const [id, group] of groups) {
                group.setAttribute('aria-pressed', String(id === selected));
                group.setAttribute('stroke', id === selected ? '#a64406' : '#2254a2');
            }
            ports.select(frame);
        };
        const publish = (frame: CanvasObject, dx: number, dy: number, resize: boolean) => {
            try {
                if (!current(context)) throw Error('Publication changed; select the object again.');
                const intention = objectChange(frame, context.graph, dx, dy, resize);
                if (root.activeElement === groups.get(objectKey(frame)))
                    focusFrame = objectKey(frame);
                report('');
                const bound = gestureRelationships(frame, context.graph, dx, dy, resize);
                if (bound.length && ports.relationship)
                    ports.relationship(bound, intention, context);
                else void ports.change(intention, context);
            } catch (error) {
                report(String(error));
            }
        };
        for (const frame of frames) {
            const svg = pages[frame.page];
            if (!svg) {
                clear();
                report('Current native page is unavailable.');
                return;
            }
            const layer = svgElement('g');
            layer.dataset.publishingObject = objectKey(frame);
            if ('story' in frame) layer.dataset.publishingFrame = frame.id;
            layer.setAttribute('role', 'button');
            layer.setAttribute('tabindex', '0');
            layer.setAttribute(
                'aria-label',
                `${'story' in frame ? 'Text frame' : 'shape' in frame ? frame.shape : 'Image'}${frame.id ? ' ' + frame.id : ''}. Arrows move; Alt+arrows resize; Shift uses one eighth inch.`,
            );
            layer.setAttribute('aria-pressed', String(objectKey(frame) === selected));
            layer.setAttribute('stroke', objectKey(frame) === selected ? '#a64406' : '#2254a2');
            layer.style.touchAction = 'none';
            const rect = svgElement('rect'),
                handle = svgElement('rect');
            // CSS outlines scale with the inch user space; keyboard focus is shown by
            // a heavier exact-scale frame stroke instead.
            layer.style.outline = 'none';
            layer.addEventListener('focus', () => {
                rect.setAttribute('stroke-width', '0.03125');
                rect.removeAttribute('stroke-dasharray');
            });
            layer.addEventListener('blur', () => {
                rect.setAttribute('stroke-width', '0.015625');
                rect.setAttribute('stroke-dasharray', '.06 .03');
            });
            // Selection and handles use the visible box in local coordinates, under the matrix.
            // Native paint supplies what authored values do not state.
            const world = worldOf(context.graph, frame.node);
            if (world) layer.setAttribute('transform', matrixAttribute(world));
            const inchesFrom = (value: bigint) => Number(value) / 4294967296;
            const tuple =
                'digest' in frame
                    ? paintedImage(
                          svg,
                          paintedSource(
                              context.graph,
                              'image',
                              context.graph.images.indexOf(frame),
                          ),
                      )?.visible
                    : 'shape' in frame && frame.shape === 'shape'
                      ? paintedExtent(
                            svg,
                            paintedSource(
                                context.graph,
                                'graphic',
                                context.graph.graphics.indexOf(frame),
                            ),
                        )
                      : 'shape' in frame && frame.shape === 'path'
                        ? paintedOutline(
                              svg,
                              paintedSource(
                                  context.graph,
                                  'graphic',
                                  context.graph.graphics.indexOf(frame),
                              ),
                          )
                        : null;
            const [x, y, width, height] = tuple
                ? [
                      inchesFrom(tuple[0]),
                      inchesFrom(tuple[1]),
                      inchesFrom(tuple[2] - tuple[0]),
                      inchesFrom(tuple[3] - tuple[1]),
                  ]
                : frame.lengths.map((q, i) =>
                      q
                          ? number(q)
                          : number(
                                frame.lengths[i === 3 ? 2 : 3] ?? {
                                    numerator: '1',
                                    denominator: '1',
                                },
                            ),
                  );
            // A shaped or path frame's box is its outline's bounds, from that far past x and y.
            const shift =
                'story' in frame && frame.frameShape
                    ? frame.frameShape.offset.map((v) => Number(BigInt(v)) / 4294967296)
                    : [0, 0];
            const draw = (dx = 0, dy = 0, resize = false) => {
                const left = x + shift[0]! + (resize ? 0 : dx / 64),
                    top = y + shift[1]! + (resize ? 0 : dy / 64);
                const w = width + (resize ? dx / 64 : 0),
                    h = height + (resize ? dy / 64 : 0);
                const line = 'shape' in frame && frame.shape === 'line';
                const bounds = line
                    ? {
                          x: Math.min(left, left + w) - 0.05,
                          y: Math.min(top, top + h) - 0.05,
                          width: Math.abs(w) + 0.1,
                          height: Math.abs(h) + 0.1,
                      }
                    : { x: left, y: top, width: w, height: h };
                for (const [key, value] of Object.entries(bounds))
                    rect.setAttribute(key, String(value));
                handle.setAttribute('x', String(left + w - 0.05));
                handle.setAttribute('y', String(top + h - 0.05));
            };
            rect.setAttribute('fill', 'transparent');
            rect.setAttribute('stroke-width', '0.015625');
            rect.setAttribute('stroke-dasharray', '.06 .03');
            rect.style.cursor = 'move';
            handle.setAttribute('width', '.1');
            handle.setAttribute('height', '.1');
            handle.setAttribute('fill', '#fff');
            handle.setAttribute('stroke-width', '.015625');
            handle.dataset.publishingResize = objectKey(frame);
            handle.style.cursor = 'nwse-resize';
            layer.append(rect, handle);
            if ('story' in frame && ports.action) {
                const outlet = svgElement('rect');
                outlet.setAttribute('x', String(x + width - 0.14));
                outlet.setAttribute('y', String(y + height / 2));
                outlet.setAttribute('width', '.14');
                outlet.setAttribute('height', '.14');
                outlet.setAttribute('fill', '#315cc7');
                outlet.setAttribute('stroke-width', '.01');
                outlet.setAttribute('role', 'button');
                outlet.setAttribute('tabindex', '0');
                outlet.setAttribute('aria-label', 'Draw next threaded frame');
                outlet.dataset.publishingOutlet = frame.id;
                outlet.style.outline = 'none';
                outlet.addEventListener('focus', () => outlet.setAttribute('stroke', '#a64406'));
                outlet.addEventListener('focus', () => outlet.setAttribute('stroke-width', '.03'));
                outlet.addEventListener('blur', () => outlet.setAttribute('stroke-width', '.01'));
                outlet.addEventListener(
                    'pointerdown',
                    (event) => {
                        event.preventDefault();
                        event.stopImmediatePropagation();
                        if (!event.isTrusted) return;
                        if (!current(context)) {
                            report('Wait for the current publication before threading a frame.');
                            return;
                        }
                        choose(frame);
                        ports.action?.('thread', frame, context);
                    },
                    { capture: true, signal },
                );
                outlet.addEventListener(
                    'keydown',
                    (event) => {
                        if (
                            event.isTrusted &&
                            ['Enter', ' '].includes(event.key) &&
                            current(context)
                        ) {
                            event.preventDefault();
                            event.stopImmediatePropagation();
                            choose(frame);
                            ports.action?.('thread', frame, context);
                        }
                    },
                    { signal },
                );
                layer.append(outlet);
            }
            svg.append(layer);
            layers.push(layer);
            groups.set(objectKey(frame), layer);
            draw();
            const point = (event: { clientX: number; clientY: number }) => {
                const matrix = svg.getScreenCTM();
                if (!matrix) throw Error('Native page transform unavailable.');
                const p = svg.createSVGPoint();
                p.x = event.clientX;
                p.y = event.clientY;
                return p.matrixTransform(matrix.inverse());
            };
            layer.addEventListener(
                'pointerdown',
                (event) => {
                    if (!event.isTrusted || event.button !== 0) return;
                    event.preventDefault();
                    event.stopImmediatePropagation();
                    if (!current(context)) {
                        wait(event, event.target === handle);
                        return;
                    }
                    if (drag) {
                        report('Finish the active object gesture before starting another.');
                        return;
                    }
                    begin(event.pointerId, event, event.target === handle);
                },
                { capture: true, signal },
            );
            // Selects this object and starts its gesture from the press at (x, y).
            const begin = (
                pointer: number,
                at: { clientX: number; clientY: number },
                resize: boolean,
                down = true,
            ) => {
                choose(frame);
                layer.focus({ preventScroll: true });
                if (!down) return;
                try {
                    const p = point(at);
                    drag = { pointer, frame, resize, x: p.x, y: p.y, dx: 0, dy: 0 };
                    layer.setPointerCapture(pointer);
                    // A pointer released while the press waited takes no gesture.
                    if (!layer.hasPointerCapture(pointer)) drag = null;
                } catch (error) {
                    drag = null;
                    report(String(error));
                }
            };
            starts.set(objectKey(frame), (press) => {
                if (drag) report('Finish the active object gesture before starting another.');
                else
                    begin(
                        press.pointer,
                        { clientX: press.x, clientY: press.y },
                        press.resize,
                        press.down,
                    );
            });
            const wait = (event: PointerEvent, resize: boolean) => {
                release();
                const cursors = [rect.style.cursor, handle.style.cursor];
                rect.style.cursor = handle.style.cursor = 'progress';
                layer.setAttribute('aria-busy', 'true');
                const press: Press = {
                    key: objectKey(frame),
                    shape: treeShape(context.graph),
                    document: context.document,
                    context,
                    layer,
                    pointer: event.pointerId,
                    x: event.clientX,
                    y: event.clientY,
                    resize,
                    down: true,
                    timer: setTimeout(
                        () =>
                            waiting === press &&
                            release(
                                'Object not selected: the current publication is not ready. Select it again.',
                            ),
                        10000,
                    ),
                    restore() {
                        [rect.style.cursor, handle.style.cursor] = cursors;
                        layer.removeAttribute('aria-busy');
                        if (layer.hasPointerCapture(press.pointer))
                            layer.releasePointerCapture(press.pointer);
                    },
                };
                waiting = press;
                // Its release comes here while the press waits on this handle.
                try {
                    layer.setPointerCapture(event.pointerId);
                } catch {
                    // Without capture, a release elsewhere is found when the press is taken.
                }
            };
            layer.addEventListener(
                'pointermove',
                (event) => {
                    if (!drag || drag.frame !== frame || drag.pointer !== event.pointerId) return;
                    event.preventDefault();
                    event.stopImmediatePropagation();
                    try {
                        if (!current(context))
                            throw Error('Publication changed during object gesture.');
                        // The pointer maps back through the object's matrix: an exact delta in
                        // the coordinates its source values use.
                        const { dx, dy } = localSteps(world, drag, point(event));
                        // A move is committed in its parent's coordinates, shown in its own: an
                        // image's fitting group's parent's when that group is what moves.
                        const mover =
                            'digest' in frame
                                ? (fittingGroup(context.graph, frame) ?? frame.node)
                                : frame.node;
                        const moved = drag.resize
                            ? { dx, dy }
                            : localSteps(moveWorld(context.graph, mover), drag, point(event));
                        objectChange(frame, context.graph, moved.dx, moved.dy, drag.resize);
                        drag.dx = moved.dx;
                        drag.dy = moved.dy;
                        draw(dx, dy, drag.resize);
                    } catch (error) {
                        drag = null;
                        draw();
                        report(String(error));
                    }
                },
                { signal },
            );
            layer.addEventListener(
                'pointerup',
                (event) => {
                    if (waiting?.layer === layer && waiting.pointer === event.pointerId)
                        waiting.down = false;
                    if (!drag || drag.frame !== frame || drag.pointer !== event.pointerId) return;
                    event.preventDefault();
                    event.stopImmediatePropagation();
                    const intention = drag;
                    drag = null;
                    draw();
                    if (layer.hasPointerCapture(event.pointerId))
                        layer.releasePointerCapture(event.pointerId);
                    if (intention.dx || intention.dy)
                        publish(frame, intention.dx, intention.dy, intention.resize);
                },
                { signal },
            );
            for (const type of ['pointercancel', 'lostpointercapture'])
                layer.addEventListener(
                    type,
                    (event) => {
                        if (
                            type === 'pointercancel' &&
                            waiting?.layer === layer &&
                            waiting.pointer === (event as PointerEvent).pointerId
                        )
                            waiting.down = false;
                        if (
                            drag?.frame === frame &&
                            drag.pointer === (event as PointerEvent).pointerId
                        ) {
                            drag = null;
                            draw();
                            report('Object gesture cancelled; source unchanged.');
                        }
                    },
                    { signal },
                );
            if ('story' in frame)
                layer.addEventListener(
                    'dblclick',
                    (event) => {
                        if (!event.isTrusted || !current(context)) return;
                        event.preventDefault();
                        event.stopImmediatePropagation();
                        ports.edit?.(frame);
                    },
                    { signal },
                );
            layer.addEventListener(
                'keydown',
                (event) => {
                    if (!event.isTrusted) return;
                    if (event.key === 'Enter' && 'story' in frame && current(context)) {
                        event.preventDefault();
                        event.stopImmediatePropagation();
                        ports.edit?.(frame);
                        return;
                    }
                    if (event.key === 'Escape') {
                        event.preventDefault();
                        drag = null;
                        draw();
                        return;
                    }
                    if (
                        !drag &&
                        current(context) &&
                        (event.key === 'Delete' ||
                            event.key === 'Backspace' ||
                            ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 'd'))
                    ) {
                        event.preventDefault();
                        event.stopImmediatePropagation();
                        choose(frame);
                        ports.action?.(
                            event.key.toLowerCase() === 'd' ? 'duplicate' : 'delete',
                            frame,
                            context,
                        );
                        return;
                    }
                    const direction = ['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'].indexOf(
                        event.key,
                    );
                    if (direction < 0 || event.ctrlKey || event.metaKey) return;
                    event.preventDefault();
                    event.stopImmediatePropagation();
                    if (drag) return;
                    choose(frame);
                    const step = event.shiftKey ? 8 : 1;
                    publish(
                        frame,
                        direction === 0 ? -step : direction === 1 ? step : 0,
                        direction === 2 ? -step : direction === 3 ? step : 0,
                        event.altKey,
                    );
                },
                { signal },
            );
        }
        // Workspace-only rulers/grid. Read the native SVG page coordinate system;
        // these labels and guides never enter source, proof paint or caret authority.
        // At most 33 ticks per axis; large pages choose a coarser power-of-two step.
        for (const svg of pages) {
            const { width, height } = svg.viewBox.baseVal;
            if (![width, height].every((v) => Number.isFinite(v) && v > 0)) continue;
            const step = Math.max(0.25, 2 ** Math.ceil(Math.log2(Math.max(width, height) / 32)));
            const layer = svgElement('g'),
                path = svgElement('path');
            layer.dataset.publishingGuides = 'inches';
            layer.setAttribute('aria-hidden', 'true');
            layer.setAttribute('pointer-events', 'none');
            let d = '';
            for (let axis = 0; axis < 2; axis++) {
                const extent = axis ? height : width;
                for (let tick = 0; tick <= 32 && tick * step <= extent; tick++) {
                    const value = tick * step;
                    d += axis ? `M 0 ${value} H ${width} ` : `M ${value} 0 V ${height} `;
                    const label = svgElement('text');
                    label.setAttribute('x', String(axis ? 0.03 : value + 0.03));
                    label.setAttribute('y', String(axis ? value + 0.13 : 0.13));
                    label.setAttribute('font-size', '.11');
                    label.setAttribute('font-family', 'sans-serif');
                    label.setAttribute('fill', '#2254a2');
                    label.textContent = String(value);
                    layer.append(label);
                }
            }
            path.setAttribute('d', d);
            path.setAttribute('stroke', '#2254a2');
            path.setAttribute('stroke-width', '.005');
            path.setAttribute('stroke-opacity', '.22');
            path.setAttribute('fill', 'none');
            layer.append(path);
            svg.append(layer);
            layers.push(layer);
        }
        const host = root.defaultView?.frameElement;
        if (focusFrame && host && host.ownerDocument.activeElement === host) {
            groups.get(focusFrame)?.focus({ preventScroll: true });
        }
        focusFrame = '';
        take(context);
    }
    // The Crop tool: the selected image's whole placement behind its window, in crop space (its
    // group's coordinates, or its parent's when a crop wraps it). Every commit is one checked crop
    // of the image's group; nothing here decides what the source says.
    function installCrop(
        context: CanvasContext,
        pages: SVGSVGElement[],
        svgElement: <T extends keyof SVGElementTagNameMap>(name: T) => SVGElementTagNameMap[T],
        signal: AbortSignal,
        report: (message: string) => void,
    ) {
        const graph = context.graph;
        const row = graph.images.findIndex(
            (image) => context.cropTarget && objectKey(image) === context.cropTarget,
        );
        const image = row < 0 ? null : graph.images[row];
        if (!image) {
            report('Select an image, then choose the Crop tool.');
            return;
        }
        const svg = pages[image.page];
        let crop: CropFrame;
        try {
            crop = cropFrame(graph, image);
        } catch (error) {
            report(error instanceof Error ? error.message : String(error));
            return;
        }
        const window = crop.window;
        const world = cropWorld(graph, image);
        const layer = svgElement('g');
        layer.dataset.publishingCrop = objectKey(image);
        layer.style.touchAction = 'none';
        if (world) layer.setAttribute('transform', matrixAttribute(world));
        const decimal = (value: Rational) => Number(value.n) / Number(value.d);
        // What the window hides, faintly: the same native bytes, at the image's rectangle in crop
        // space; in sections paint a file's picture is a <use> of its one definition.
        const placed = `svg[data-image^="1 ${paintedSource(graph, 'image', row)} "]`;
        const ghost = svg.querySelector(`${placed} > image, ${placed} > use`);
        const behind = ghost ? (ghost.cloneNode(false) as SVGGraphicsElement) : null;
        if (behind) {
            behind.removeAttribute('filter');
            const [x, y, width, height] = crop.placed.map(decimal);
            // A turned picture (an EXIF orientation) keeps its turn: the stored picture from the
            // origin, a quarter turn swapping its sides, moved so what shows fills the rectangle.
            const turn = /^matrix\((\S+) (\S+) (\S+) (\S+) /.exec(
                behind.getAttribute('transform') ?? '',
            );
            if (turn) {
                const [a, b, c, d] = turn.slice(1, 5).map(Number);
                const [across, down] = a === 0 ? [height, width] : [width, height];
                const e = x - Math.min(0, a * across) - Math.min(0, c * down);
                const f = y - Math.min(0, b * across) - Math.min(0, d * down);
                [0, 0, across, down].forEach((value, i) =>
                    behind.setAttribute(['x', 'y', 'width', 'height'][i], String(value)),
                );
                behind.setAttribute('transform', `matrix(${a} ${b} ${c} ${d} ${e} ${f})`);
            } else {
                [x, y, width, height].forEach((value, i) =>
                    behind.setAttribute(['x', 'y', 'width', 'height'][i], String(value)),
                );
            }
            behind.setAttribute('opacity', '.35');
            behind.setAttribute('pointer-events', 'none');
            behind.dataset.publishingCropBehind = 'true';
            layer.append(behind);
        }
        const frame = svgElement('rect');
        frame.dataset.publishingCropWindow = 'true';
        frame.setAttribute('fill', 'transparent');
        frame.setAttribute('stroke', '#a64406');
        frame.setAttribute('stroke-width', '.015625');
        frame.style.cursor = 'grab';
        layer.append(frame);
        type Part =
            | { kind: 'inside' }
            | { kind: 'edge'; edge: CropEdge }
            | { kind: 'corner'; corner: CropCorner };
        const parts = new Map<SVGRectElement, Part>([[frame, { kind: 'inside' }]]);
        const handles: { element: SVGRectElement; at: () => number[] }[] = [];
        const box = { x: 0, y: 0, width: 0, height: 0 };
        const place = (x: number, y: number, width: number, height: number) => {
            Object.assign(box, { x, y, width, height });
            frame.setAttribute('x', String(x));
            frame.setAttribute('y', String(y));
            frame.setAttribute('width', String(width));
            frame.setAttribute('height', String(height));
            for (const handle of handles) {
                const [left, top] = handle.at();
                handle.element.setAttribute('x', String(left - 0.05));
                handle.element.setAttribute('y', String(top - 0.05));
            }
        };
        const handle = (part: Part, cursor: string, at: () => number[], name: string) => {
            const element = svgElement('rect');
            element.setAttribute('width', '.1');
            element.setAttribute('height', '.1');
            element.setAttribute('fill', '#fff');
            element.setAttribute('stroke', '#a64406');
            element.setAttribute('stroke-width', '.015625');
            element.dataset.publishingCropHandle = name;
            element.style.cursor = cursor;
            parts.set(element, part);
            handles.push({ element, at });
            layer.append(element);
        };
        const middle = (a: number, b: number) => a + b / 2;
        for (const [edge, cursor, at] of [
            ['left', 'ew-resize', () => [box.x, middle(box.y, box.height)]],
            ['right', 'ew-resize', () => [box.x + box.width, middle(box.y, box.height)]],
            ['top', 'ns-resize', () => [middle(box.x, box.width), box.y]],
            ['bottom', 'ns-resize', () => [middle(box.x, box.width), box.y + box.height]],
        ] as const)
            handle({ kind: 'edge', edge }, cursor, at, edge);
        for (const [corner, cursor, at] of [
            ['nw', 'nwse-resize', () => [box.x, box.y]],
            ['ne', 'nesw-resize', () => [box.x + box.width, box.y]],
            ['sw', 'nesw-resize', () => [box.x, box.y + box.height]],
            ['se', 'nwse-resize', () => [box.x + box.width, box.y + box.height]],
        ] as const)
            handle({ kind: 'corner', corner }, cursor, at, corner);
        const rest = () =>
            place(decimal(window[0]), decimal(window[1]), decimal(window[2]), decimal(window[3]));
        rest();
        svg.append(layer);
        layers.push(layer);
        const pagePoint = (event: PointerEvent) => {
            const matrix = svg.getScreenCTM();
            if (!matrix) throw Error('Native page transform unavailable.');
            const p = svg.createSVGPoint();
            p.x = event.clientX;
            p.y = event.clientY;
            return p.matrixTransform(matrix.inverse());
        };
        let active: Part | null = null;
        const intention = (part: Part, dx: number, dy: number): PublishingChange => {
            if (part.kind === 'inside') return cropMove(image, crop, dx, dy);
            if (part.kind === 'edge') {
                const steps = part.edge === 'left' || part.edge === 'right' ? dx : dy;
                return cropEdge(image, crop, part.edge, steps);
            }
            return cropScale(image, crop, part.corner, dx);
        };
        const preview = (part: Part, dx: number, dy: number) => {
            const [x, y, w, h] = window.map(decimal);
            const sx = dx / 64,
                sy = dy / 64;
            if (part.kind === 'inside') {
                if (behind) {
                    behind.setAttribute('transform', `translate(${sx} ${sy})`);
                }
                return;
            }
            if (part.kind === 'edge') {
                if (part.edge === 'left') place(x + sx, y, w - sx, h);
                else if (part.edge === 'right') place(x, y, w + sx, h);
                else if (part.edge === 'top') place(x, y + sy, w, h - sy);
                else place(x, y, w, h + sy);
                return;
            }
            const west = part.corner.includes('w'),
                north = part.corner.includes('n');
            const grown = w + (west ? -sx : sx);
            const scale = grown / w;
            place(west ? x + w - grown : x, north ? y + h - h * scale : y, grown, h * scale);
        };
        layer.addEventListener(
            'pointerdown',
            (event) => {
                if (!event.isTrusted || event.button !== 0) return;
                const part = parts.get(event.target as SVGRectElement);
                if (!part) return;
                event.preventDefault();
                event.stopImmediatePropagation();
                if (!current(context)) {
                    report('Finish pending input before cropping.');
                    return;
                }
                try {
                    const p = pagePoint(event);
                    cropDrag = { pointer: event.pointerId, x: p.x, y: p.y };
                    active = part;
                    layer.setPointerCapture(event.pointerId);
                } catch (error) {
                    cropDrag = null;
                    report(String(error));
                }
            },
            { capture: true, signal },
        );
        layer.addEventListener(
            'pointermove',
            (event) => {
                if (!cropDrag || !active || cropDrag.pointer !== event.pointerId) return;
                event.preventDefault();
                event.stopImmediatePropagation();
                try {
                    const { dx, dy } = localSteps(world, cropDrag, pagePoint(event));
                    preview(active, dx, dy);
                } catch (error) {
                    report(String(error));
                }
            },
            { signal },
        );
        layer.addEventListener(
            'pointerup',
            (event) => {
                if (!cropDrag || !active || cropDrag.pointer !== event.pointerId) return;
                event.preventDefault();
                event.stopImmediatePropagation();
                const part = active;
                let steps = { dx: 0, dy: 0 };
                try {
                    steps = localSteps(world, cropDrag, pagePoint(event));
                } catch (error) {
                    report(String(error));
                }
                cropDrag = null;
                active = null;
                if (layer.hasPointerCapture(event.pointerId))
                    layer.releasePointerCapture(event.pointerId);
                behind?.removeAttribute('transform');
                rest();
                if (!steps.dx && !steps.dy) return;
                try {
                    if (!current(context)) throw Error('Publication changed; crop again.');
                    report('');
                    void ports.change(intention(part, steps.dx, steps.dy), context);
                } catch (error) {
                    report(error instanceof Error ? error.message : String(error));
                }
            },
            { signal },
        );
        for (const type of ['pointercancel', 'lostpointercapture'])
            layer.addEventListener(
                type,
                () => {
                    if (!cropDrag) return;
                    cropDrag = null;
                    active = null;
                    behind?.removeAttribute('transform');
                    rest();
                    report('Crop gesture cancelled; source unchanged.');
                },
                { signal },
            );
        context.root.addEventListener(
            'keydown',
            (event) => {
                if (event.key === 'Escape' && cropDrag) {
                    cropDrag = null;
                    active = null;
                    behind?.removeAttribute('transform');
                    rest();
                    report('Crop gesture cancelled; source unchanged.');
                }
            },
            { signal },
        );
    }
    return { sync };
}
