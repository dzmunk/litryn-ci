import type { ExactInches, ImageChange, PublishingState, SignedInches } from './protocol';

type Image = PublishingState['images'][number];
type Exact = ExactInches & { negative?: boolean };
// How a placed object is addressed: its id, or `#N` for node N of this revision when it has none
// (a group or image has none, a graphic needs none). `#N` is never saved.
export const objectKey = (object: { id: string; node: number | null }) =>
    object.id || (object.node === null ? '' : `#${object.node}`);
// The tree's shape: each node's kind, parent, owner and id in order. An `#N` key is kept only
// while this is unchanged; after a structural change it may name another node.
export const treeShape = (graph: PublishingState | null) =>
    graph?.outcome === 0
        ? graph.nodes.map((n) => `${n.kind}:${n.parent}:${n.owner}:${n.id}`).join(',')
        : '';
// An exact signed rational. The browser adds and scales authored values and native output only;
// it never measures anything.
export type Rational = { n: bigint; d: bigint };
export const rational = (q: Exact): Rational => ({
    n: (q.negative ? -1n : 1n) * BigInt(q.numerator),
    d: BigInt(q.denominator),
});
const gcd = (a: bigint, b: bigint) => {
    while (b) [a, b] = [b, a % b];
    return a;
};
export function inchesOf(r: Rational): SignedInches {
    const negative = r.n < 0n;
    const magnitude = negative ? -r.n : r.n;
    const divisor = gcd(magnitude, r.d) || 1n;
    const numerator = magnitude / divisor,
        denominator = r.d / divisor;
    if (numerator > (1n << 64n) - 1n || denominator > (1n << 64n) - 1n)
        throw Error('This exact value exceeds the native range; source unchanged.');
    return {
        numerator: String(numerator),
        denominator: String(denominator),
        negative: negative && numerator !== 0n,
    };
}
export const add = (a: Rational, b: Rational): Rational => ({
    n: a.n * b.d + b.n * a.d,
    d: a.d * b.d,
});
export const subtract = (a: Rational, b: Rational): Rational => ({
    n: a.n * b.d - b.n * a.d,
    d: a.d * b.d,
});
export const times = (a: Rational, b: Rational): Rational => ({ n: a.n * b.n, d: a.d * b.d });
export const grid = (steps: number): Rational => ({ n: BigInt(steps), d: 64n });

export type Matrix = { a: number; b: number; c: number; d: number; e: number; f: number };
const IDENTITY = ['4294967296', '0', '0', '4294967296', '0', '0'];
// The accumulated native matrix of a leaf, for drawing and for mapping a gesture.
export function worldOf(graph: PublishingState, node: number | null): Matrix | null {
    const world = node === null ? null : graph.nodes?.[node]?.world;
    if (!world || world.every((value, i) => value === IDENTITY[i])) return null;
    const [a, b, c, d, e, f] = world.map((value) => Number(value) / 4294967296);
    return { a, b, c, d, e, f };
}
// Coordinates a move's delta is in: its parent's, for a group and for a leaf alike. A leaf with no
// turn or scale of its own has the same coordinates as its parent, so this is the leaf's own matrix
// there too; one that has them moves by its own `x` and `y`, which are outside them.
export function ownlyTransformed(graph: PublishingState, node: number | null): boolean {
    const effects = node === null ? null : graph.nodes?.[node]?.effects;
    return !!effects && (effects.rotation || effects.scale || effects.matrix);
}
// A group's children's coordinates on the page: its world, then its fit into its box.
export function contentOf(graph: PublishingState, node: number | null): Matrix | null {
    const content = node === null ? null : graph.nodes?.[node]?.content;
    if (!content || content.every((value, i) => value === IDENTITY[i])) return null;
    const [a, b, c, d, e, f] = content.map((value) => Number(value) / 4294967296);
    return { a, b, c, d, e, f };
}
export function moveWorld(graph: PublishingState, node: number | null): Matrix | null {
    if (!ownlyTransformed(graph, node)) return worldOf(graph, node);
    return contentOf(graph, graph.nodes?.[node!]?.parent ?? null);
}
// How visual editing reaches one frame's text. Native stops, lines and cells are in a frame's local
// coordinates; the reader maps a pointer through the inverse of this matrix and draws carets under
// it. Coordinates are Q31.32 inches.
export type FrameTextState = {
    index: number;
    id: string;
    story: string;
    page: number;
    paint: number;
    left: string;
    top: string;
    right: string;
    bottom: string;
    // Page from the frame's local coordinates, Q31.32: a, b, c, d, e, f.
    matrix: string[];
    state: 'editable' | 'refused';
    reason: string;
};
const SINGULAR =
    'This frame collapses to a line or point on the page, so there is nowhere to place a caret. Its text stays editable in Source: use Reveal source.';
