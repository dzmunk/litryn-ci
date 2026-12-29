// What the Crop tool draws: the image's whole placement faintly behind its window, in crop space
// (its group's coordinates, or its parent's when a crop wraps it), the window and its eight
// handles. A preview moves only these; nothing here decides what the source says.
import {
    matrixAttribute,
    objectKey,
    paintedSource,
    STEPS,
    type CropCorner,
    type CropEdge,
    type CropFrame,
    type Matrix,
    type Rational,
} from '../../edits/geometry';
import type { PublishingState } from '../../protocol';
import type { Installation } from './installation';
import { setAttributes, setStyle } from './svg';

export type CropPart =
    | { kind: 'inside' }
    | { kind: 'edge'; edge: CropEdge }
    | { kind: 'corner'; corner: CropCorner };
export interface CropView {
    layer: SVGGElement;
    /** The picture behind the window, which a move of the inside shifts. */
    behind: SVGGraphicsElement | null;
    parts: Map<Element, CropPart>;
    /** Shows the window where the source places it. */
    rest(): void;
    /** Shows a drag of `part` by (dx, dy) steps. */
    preview(part: CropPart, dx: number, dy: number): void;
}
type Box = { x: number; y: number; width: number; height: number };

const decimal = (value: Rational) => Number(value.n) / Number(value.d);
const middle = (a: number, b: number) => a + b / 2;
const HANDLES: [CropPart, string, (box: Box) => number[], string][] = [
    [{ kind: 'edge', edge: 'left' }, 'ew-resize', (b) => [b.x, middle(b.y, b.height)], 'left'],
    [
        { kind: 'edge', edge: 'right' },
        'ew-resize',
        (b) => [b.x + b.width, middle(b.y, b.height)],
        'right',
    ],
    [{ kind: 'edge', edge: 'top' }, 'ns-resize', (b) => [middle(b.x, b.width), b.y], 'top'],
    [
        { kind: 'edge', edge: 'bottom' },
        'ns-resize',
        (b) => [middle(b.x, b.width), b.y + b.height],
        'bottom',
    ],
    [{ kind: 'corner', corner: 'nw' }, 'nwse-resize', (b) => [b.x, b.y], 'nw'],
    [{ kind: 'corner', corner: 'ne' }, 'nesw-resize', (b) => [b.x + b.width, b.y], 'ne'],
    [{ kind: 'corner', corner: 'sw' }, 'nesw-resize', (b) => [b.x, b.y + b.height], 'sw'],
    [{ kind: 'corner', corner: 'se' }, 'nwse-resize', (b) => [b.x + b.width, b.y + b.height], 'se'],
];

/** Draws the Crop tool's layer for image `row` on its page. */
export function cropView(
    inst: Installation,
    image: PublishingState['images'][number],
    row: number,
    crop: CropFrame,
    world: Matrix | null,
): CropView {
    const page = inst.pages[image.page]!;
    const key = objectKey(image);
    const layer = inst.take(page, `crop/${key}`, 'g');
    setAttributes(layer, {
        'data-publishing-crop': key,
        transform: world ? matrixAttribute(world) : null,
    });
    setStyle(layer, { 'touch-action': 'none' });
    const source = paintedSource(inst.context.graph, 'image', row);
    const copies = hidden(page, source, crop.placed.map(decimal));
    if (copies.drawing) inst.keepCopy(layer, 'drawing', copies.drawing);
    const behind = copies.behind && inst.keepCopy(layer, 'behind', copies.behind);
    const { parts, place } = cropWindow(inst, layer);
    const [x, y, width, height] = crop.window.map(decimal) as [number, number, number, number];
    const view: CropView = {
        layer,
        behind,
        parts,
        rest: () => place({ x, y, width, height }),
        preview: (part, dx, dy) => preview(view, place, [x, y, width, height], part, dx, dy),
    };
    view.rest();
    return view;
}

function cropWindow(inst: Installation, layer: SVGGElement) {
    const frame = inst.take(layer, 'window', 'rect');
    setAttributes(frame, {
        fill: 'transparent',
        stroke: '#a64406',
        'stroke-width': '.015625',
        'data-publishing-crop-window': 'true',
    });
    setStyle(frame, { cursor: 'grab' });
    const parts = new Map<Element, CropPart>([[frame, { kind: 'inside' }]]);
    const handles: { element: SVGRectElement; at: (box: Box) => number[] }[] = [];
    for (const [part, cursor, at, name] of HANDLES) {
        const element = inst.take(layer, `handle/${name}`, 'rect');
        setAttributes(element, {
            width: '.1',
            height: '.1',
            fill: '#fff',
            stroke: '#a64406',
            'stroke-width': '.015625',
            'data-publishing-crop-handle': name,
        });
        setStyle(element, { cursor });
        parts.set(element, part);
        handles.push({ element, at });
    }
    const place = (box: Box) => {
        setAttributes(frame, box);
        for (const handle of handles) {
            const [left, top] = handle.at(box);
            setAttributes(handle.element, { x: left! - 0.05, y: top! - 0.05 });
        }
    };
    return { parts, place };
}

