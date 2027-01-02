// What a canvas gesture asks of the source: an exact displacement, as the typed intention the
// session plans against the current publication, which writes it on a step of the call's unit. The
// native graph stays read-only, and retained immutable resource and style fields stay fixed.
import { refusal } from '../messages/say';
import type {
    ExactInches,
    FrameField,
    FrameInches,
    PublishingChange,
    PublishingState,
} from '../protocol';
import {
    add,
    fittingGroup,
    grid,
    imageUpdate,
    inches,
    inchesOf,
    objectKey,
    ownlyTransformed,
    rational,
    reachable,
    STEPS,
} from './geometry';
import { followCarried, staysOnPage } from './page_carry';
import { isGroup, type CanvasGroup } from './group_choice';

export type CanvasFrame = PublishingState['frames'][number];
type Graphic = PublishingState['graphics'][number];
type Image = PublishingState['images'][number];
export type CanvasObject = CanvasFrame | Graphic | Image;
/** What a press on a page chooses: an object, or a group whole (group_choice.ts). */
export type CanvasChoice = CanvasObject | CanvasGroup;
/** Whether Enter or a double click on `o` goes into its text: a frame's, or a line's label. */
export const holdsText = (o: CanvasChoice): o is CanvasObject =>
    'story' in o || ('shape' in o && o.shape === 'line');
type Signed = ExactInches & { negative?: boolean };

/** The space between a frame's columns where none is written: 4mm (LANGUAGE §5). */
const GUTTER: ExactInches = { numerator: '20', denominator: '127' };

/** A newly drawn frame, continuing the selected thread if one was chosen. */
export function drawnFrame(
    original: PublishingState,
    pageId: string,
    q: ExactInches[],
    after: string,
): PublishingChange {
    const previous = original.frames.find((f) => f.id === after);
    return {
        kind: 'frame-create',
        pageId,
        story: previous ? original.stories[previous.story].id : '',
        after: previous?.id ?? '',
        values: {
            x: q[0],
            y: q[1],
            width: q[2],
            height: q[3],
            'inset-top': inches('0'),
            'inset-right': inches('0'),
            'inset-bottom': inches('0'),
            'inset-left': inches('0'),
            gutter: GUTTER,
        },
        columns: 1,
    };
}

/** The object of a graph that `key` names: its id, or `#N` / `@frameN` of that graph. */
export const objectByKey = (graph: PublishingState, key: string): CanvasObject | undefined =>
    [...graph.frames, ...graph.graphics, ...graph.images].find(
        (object) => objectKey(object) === key,
    );

/** The single authored object of a style or mask control. Artwork uses and
 * groups have tree rows, but no separate frame, image or graphic record. */
export function appearanceNode(graph: PublishingState, key: string) {
    if (key.startsWith('#')) {
        const at = Number(key.slice(1));
        const node = graph.nodes[at];
        if (node?.kind === 'group' || node?.use) return at;
    }
    return objectByKey(graph, key)?.node ?? null;
}

/** An object transform edits this group, or creates one when the object has
 * siblings or stands alone on the page. A generated frame has no declaration. */
export function transformTarget(graph: PublishingState, index: number) {
    const node = graph.nodes[index];
    if (!node || graph.owners[node.owner]?.kind !== 'page') return null;
    if (node.kind === 'frame') {
        if (!graph.frames.some((f) => f.node === index && !f.generated)) return null;
    } else if (node.kind !== 'image' && node.kind !== 'graphic') return null;
    const parent = node.parent === null ? null : graph.nodes[node.parent];
    if (parent?.values?.arrange && parent.values.arrange !== 'none') return null;
    const group =
        parent?.kind === 'group' && node.parent === index - 1 && parent.end === node.end
            ? parent
            : null;
    return { node, group };
}

/** One new wrapper changes an unnamed child's ordinal. Only follow the next
 * source revision, with the expected group in the same position. An image edit
 * can change the declaration itself so match its resource independently. */
