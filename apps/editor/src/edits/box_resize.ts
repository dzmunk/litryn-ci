// An edge drag on a fixed page changes position and size as one intention.
// Derive both from the original fractions, never from the outline on screen.
import type { PublishingChange, PublishingState, SignedInches } from '../protocol';
import { refusal } from '../messages/say';
import type { CanvasObject } from './object_change';
import {
    add,
    fittingGroup,
    grid,
    imageUpdate,
    inchesOf,
    objectKey,
    rational,
    times,
    type Rational,
} from './geometry';

type Side = 0 | 1 | 2;
export type BoxGrip = { across: Side; down: Side };
export type BoxDrag = {
    grip: BoxGrip;
    dx: number;
    dy: number;
    centred: boolean;
    proportional: boolean;
};

export function boxMode(graph: PublishingState, object: CanvasObject) {
    if ('story' in object) return object.grow || object.frameShape ? null : 'size';
    if ('digest' in object)
        return fittingGroup(graph, object) === null && object.placed?.length === 4 ? 'scale' : null;
    return object.shape === 'rectangle' || object.shape === 'ellipse' ? 'size' : null;
}

const abs = (q: Rational) => ({ n: q.n < 0n ? -q.n : q.n, d: q.d });
const neg = (q: Rational) => ({ n: -q.n, d: q.d });
function grown(old: Rational, side: Side, delta: number, centred: boolean) {
    if (!Number.isSafeInteger(delta) || Math.abs(delta) > 64000000)
        throw refusal('edits.too-large');
    if (!side) return old;
    return add(old, grid(delta * (side === 1 ? -1 : 1) * (centred ? 2 : 1)));
}

// With Shift the greater of the held axes' two scales determines both.
// The opposite edge stays fixed after crossing. An unheld axis keeps its center.
export function sizedBox(original: SignedInches[], drag: BoxDrag) {
    const sides = [drag.grip.across, drag.grip.down];
    const starts = original.slice(0, 2).map(rational);
    const sizes = original.slice(2, 4).map(rational);
    const grownSizes = sizes.map((q, i) => grown(q, sides[i], i ? drag.dy : drag.dx, drag.centred));
    if (sizes.some((q) => q.n <= 0n) || grownSizes.some((q) => !q.n))
        throw refusal('edits.keep-size');
    let scale = grid(0);
    if (drag.proportional)
        for (const [i, size] of sizes.entries()) {
            if (!sides[i]) continue;
            const ratio = times(abs(grownSizes[i]), { n: size.d, d: size.n });
            if (ratio.n * scale.d > scale.n * ratio.d) scale = ratio;
        }
    const result = original.slice();
    const fields = new Set<string>();
    const set = (index: number, q: Rational) => {
        const was = rational(original[index]);
        if (was.n * q.d === q.n * was.d) return;
        fields.add(['x', 'y', 'width', 'height'][index]);
        result[index] = inchesOf(q);
    };
    for (const [i, old] of sizes.entries()) {
        const extent = drag.proportional ? times(old, scale) : abs(grownSizes[i]);
        const side = sides[i];
        const reversed = grownSizes[i].n < 0n;
        let shift = add(old, neg(extent));
        if (!side || drag.centred) shift = times(shift, { n: 1n, d: 2n });
        else if (reversed) shift = side === 1 ? old : neg(extent);
        else if (side === 2) shift = grid(0);
        set(i, add(starts[i], shift));
        set(i + 2, extent);
    }
    return { result, fields };
}

export function resizedPlacement(graph: PublishingState, object: CanvasObject, drag: BoxDrag) {
    const mode = boxMode(graph, object);
    if (!mode) throw refusal('canvas.select-again');
    const original =
        'digest' in object ? object.lengths.map((q, i) => q ?? object.placed[i]) : object.lengths;
    const { result, fields } = sizedBox(original, {
        ...drag,
        proportional: mode === 'scale' || drag.proportional,
    });
    if (!fields.size) return null;
    const key = objectKey(object);
    let intention: PublishingChange;
    if ('story' in object) {
        const values = Object.fromEntries(
            ['x', 'y', 'width', 'height'].flatMap((f, i) =>
                fields.has(f) ? [[f, result[i]]] : [],
            ),
        );
        intention = { kind: 'frame-geometry', frame: object.id, values };
    } else if ('digest' in object) {
        const height = !!object.lengths[3];
        fields.delete(height ? 'width' : 'height');
        intention = imageUpdate(object, graph, [
            result[0],
            result[1],
            height ? null : result[2],
            height ? result[3] : null,
        ]);
    } else {
        if (object.shape !== 'rectangle' && object.shape !== 'ellipse')
            throw refusal('canvas.select-again');
        intention = {
            kind: 'graphic-edit',
            operation: 'update',
            graphicId: key,
            pageId: graph.pages[object.page].id,
            shape: object.shape,
            lengths: result,
            rgb: [...object.rgb],
        };
    }
    return { intention, fields, key };
}

export function resizeBox(graph: PublishingState, object: CanvasObject, drag: BoxDrag) {
    const placement = resizedPlacement(graph, object, drag);
    if (!placement) return null;
    const { intention, fields, key } = placement;
    return {
        intention,
        bound: graph.bindings.filter((b) => b.owner === key && fields.has(b.field)),
    };
}
