// The lengths a drag would write, as the toolbar and Properties show them while it goes on; the
// drag's own preview (placement_preview.ts) loads with the frame mode's tools.
import type { Events, FreePreview, PlacementPreview } from '../../state/events';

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
