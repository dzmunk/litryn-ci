import { LIMIT } from '../../host/protocol_constants.mjs';
import { refusal, say } from '../messages/say';
import type { ExactInches, ImageChange, PublishingState, SignedInches } from '../protocol';

/** A declared artwork's name: no `@artworkN`, an artwork no declaration names (a one-off mask, a
 * shape in text), which nothing may name. */
export function declaredArtwork(id: string) {
    return id !== '' && !id.startsWith('@');
}

export function signedInches(text: string): SignedInches {
    const trimmed = text.trim();
    const negative = trimmed.startsWith('-');
    const exact = inches(negative ? trimmed.slice(1) : trimmed);
    return { ...exact, negative: negative && exact.numerator !== '0' };
}

// Parse UI quantities exactly. Native schema/planning still owns geometry.
export function inches(text: string): ExactInches {
    const spelling = text.trim().replace(/\s*\/\s*/, '/');
    if (!/^[0-9]{1,20}(?:\.[0-9]{1,12}|\/[0-9]{1,20})?$/.test(spelling))
        throw refusal('publishing.number');
    const [whole, fraction] = spelling.split('.');
    const parts = spelling.split('/');
    let numerator = BigInt(fraction === undefined ? parts[0] : whole + fraction);
    let denominator =
        fraction === undefined ? BigInt(parts[1] ?? '1') : 10n ** BigInt(fraction.length);
    if (!denominator) throw refusal('publishing.number');
    let a = numerator,
        b = denominator;
    while (b) {
        const remainder = a % b;
        a = b;
        b = remainder;
    }
    numerator /= a;
    denominator /= a;
    if (numerator > (1n << 64n) - 1n || denominator > (1n << 64n) - 1n)
        throw refusal('publishing.number-too-large');
    return { numerator: String(numerator), denominator: String(denominator) };
}

type Image = PublishingState['images'][number];
type Exact = ExactInches & { negative?: boolean };
// How a placed object is addressed: its id, or `#N` for node N of this revision when it has none
// (a group or image has none, a graphic needs none). `#N` is never saved.
export const objectKey = (object: { id: string; node: number | null }) =>
    object.id || (object.node === null ? '' : `#${object.node}`);
/** What deleting a selected object deletes: a picture with the group that holds it alone (the one
 * its fit or clip made), else the object itself. */
export function deletedKey(
    graph: PublishingState,
    object: { id: string; node: number | null; digest?: unknown },
) {
    const parent =
        'digest' in object && object.node !== null ? graph.nodes[object.node]?.parent : null;
    const group = parent === null || parent === undefined ? undefined : graph.nodes[parent];
    const alone =
        group?.kind === 'group' && graph.nodes.filter((n) => n.parent === parent).length === 1;
    return alone ? group.id || `#${parent}` : objectKey(object);
}
// The tree's shape: each node's index, kind, parent, owner and id in order. An `#N` key is kept
// only while this is unchanged; after a structural change it may name another node. The nodes of
// an instance a use's inputs draw (`@instanceN`) are derived, not written: a use giving other
// values changes none of the source's keys.
export const treeShape = (graph: PublishingState | null) =>
    graph?.outcome === 0
        ? graph.nodes
              .flatMap((n, at) =>
                  graph.owners?.[n.owner]?.id.startsWith('@instance')
                      ? []
                      : [`${at}:${n.kind}:${n.parent}:${n.owner}:${n.id}`],
              )
              .join(',')
        : '';
// A name the graph numbers in source order among the id-less elements of its kind: an id-less
// frame `@frameN` and its text `@@frameN`, page `@pageN`, paginate `@paginateN` and its text
// `@@paginateN`, spread `@spreadN`, alone or inside a key (`@region:@paginate2`, a generated
// page `@@paginate1/3`). Like `#N`, such a name holds for one revision only: an id-less element
// written before it renumbers it (PUBLISHING "Paginate and page order").
export const ordinalKey = (key: string) =>
    /@(?:frame|page|paginate|spread)[1-9][0-9]*(?![A-Za-z0-9_-])/.test(key);
// The owners (pages, paginates, artworks and spreads, in source order, with their ids): what a
// page's, paginate's or spread's ordinal name is numbered against, kept while the tree inside
// them changes.
const ownerShape = (graph: PublishingState | null) =>
    graph?.outcome === 0 ? (graph.owners ?? []).map((o) => `${o.kind}:${o.id}`).join(',') : '';
/** Whether a page's ordinal name (`@pageN`) still holds in each graph read: false once the owners
 * changed from the graph read before. */
export function ownersKept() {
    let last = '';
    return (graph: PublishingState | null) => last === (last = ownerShape(graph));
}
// What every ordinal name is numbered against: the tree's shape, its owners and the source's
// frames. An ordinal name is kept while this holds; after it changes, the name may stand for
// another element. Generated frames and pages are left out, so text flowing onto another page
// keeps it.
export const ordinalShape = (graph: PublishingState | null) =>
    graph?.outcome === 0
        ? [
              treeShape(graph),
              ownerShape(graph),
              (graph.frames ?? [])
                  .filter((f) => !f.generated)
                  .map((f) => f.id)
                  .join(','),
          ].join('|')
        : '';