export function followObject(
    graph: PublishingState,
    change: PublishingChange,
    live: { document: string; revision: string },
) {
    const carried = followCarried(graph, change, live);
    if (carried) return carried;
    const wraps =
        change.kind === 'page-tree' &&
        (change.action === 'transform'
            ? change.value !== null
            : change.action === 'mask' && !!change.name);
    const from = wraps ? change.ids[0] : change.kind === 'image-edit' ? change.imageId : '';
    if (!from?.startsWith('#')) return null;
    const index = Number(from.slice(1));
    const leaf = graph.nodes[index];
    let digest: string | undefined;
    if (wraps) {
        const target = transformTarget(graph, index);
        if (!target || target.group) return null;
    } else if (change.kind === 'image-edit') {
        const image = graph.images.find((row) => objectKey(row) === from);
        if (!image || image.group !== null) return null;
        const boxed = image.parent !== null && !!graph.nodes[image.parent]?.values?.box;
        if (
            change.operation !== 'crop' &&
            !(change.operation === 'fit' && change.fit !== 'none' && !boxed)
        )
            return null;
        digest = image.digest;
    }
    const to = '#' + (index + 1);
    const count = graph.nodes.length;
    const expected = live.document + ':' + (BigInt(live.revision) + 1n);
    function followed(next: PublishingState, key: string) {
        if (key !== expected || next.outcome !== 0 || next.nodes.length !== count + 1) return null;
        const group = next.nodes[index];
        const node = next.nodes[index + 1];
        if (
            group?.kind !== 'group' ||
            group.parent !== leaf.parent ||
            node?.parent !== index ||
            group.end !== node.end ||
            node.kind !== leaf.kind ||
            node.owner !== leaf.owner
        )
            return null;
        if (
            wraps
                ? node.reveal.length !== leaf.reveal.length
                : next.images.find((row) => objectKey(row) === to)?.digest !== digest
        )
            return null;
        return { from, to };
    }
    followed.fromKey = live.document + ':' + live.revision;
    return followed;
}

/** Only a frame written in the current page tree owns its wrap-ignore option. */
export function wrapFrame(graph: PublishingState, key: string) {
    return key
        ? graph.frames.find(
              (f) =>
                  !f.generated &&
                  f.node !== null &&
                  objectKey(f) === key &&
                  graph.nodes[f.node]?.kind === 'frame',
          )
        : undefined;
}

/** What text wraps under `key`, an object of a page's tree or an artwork's, or the decorations
 * entry behind a derived instance. The decoration index is never a general-purpose edit key. */
export function wrapNode(graph: PublishingState, key: string, decoration?: number) {
    const index = decoration ?? appearanceNode(graph, key);
    if (index === null) return null;
    const node = graph.nodes[index];
    if (!node?.values) return null;
    if (decoration !== undefined)
        return !key && node.kind === 'instance' && node.artwork !== undefined && !node.use
            ? node
            : null;
    return node.kind === 'graphic' || node.kind === 'image' || node.kind === 'group' || node.use
        ? node
        : null;
}

const signed = (value: Signed) => (value.negative ? -1n : 1n) * BigInt(value.numerator);
const positive = (q: Signed) => !q.negative && q.numerator !== '0';

// The exact value `delta` steps from `value`, in lowest terms.
function displace(value: Signed, delta: number) {
    const inch = BigInt(STEPS);
    let numerator = signed(value) * inch + BigInt(reachable(delta)) * BigInt(value.denominator);
    let denominator = BigInt(value.denominator) * inch;
    const negative = numerator < 0n;
    if (negative) numerator = -numerator;
    let a = numerator,
        b = denominator;
    while (b) [a, b] = [b, a % b];
    numerator /= a;
    denominator /= a;
    if (numerator > (1n << 64n) - 1n || denominator > (1n << 64n) - 1n)
        throw refusal('edits.too-large');
    return { numerator: String(numerator), denominator: String(denominator), negative };
}

/** The move of the page tree's object `key` by (dx, dy) steps, in its parent's coordinates, as
 * Layers' Move By writes it. */
export const translation = (key: string, dx: number, dy: number): PublishingChange => ({
    kind: 'page-tree',
    action: 'translate',
    ids: [key],
    dx: inchesOf(grid(dx)),
    dy: inchesOf(grid(dy)),
});

// A move writes the image's x and y. A resize writes one side, the one written when a drag moves
// along it, and the other follows the picture's proportions; at its natural size the side starts
// from the size native placed. A group that fits the image places it, so that group is what moves:
// the drag translates the group, as Layers' move of it would, and the image's bytes stay.
function imageChange(
    object: Image,
    graph: PublishingState,
    dx: number,
    dy: number,
    resize: boolean,
    page: number,
): PublishingChange {
    const fitting = fittingGroup(graph, object);
    if (fitting !== null && !resize)
        return translation(
            objectKey({ id: graph.nodes[fitting]?.id ?? '', node: fitting }),
            dx,
            dy,
        );
    if ((dx || dy) && fitting !== null) throw refusal('edits.image-fitted');
    const lengths = [...object.lengths];
    if (!resize) {
        lengths[0] = displace(object.lengths[0]!, dx);
        lengths[1] = displace(object.lengths[1]!, dy);
        return imageUpdate(object, graph, lengths, page);
    }
    const side = (object.lengths[3] ? dy !== 0 : dx === 0) ? 3 : 2;
    const size = object.lengths[side] ?? object.placed[side];
    const next = add(rational(size), grid(side === 2 ? dx : dy));
    if (next.n <= 0n || !positive(size)) throw refusal('edits.keep-size');
    lengths[2] = lengths[3] = null;
    lengths[side] = inchesOf(next);
    return imageUpdate(object, graph, lengths);
}

