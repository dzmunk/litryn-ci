// Duplicate retains the source object's fields and moves the copy a quarter inch.
import type {
    ExactInches,
    FrameField,
    PublishingChange,
    PublishingState,
    SignedInches,
} from '../protocol';
import { say } from '../messages/say';
import { add, grid, inchesOf, objectKey, ownlyTransformed, rational } from './geometry';
import { type CanvasObject, objectChange } from './object_change';

const frameFields: FrameField[] = ['x', 'y', 'width', 'height', 'inset', 'gutter'];

export function duplicateObject(
    graph: PublishingState,
    object: CanvasObject,
): PublishingChange | string {
    if ('story' in object) {
        const displaced = objectChange(object, graph, 16, 16, false);
        if (displaced.kind !== 'frame-geometry') return say('publishing.duplicate-tree');
        const values = Object.fromEntries(
            frameFields.map((f, i) => [f, displaced.values[f] ?? object.lengths[i]]),
        ) as Record<FrameField, ExactInches>;
        return {
            kind: 'frame-create',
            pageId: graph.pages[object.page].id,
            story: graph.stories[object.story].id,
            after: object.id,
            values,
            columns: object.columns,
        };
    } else if ('digest' in object) {
        // A copy of the image itself, a quarter inch on: a group fitting or clipping it
        // stays with the original.
        if (ownlyTransformed(graph, object.node)) {
            return say('publishing.duplicate-transformed');
        }
        const offset = (q: SignedInches) => inchesOf(add(rational(q), grid(16)));
        return {
            kind: 'image-edit',
            operation: 'create',
            imageId: '',
            pageId: graph.pages[object.page].id,
            digest: object.digest,
            lengths: [
                offset(object.lengths[0]!),
                offset(object.lengths[1]!),
                object.lengths[2],
                object.lengths[3],
            ],
        };
    } else {
        // A drawn shape's own bytes, a quarter inch on, every option kept (its stroke,
        // corners, paint by name, effects): the tree's copy writes the move as a
        // translate would.
        const quarter = { numerator: '1', denominator: '4', negative: false };
        return {
            kind: 'page-tree',
            action: 'copy',
            ids: [objectKey(object)],
            dx: quarter,
            dy: quarter,
        };
    }
}
