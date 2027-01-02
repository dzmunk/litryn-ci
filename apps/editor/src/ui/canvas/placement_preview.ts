// Display the lengths a drag would write, each on a step of the unit its field shows. A
// translation of a fitting group changes no length on its child. A picture keeps the one size its
// call controls.
import { resizedPlacement, type BoxDrag } from '../../edits/box_resize';
import { draggedLength, frameTexts, lengthTexts, objectTexts } from '../../edits/pages';
import { objectKey } from '../../edits/geometry';
import type { FrameInches, PublishingChange, PublishingState } from '../../protocol';
import type { PlacementPreview } from '../../state/events';
import type { CanvasObject } from '../../edits/object_change';
import type { Installation } from './installation';

type Length = FrameInches | null | undefined;
const inches = (q: FrameInches) =>
    ((q.negative ? -1 : 1) * Number(q.numerator)) / Number(q.denominator);
const dragged = (was: Length, q: Length, shown: string) =>
    was && q ? draggedLength(shown, inches(q) - inches(was)) : lengthTexts([q])[0]!;

const FIELDS = ['x', 'y', 'width', 'height'] as const;

/** The gesture's x, y, width and height: undefined where it leaves one, null for a picture's size
 * that follows from its other. */
function changed(change: PublishingChange): readonly Length[] {
    if (change.kind === 'frame-geometry') return FIELDS.map((field) => change.values[field]);
    const updated =
        (change.kind === 'image-edit' || change.kind === 'graphic-edit') &&
        change.operation === 'update';
    return updated ? change.lengths.slice(0, FIELDS.length) : [];
}

function shownLengths(graph: PublishingState, object: CanvasObject, change: PublishingChange) {
    const { lengths } = object;
    const shown =
        'story' in object ? frameTexts(object, graph.pages[object.page]) : objectTexts(lengths);
    return Object.fromEntries(
        changed(change).flatMap((q, i) =>
            q === undefined ? [] : [[FIELDS[i], dragged(lengths[i], q, shown[i] ?? '')]],
        ),
    );
}

export function previewPlacement(inst: Installation, object: CanvasObject) {
    const send = inst.ports.previewPlacement;
    if (!send) return;
    let active: PlacementPreview | null = null;
    const reset = () => {
        if (active) send({ ...active, lengths: null });
        inst.signal.removeEventListener('abort', reset);
        active = null;
    };
    function end(sent?: Promise<unknown>) {
        if (!sent) return reset();
        const last = active;
        const finish = () => {
            if (active === last) reset();
        };
        void sent.then(finish, finish);
    }
    const show = (value: PublishingChange | BoxDrag) => {
        let change;
        try {
            change = !('kind' in value)
                ? resizedPlacement(inst.context.graph, object, value)?.intention
                : value;
        } catch {
            // Crossing an opposite edge passes through zero, which has no authored size.
            return reset();
        }
        if (!change) return reset();
        if (!active) inst.signal.addEventListener('abort', reset, { once: true });
        active = {
            key: objectKey(object),
            publication: inst.context.key,
            lengths: shownLengths(inst.context.graph, object, change),
        };
        send(active);
    };
    return { show, end };
}