function preview(
    view: CropView,
    place: (box: Box) => void,
    [x, y, w, h]: [number, number, number, number],
    part: CropPart,
    dx: number,
    dy: number,
) {
    const sx = dx / STEPS,
        sy = dy / STEPS;
    if (part.kind === 'inside') {
        view.behind?.setAttribute('transform', `translate(${sx} ${sy})`);
        return;
    }
    if (part.kind === 'edge') {
        if (part.edge === 'left') place({ x: x + sx, y, width: w - sx, height: h });
        else if (part.edge === 'right') place({ x, y, width: w + sx, height: h });
        else if (part.edge === 'top') place({ x, y: y + sy, width: w, height: h - sy });
        else place({ x, y, width: w, height: h + sy });
        return;
    }
    const west = part.corner.includes('w'),
        north = part.corner.includes('n');
    const grown = w + (west ? -sx : sx);
    const scale = grown / w;
    place({
        x: west ? x + w - grown : x,
        y: north ? y + h - h * scale : y,
        width: grown,
        height: h * scale,
    });
}

// What the window hides, faintly: the same native bytes, at the image's rectangle in crop space;
// in sections paint a file's picture is a <use> of its one definition. A placed SVG's place is
// empty: its drawing is native paint after it (placedDrawing).
function hidden(page: SVGSVGElement, source: number | null, placed: number[]) {
    const drawing = source === null ? null : placedDrawing(page, String(source), placed);
    if (drawing) return { drawing, behind: null };
    const at = `svg[data-image^="1 ${source} "]`;
    const ghost = page.querySelector(`${at} > image, ${at} > use`);
    const behind = ghost ? (ghost.cloneNode(false) as SVGGraphicsElement) : null;
    if (behind) placeBehind(behind, placed);
    return { drawing: null, behind };
}

// A turned picture (an EXIF orientation) keeps its turn: the stored picture from the origin, a
// quarter turn swapping its sides, moved so what shows fills the rectangle.
function placeBehind(behind: SVGGraphicsElement, [x, y, width, height]: number[]) {
    behind.removeAttribute('filter');
    const box = (values: number[]) =>
        values.forEach((value, i) =>
            behind.setAttribute(['x', 'y', 'width', 'height'][i]!, String(value)),
        );
    const turn = /^matrix\((\S+) (\S+) (\S+) (\S+) /.exec(behind.getAttribute('transform') ?? '');
    if (turn) {
        const [a, b, c, d] = turn.slice(1, 5).map(Number) as [number, number, number, number];
        const [across, down] = a === 0 ? [height!, width!] : [width!, height!];
        const e = x! - Math.min(0, a * across) - Math.min(0, c * down);
        const f = y! - Math.min(0, b * across) - Math.min(0, d * down);
        box([0, 0, across, down]);
        behind.setAttribute('transform', `matrix(${a} ${b} ${c} ${d} ${e} ${f})`);
    } else box([x!, y!, width!, height!]);
    setAttributes(behind, { opacity: '.35', 'pointer-events': 'none' });
    behind.dataset.publishingCropBehind = 'true';
}

/* A placed SVG's drawing, faintly: a copy of the scope that maps its user units onto the image's
 * rectangle (inside the scope clipping it to its window, both after its empty place, every path
 * of it carrying the image's source), moved so that rectangle is `placed` (x, y, width, height
 * in crop space, the place's own coordinates). Its copies hold no record names or ids, so nothing
 * reads them as paint. Null for a picture that is no drawing. */
function placedDrawing(
    page: SVGSVGElement,
    source: string,
    placed: number[],
): SVGGraphicsElement | null {
    const place = page.querySelector(`svg[data-image^="1 ${source} "]`);
    const path = page.querySelector(`g[data-scope] path[data-graphic^="1 ${source} "]`);
    if (!place || !path) return null;
    // The scope clipping it to its window is its place's sibling; the drawing's scope its child.
    let window: Element | null = path;
    while (window && window.parentElement !== place.parentElement) window = window.parentElement;
    const scope = window?.firstElementChild;
    if (!window?.matches('g[data-scope]') || !scope?.matches('g[data-scope][transform]'))
        return null;
    const map = /^matrix\((\S+) (\S+) (\S+) (\S+) (\S+) (\S+)\)$/.exec(
        scope.getAttribute('transform') ?? '',
    );
    // The image's rectangle as painted: the last four of its place's numbers, Q31.32.
    const box = (place.getAttribute('data-image') ?? '')
        .split(' ')
        .slice(-4)
        .map((n) => Number(n) / 4294967296);
    if (!map || box.length !== 4 || !(box[2]! > box[0]!) || !(box[3]! > box[1]!)) return null;
    const [a, b, c, d, e, f] = map.slice(1).map(Number) as number[];
    const [x, y, width, height] = placed as [number, number, number, number];
    const sx = width / (box[2]! - box[0]!),
        sy = height / (box[3]! - box[1]!);
    const copy = scope.cloneNode(true) as SVGGraphicsElement;
    for (const element of [copy, ...copy.querySelectorAll('*')])
        for (const name of [
            'id',
            'data-graphic',
            'data-scope',
            'data-figure',
            'data-object',
            'data-free',
        ])
            element.removeAttribute(name);
    copy.setAttribute(
        'transform',
        `matrix(${sx * a!} ${sy * b!} ${sx * c!} ${sy * d!} ${sx * (e! - box[0]!) + x} ${sy * (f! - box[1]!) + y})`,
    );
    setAttributes(copy, { opacity: '.35', 'pointer-events': 'none' });
    copy.dataset.publishingCropBehind = 'true';
    return copy;
}