/** What the ordinal names in `key` are numbered against on `graph`: a frame's the whole ordinal
 * shape, a page's, paginate's or spread's the owners alone, which an object drawn on a page or
 * text typed in it leaves as they are. */
export const ordinalsOf = (graph: PublishingState | null, key: string) =>
    /@frame[1-9]/.test(key) ? ordinalShape(graph) : ownerShape(graph);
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
        throw refusal('edits.too-large');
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
/** A gesture's steps to an inch: the pointer's place is read to one, finer than the step any unit
 * is written in, so each of those can be reached; an arrow key moves a sixty-fourth of an inch
 * and, with Shift, an eighth. */
export const STEPS = LIMIT.steps;
export const grid = (steps: number): Rational => ({ n: BigInt(steps), d: BigInt(STEPS) });
/** The farthest a gesture reaches, a million inches. */
const FARTHEST = STEPS * 1e6;
export function reachable(steps: number) {
    if (!Number.isSafeInteger(steps) || Math.abs(steps) > FARTHEST)
        throw refusal('edits.too-large');
    return steps;
}

/** The picture `key` names. */
export const imageOf = (graph: PublishingState, key: string) =>
    graph.images.find((image) => objectKey(image) === key);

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
const q32 = (value: { numerator: string; denominator: string; negative?: boolean }) =>
    ((value.negative ? -1n : 1n) * (BigInt(value.numerator) << 32n)) / BigInt(value.denominator);
// Read once for the tables they are made of, which a graph read again keeps where nothing in them
// changed (core/graph_tables.ts): every caret moved asks for them, and every letter typed.
const textStates = new WeakMap<
    PublishingState['frames'],
    Pick<PublishingState, 'nodes' | 'stories'> & { states: FrameTextState[] }
>();
export function frameTextStates(graph: PublishingState): FrameTextState[] {
    const { frames, nodes, stories } = graph,
        read = textStates.get(frames);
    if (read && read.nodes === nodes && read.stories === stories) return read.states;
    const states = frames.map((frame, index): FrameTextState => {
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
            reason: singular ? say('edits.frame-flat') : '',
        };
    });
    textStates.set(frames, { nodes, stories, states });
    return states;
}
export const matrixAttribute = (m: Matrix) => `matrix(${m.a} ${m.b} ${m.c} ${m.d} ${m.e} ${m.f})`;
// A page-space point in the object's local coordinates.
/** The point of the page that local point (x, y) is under `m`. */
export const onPage = (m: Matrix | null, { x, y }: { x: number; y: number }) =>
    m ? { x: m.a * x + m.c * y + m.e, y: m.b * x + m.d * y + m.f } : { x, y };

export function toLocal(m: Matrix | null, x: number, y: number) {
    if (!m) return { x, y };
    const determinant = m.a * m.d - m.b * m.c;
    if (!Number.isFinite(determinant) || !determinant) throw refusal('edits.flat-object');
    const px = x - m.e,
        py = y - m.f;
    return { x: (m.d * px - m.c * py) / determinant, y: (m.a * py - m.b * px) / determinant };
}
// One gesture, in local steps: the exact delta a planner adds to authored values.
export function localSteps(
    m: Matrix | null,
    from: { x: number; y: number },
    to: { x: number; y: number },
) {
    const a = toLocal(m, from.x, from.y),
        b = toLocal(m, to.x, to.y);
    return { dx: Math.round((b.x - a.x) * STEPS), dy: Math.round((b.y - a.y) * STEPS) };
}

// The painted layer of an image or graphic row: the source its paint tuple names.
export function paintedSource(graph: PublishingState, kind: 'image' | 'graphic', row: number) {
    return (
        graph.layers.find((layer) => layer.kind === kind && layer.object === row)?.source ?? null
    );
}

const positive = (r: Rational) => r.n > 0n;
// The image's own placement, written whole: x and y, and at most one of width and height.
export function imageUpdate(
    image: Image,
    graph: PublishingState,
    lengths: (SignedInches | null)[],
    page = image.page,
): ImageChange {
    return {
        kind: 'image-edit',
        operation: 'update',
        imageId: objectKey(image),
        pageId: graph.pages[page]!.id,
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
        throw refusal('edits.crop-repeated');
    if (image.group !== null && graph.nodes[image.group]?.values?.fit === 'stretch')
        throw refusal('edits.crop-stretched');
    return { window: image.window.map(rational), placed: image.placed.map(rational) };
}
// One crop: the group's box with clip: bounds and no fit, and the image's x, y and width in it.
function cropChange(image: Image, window: Rational[], placed: Rational[]): ImageChange {
    if (!positive(window[2]) || !positive(window[3])) throw refusal('edits.crop-empty');
    if (!positive(placed[2])) throw refusal('edits.keep-size');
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
    if (!positive(grown)) throw refusal('edits.crop-empty');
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