// A rectangle, ellipse or line: a move displaces x and y, a resize the width and height (a line's
// second endpoint, which may lie on either side of the first). A shape or path moves as a whole:
// its size is its declaration's.
function graphicChange(
    object: Graphic,
    graph: PublishingState,
    dx: number,
    dy: number,
    resize: boolean,
    page: number,
): PublishingChange {
    if (object.shape === 'shape' || object.shape === 'path') {
        if (resize) throw refusal(object.shape === 'path' ? 'edits.path-size' : 'edits.shape-size');
        return translation(objectKey(object), dx, dy);
    }
    const lengths = object.lengths.map((q) => ({
        ...q,
        negative: 'negative' in q && q.negative === true,
    }));
    const line = object.shape === 'line';
    const tied = resize ? object.line?.to : object.line?.from;
    if (tied) throw refusal('edits.line-tied', { object: tied.object });
    [dx, dy].forEach((delta, i) => {
        const at = i + (resize ? 2 : 0),
            q = displace(lengths[at]!, delta);
        if (resize && !line && (q.negative || q.numerator === '0'))
            throw refusal('edits.keep-size');
        lengths[at] = q;
    });
    if (line && lengths[2]!.numerator === '0' && lengths[3]!.numerator === '0')
        throw refusal('edits.line-ends');
    return {
        kind: 'graphic-edit',
        operation: 'update',
        graphicId: objectKey(object),
        pageId: graph.pages[page]!.id,
        shape: object.shape,
        lengths,
        rgb: [...object.rgb],
    };
}

/** The fields a gesture would overwrite that read a shared value. A gesture never replaces a
 * relationship by itself: the author chooses, and the native planners refuse regardless. */
export function gestureRelationships(
    object: CanvasChoice,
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

/** The change moving (or, with `resize`, resizing) an object by (dx, dy) steps, in the coordinates
 * its source values use; moved onto another page `page` (by its index), (dx, dy) reach its place
 * there, in that page's coordinates (`staysOnPage` says which objects go). A group moves whole, in
 * its parent's coordinates, as Layers' Move By moves it. */
export function objectChange(
    object: CanvasChoice,
    graph: PublishingState,
    dx: number,
    dy: number,
    resize: boolean,
    page = object.page,
): PublishingChange {
    if (isGroup(object)) return translation(objectKey(object), dx, dy);
    if (page !== object.page && !resize) {
        const why = staysOnPage(graph, object, page);
        if (why) throw why;
        return 'digest' in object
            ? imageChange(object, graph, dx, dy, false, page)
            : graphicChange(object as Graphic, graph, dx, dy, false, page);
    }
    if (!resize && 'node' in object && ownlyTransformed(graph, object.node))
        return translation(objectKey(object), dx, dy);
    if ('story' in object)
        return {
            kind: 'frame-geometry',
            frame: object.id,
            values: frameDisplacement(object, dx, dy, resize),
        };
    if ('digest' in object) return imageChange(object, graph, dx, dy, resize, object.page);
    return graphicChange(object, graph, dx, dy, resize, object.page);
}

/** A frame's new x and y (or width and height), preserving each exact fraction. A size
 * that is its text's (`wide`, `grow`) stays so in a resize. */
export function frameDisplacement(frame: CanvasFrame, dx: number, dy: number, resize: boolean) {
    const values: Partial<Record<FrameField, FrameInches>> = {};
    for (const [index, delta] of [
        [resize ? 2 : 0, dx],
        [resize ? 3 : 1, dy],
    ] as const) {
        if (resize && (index === 3 ? frame.grow : frame.wide)) continue;
        const q = displace(frame.lengths[index]!, delta);
        if (resize && (q.negative || q.numerator === '0')) throw refusal('edits.keep-size');
        // A frame moves off its page's top left, into its bleed, as any object does.
        values[(['x', 'y', 'width', 'height'] as const)[index]] = {
            numerator: q.numerator,
            denominator: q.denominator,
            ...(q.negative ? { negative: true } : {}),
        };
    }
    if (!Object.keys(values).length) throw refusal('edits.text-sized');
    return values;
}
