// The scales that fit the pages to the page view: Fit Width, the widest page as wide as the view
// less a margin, and Fit Page, the widest and the tallest page whole in it with the same margin.
// The page sizes are the native viewport's attributes; nothing is measured from text, and nothing
// reflows to fit. And what of the page view shows (`clearView`).
import { ZOOM_SCALES } from '../../commands/canvas_view_specs';
import type { EditorState } from '../../state/slices';
import type { Store } from '../../state/store';

const MARGIN = 48;

/** A zoom within the bounds of every zoom, the zoom menu's first and last scales (10% to 800%). */
export const zoomBounded = (scale: number) =>
    Math.min(ZOOM_SCALES[ZOOM_SCALES.length - 1]!, Math.max(ZOOM_SCALES[0], scale));

/** The greatest `size` of `frame`'s pages; 0 without any. */
function most(frame: HTMLIFrameElement, size: 'width' | 'height') {
    const pages = frame.contentDocument?.querySelectorAll('#document svg.page') ?? [];
    return Math.max(0, ...[...pages].map((page) => Number(page.getAttribute(size)) || 0));
}

/** Fit Width's scale for the pages of `frame` in the view `view` shows, which `frame` may stand in
 * next; null without pages or a view. */
export function fitWidthScale(view: HTMLIFrameElement, frame = view): number | null {
    const width = most(frame, 'width');
    return width && view.clientWidth ? zoomBounded((view.clientWidth - MARGIN) / width) : null;
}

export function fitPageScale(frame: HTMLIFrameElement): number | null {
    const [width, height] = [most(frame, 'width'), most(frame, 'height')];
    const room = [frame.clientWidth - MARGIN, frame.clientHeight - MARGIN] as const;
    if (!width || !height || room[0] <= 0 || room[1] <= 0) return null;
    return Math.min(room[0] / width, room[1] / height);
}

/** A document opens at Fit Page: the first pages shown of each document opened take the scale
 * that shows the widest page whole, unless a zoom was chosen first. */
export function fitOnOpen(store: Pick<Store<EditorState>, 'get' | 'watch'>) {
    let pending = true;
    let opened = store.get().session.document;
    store.watch(
        (s) => s.session.document,
        (document) => {
            if (document && document !== opened) pending = true;
            opened = document;
        },
    );
    return {
        /** The scale for the frame's first pages of a document, or null once taken. */
        fitted(frame: HTMLIFrameElement) {
            const scale = pending ? fitPageScale(frame) : null;
            if (scale === null) return null;
            pending = false;
            return zoomBounded(scale);
        },
        chosen: () => void (pending = false),
    };
}

/** The part of the page view of `doc` that nothing covers, in the view's pixels: less its scroll
 * bars, and less what lies over its edges, the rulers, as its scroll padding says. */
export function clearView(doc: Document) {
    const { clientWidth: right, clientHeight: bottom, style } = doc.documentElement;
    const room = (padding: string) => Number.parseFloat(padding) || 0;
    return {
        left: room(style.scrollPaddingLeft),
        top: room(style.scrollPaddingTop),
        right,
        bottom,
    };
}
