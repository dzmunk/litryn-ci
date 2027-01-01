// The box of an object on a page, in the coordinates its own lengths are in: what its handle draws
// round it, and what a line can be tied to.
import { paintedSource } from '../../edits/geometry';
import type { CanvasObject } from '../../edits/object_change';
import type { ExactInches, PublishingState } from '../../protocol';
import { paintedExtent, paintedImage, paintedOutline } from './painted';
import { inchesOf } from './svg';

export type Box = { x: number; y: number; width: number; height: number; shift: number[] };

// What native painted for an image, a shape or a path, Q31.32 inches.
function paintedBox(graph: PublishingState, page: SVGSVGElement, object: CanvasObject) {
    if ('digest' in object)
        return paintedImage(page, paintedSource(graph, 'image', graph.images.indexOf(object)))
            ?.visible;
    if (!('shape' in object) || (object.shape !== 'shape' && object.shape !== 'path')) return null;
    const source = paintedSource(graph, 'graphic', graph.graphics.indexOf(object));
    return object.shape === 'shape' ? paintedExtent(page, source) : paintedOutline(page, source);
}

// Selection and handles use the visible box in local coordinates, under the matrix. Native paint
// supplies what authored values do not state.
export function objectBox(graph: PublishingState, page: SVGSVGElement, object: CanvasObject): Box {
    const tuple = paintedBox(graph, page, object);
    const q32 = (value: bigint) => Number(value) / 4294967296;
    const lengths = object.lengths as (ExactInches | null)[];
    const [x, y, width, height] = tuple
        ? [q32(tuple[0]!), q32(tuple[1]!), q32(tuple[2]! - tuple[0]!), q32(tuple[3]! - tuple[1]!)]
        : lengths.map((q, i) =>
              inchesOf(q ?? lengths[i === 3 ? 2 : 3] ?? { numerator: '1', denominator: '1' }),
          );
    // A shaped or path frame's box is its outline's bounds, from that far past x and y.
    const shift =
        'story' in object && object.frameShape
            ? object.frameShape.offset.map((v) => Number(BigInt(v)) / 4294967296)
            : [0, 0];
    return { x: x!, y: y!, width: width!, height: height!, shift };
}
