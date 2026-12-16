// Display exactly the lengths a drag would write. A translation of a fitting group
// changes no length on its child. A picture keeps the one size its call controls.
import { resizedPlacement, type BoxDrag } from '../../edits/box_resize';
import { lengthText } from '../../edits/pages';
import { objectKey } from '../../edits/geometry';
import type { FrameInches, PublishingChange } from '../../protocol';
import type { Events, FreePreview, PlacementPreview } from '../../state/events';
import type { CanvasObject } from '../../edits/object_change';
import type { Installation } from './installation';

const format = (q: FrameInches | null | undefined) =>
    q ? (q.negative ? '-' : '') + lengthText(q) : '';

function changedLengths(change: PublishingChange) {
    if (change.kind === 'frame-geometry') {
        return Object.fromEntries(
            Object.entries(change.values).map(([field, q]) => [field, format(q)]),
        );
    }
    if (
        (change.kind === 'image-edit' || change.kind === 'graphic-edit') &&
        change.operation === 'update'
    ) {
        const [x, y, w, h] = change.lengths;
        return { x: format(x), y: format(y), width: format(w), height: format(h) };
    }
    return {};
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
    function end(sent?: Promise<void>) {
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
            lengths: changedLengths(change),
        };
        send(active);
    };
    return { show, end };
}

// A first press may precede the lazy toolbar or Properties. Replay the current
// preview when either mounts, even if the pointer has since stopped moving.
export function objectPreviews(events: Events) {
    let free: FreePreview | null = null;
    let page: PlacementPreview | null = null;
    events.on('free-preview-ready', () => {
        if (free) events.emit('free-preview', free);
    });
    events.on('placement-preview-ready', () => {
        if (page) events.emit('placement-preview', page);
    });
    return {
        previewFree(p: FreePreview) {
            free = p.delta ? p : null;
            events.emit('free-preview', p);
        },
        previewPlacement(p: PlacementPreview) {
            page = p.lengths ? p : null;
            events.emit('placement-preview', p);
        },
    };
}