const q32 = (value: { numerator: string; denominator: string }) =>
    (BigInt(value.numerator) << 32n) / BigInt(value.denominator);
export function frameTextStates(graph: PublishingState): FrameTextState[] {
    const states = graph.frames.map((frame, index): FrameTextState => {
        const world = frame.node === null ? null : graph.nodes?.[frame.node]?.world;
        // A shaped or path frame's box is its outline's bounds, which start this far from x and y.
        const x = q32(frame.lengths[0]) + BigInt(frame.frameShape?.offset[0] ?? 0),
            y = q32(frame.lengths[1]) + BigInt(frame.frameShape?.offset[1] ?? 0);
        const matrix = world ?? [...IDENTITY];
        const singular =
            BigInt(matrix[0]) * BigInt(matrix[3]) === BigInt(matrix[1]) * BigInt(matrix[2]);
        return {
            index,
            id: frame.id,
            story: graph.stories[frame.story].id,
            page: frame.page,
            paint: frame.paint,
            left: String(x),
            top: String(y),
            right: String(x + q32(frame.lengths[2])),
            bottom: String(y + q32(frame.lengths[3])),
            matrix,
            state: singular ? 'refused' : 'editable',
            reason: singular ? SINGULAR : '',
        };
    });
    return states;
}
export const matrixAttribute = (m: Matrix) => `matrix(${m.a} ${m.b} ${m.c} ${m.d} ${m.e} ${m.f})`;
// A page-space point in the object's local coordinates.
export function toLocal(m: Matrix | null, x: number, y: number) {
    if (!m) return { x, y };
    const determinant = m.a * m.d - m.b * m.c;
    if (!Number.isFinite(determinant) || !determinant)
        throw Error('This object is not invertible on the page; source unchanged.');
    const px = x - m.e,
        py = y - m.f;
    return { x: (m.d * px - m.c * py) / determinant, y: (m.a * py - m.b * px) / determinant };
}
// One gesture, in local 1/64-inch steps: the exact delta a planner adds to authored values.
export function localSteps(
    m: Matrix | null,
    from: { x: number; y: number },
    to: { x: number; y: number },
) {
    const a = toLocal(m, from.x, from.y),
        b = toLocal(m, to.x, to.y);
    return { dx: Math.round((b.x - a.x) * 64), dy: Math.round((b.y - a.y) * 64) };
}

// What native painted for an image: its frame, what shows, and the whole placed image. Read from
// the page's own tuple, in local coordinates, so a host never recomputes a placement.
export type PaintedImage = { frame: bigint[]; visible: bigint[]; image: bigint[] };
export function paintedSource(graph: PublishingState, kind: 'image' | 'graphic', row: number) {
    return (
        graph.layers.find((layer) => layer.kind === kind && layer.object === row)?.source ?? null
    );
}
export function paintedImage(
    page: Element | undefined,
    source: number | null,
): PaintedImage | null {
    if (!page || source === null) return null;
    const tuple = page.querySelector(`svg[data-image^="1 ${source} "]`)?.getAttribute('data-image');
    if (!tuple) return null;
    const v = tuple.split(' ').slice(3).map(BigInt);
    return { frame: v.slice(0, 4), visible: v.slice(4, 8), image: v.slice(8, 12) };
}
export function paintedExtent(page: Element | undefined, source: number | null) {
    if (!page || source === null) return null;
    const tuple = page
        .querySelector(`path[data-graphic^="1 ${source} "]`)
        ?.getAttribute('data-graphic');
    return tuple ? tuple.split(' ').slice(3, 7).map(BigInt) : null;
}
// A path's box on its page, in Q31.32 inches: the extremes of every end and control point of its
// painted outlines, the rule native bounds follow. Null when it paints nothing.
export function paintedOutline(page: Element | undefined, source: number | null) {
    if (!page || source === null) return null;
    const d = page.querySelector(`path[data-graphic^="1 ${source} "]`)?.getAttribute('d');
    const values = (d ?? '')
        .split(' ')
        .filter((word) => word && !'MLQCZ'.includes(word))
        .map((word) => BigInt(Math.round(Number(word) * 4294967296)));
    if (values.length < 2) return null;
    const axis = (k: number) => values.filter((_, i) => i % 2 === k);
    const least = (v: bigint[]) => v.reduce((a, b) => (b < a ? b : a));
    const most = (v: bigint[]) => v.reduce((a, b) => (b > a ? b : a));
    return [least(axis(0)), least(axis(1)), most(axis(0)), most(axis(1))];
}

