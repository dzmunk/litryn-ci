// Duplicate retains the source object's fields and moves the copy a quarter inch.
import type { ExactInches, FrameField, PublishingChange, PublishingState } from '../protocol';
import { say } from '../messages/say';
import { objectKey, ownlyTransformed, STEPS } from './geometry';
import { type CanvasObject, objectChange } from './object_change';

const frameFields: FrameField[] = ['x', 'y', 'width', 'height', 'inset', 'gutter'];

export function duplicateObject(
    graph: PublishingState,
    object: CanvasObject,
): PublishingChange | string {
    if ('story' in object) {
        const displaced = objectChange(object, graph, STEPS / 4, STEPS / 4, false);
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
            given: 'nudged',
        };
    }
    if ('digest' in object && ownlyTransformed(graph, object.node))
        return say('publishing.duplicate-transformed');
    // Keep the entire authored placement, including the picture's file, pin,
    // PDF page and box, alternative text and wrap.
    const quarter = { numerator: '1', denominator: '4', negative: false };
    return {
        kind: 'page-tree',
        action: 'copy',
        ids: [objectKey(object)],
        dx: quarter,
        dy: quarter,
        given: 'nudged',
    };
}