const positive = (r: Rational) => r.n > 0n;
// The image's own placement, written whole: x and y, and at most one of width and height.
export function imageUpdate(
    image: Image,
    graph: PublishingState,
    lengths: (SignedInches | null)[],
): ImageChange {
    return {
        kind: 'image-edit',
        operation: 'update',
        imageId: objectKey(image),
        pageId: graph.pages[image.page].id,
        digest: image.digest,
        lengths,
    };
}
// The group that fits an image into its box, if one does: moving or sizing the image alone then
// changes nothing that shows, so the group is what moves.
export const fittingGroup = (graph: PublishingState, image: Image) =>
    image.parent !== null && graph.nodes[image.parent]?.values?.fit ? image.parent : null;
// Crop space on the page: the image's group's own coordinates, or, when a crop would wrap the image
// in a new group, its parent's.
export function cropWorld(graph: PublishingState, image: Image): Matrix | null {
    return image.group === null ? moveWorld(graph, image.node) : worldOf(graph, image.group);
}
// The window and the image's rectangle in crop space, exactly as native gives them.
export type CropFrame = { window: Rational[]; placed: Rational[] };
export function cropFrame(graph: PublishingState, image: Image): CropFrame {
    if (!positive(rational(image.window[2])) || !positive(rational(image.placed[2])))
        throw Error(
            "This image repeats from a paginate's text and is not cropped here. Crop it where it is written.",
        );
    if (image.group !== null && graph.nodes[image.group]?.values?.fit === 'stretch')
        throw Error(
            'Its group stretches this image, and a crop keeps the picture in proportion. Choose another Fit first, or edit it in Source.',
        );
    return { window: image.window.map(rational), placed: image.placed.map(rational) };
}
// One crop: the group's box with clip: bounds and no fit, and the image's x, y and width in it.
function cropChange(image: Image, window: Rational[], placed: Rational[]): ImageChange {
    if (!positive(window[2]) || !positive(window[3]))
        throw Error('The crop window must keep a positive size; source unchanged.');
    if (!positive(placed[2])) throw Error('The image must keep a positive size; source unchanged.');
    return {
        kind: 'image-edit',
        operation: 'crop',
        imageId: objectKey(image),
        window: window.map(inchesOf),
        placed: placed.slice(0, 3).map(inchesOf),
    };
}
// Dragging inside moves the image behind the window: the window stays.
export function cropMove(image: Image, frame: CropFrame, dx: number, dy: number): ImageChange {
    const [x, y, ...size] = frame.placed;
    return cropChange(image, frame.window, [add(x, grid(dx)), add(y, grid(dy)), ...size]);
}
export type CropEdge = 'left' | 'right' | 'top' | 'bottom';
// Dragging an edge changes the window and nothing else.
export function cropEdge(image: Image, frame: CropFrame, edge: CropEdge, steps: number) {
    const [x, y, width, height] = frame.window;
    const delta = grid(steps);
    const next =
        edge === 'left'
            ? [add(x, delta), y, subtract(width, delta), height]
            : edge === 'top'
              ? [x, add(y, delta), width, subtract(height, delta)]
              : edge === 'right'
                ? [x, y, add(width, delta), height]
                : [x, y, width, add(height, delta)];
    return cropChange(image, next, frame.placed);
}
// A corner scales the window and the image about the window's opposite corner, so that corner
// stays still on the page and the two keep their relation exactly.
export type CropCorner = 'nw' | 'ne' | 'sw' | 'se';
export function cropScale(image: Image, frame: CropFrame, corner: CropCorner, dx: number) {
    const [x, y, width, height] = frame.window;
    const signed = corner.includes('w') ? -dx : dx;
    const grown = add(width, grid(signed));
    if (!positive(grown))
        throw Error('The composition must keep a positive size; source unchanged.');
    const scale: Rational = { n: grown.n * width.d, d: grown.d * width.n };
    const anchor = [
        corner.includes('w') ? add(x, width) : x,
        corner.includes('n') ? add(y, height) : y,
    ];
    const scaled = (values: Rational[]) =>
        values.map((value, i) =>
            i < 2 ? add(anchor[i], times(subtract(value, anchor[i]), scale)) : times(value, scale),
        );
    return cropChange(image, scaled(frame.window), scaled(frame.placed));
}
