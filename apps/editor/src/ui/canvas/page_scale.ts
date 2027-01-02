// The scales that fit the pages to the page view: Fit Page, the widest and the tallest page whole in
// it with a margin round them, and Fit Width, the widest page as wide as the view with the same
// margin; and which of them the zoom follows (`zoomFit`). The page sizes are the native reader's;
// nothing is measured from text, and nothing reflows to fit. The pages at a scale (`scalePages`).
// And what of the page view shows (`clearView`).
import { ZOOM_SCALES } from '../../commands/canvas_view_specs';
import type { DrawnPage } from '../../native_bridge';
import type { EditorState } from '../../state/slices';
import type { ZoomFit } from '../../state/workspace_state';
import type { Store } from '../../state/store';
import { scaleSpread } from './spread_zoom';

const MARGIN = 48;

/** A zoom within the bounds of every zoom, the zoom menu's first and last scales (10% to 800%). */
export const zoomBounded = (scale: number) =>
    Math.min(ZOOM_SCALES[ZOOM_SCALES.length - 1]!, Math.max(ZOOM_SCALES[0], scale));

interface Size {
    readonly width: number;
    readonly height: number;
}

/** What each page was last scaled for. */
const scaled = new WeakMap<SVGSVGElement, { page: DrawnPage; zoom: number }>();

/** Shows `pages` at `zoom`: the SVG viewport itself is scaled, as Firefox's getScreenCTM does not
 * include an ancestor's CSS zoom; its attributes and its viewBox stay. A page drawn anew starts
 * unscaled; one that stands as it was scaled is left alone. */
export function scalePages(pages: readonly DrawnPage[], zoom: number) {
    for (const page of pages) {
        const was = scaled.get(page.svg);
        if (
            was?.zoom === zoom &&
            was.page.viewport === page.viewport &&
            was.page.attributes === page.attributes
        )
            continue;
        page.svg.style.width = `${page.viewport.width * zoom}px`;
        page.svg.style.height = `${page.viewport.height * zoom}px`;
        scaleSpread(page.section, zoom);
        scaled.set(page.svg, { page, zoom });
    }
}

function fitScale(fit: ZoomFit, view: HTMLIFrameElement, { width, height }: Size) {
    const room = [view.clientWidth - MARGIN, view.clientHeight - MARGIN] as const;
    if (!width || !height || room[0] <= 0 || room[1] <= 0) return null;
    const across = room[0] / width;
    return zoomBounded(fit === 'width' ? across : Math.min(across, room[1] / height));
}

/** What the zoom follows, and the scale that gives. Every document opens at Fit Page; the pages
 * then fit the view as it or the window changes, until the reader chooses a scale. */
export function zoomFit(store: Pick<Store<EditorState>, 'get' | 'watch'>) {
    let fit: ZoomFit | null = 'page';
    // What the scale was made for: the greatest page size, the view's width, the window's height.
    let made: (Size & { across: number; down: number }) | null = null;
    let opened = store.get().session.document;
    const choose = (next: ZoomFit | null) => {
        fit = next;
        made = null;
    };
    store.watch(
        (s) => s.session.document,
        (document) => {
            if (document && document !== opened) choose('page');
            opened = document || opened;
        },
    );
    return {
        get fit() {
            return fit;
        },
        choose,
        /** Whether `view`, changed, is due another scale: not when its height alone has, so that
         * the pages keep theirs as Problems opens under them. */
        resized(view: HTMLIFrameElement) {
            if (!fit || (made?.across === view.clientWidth && made.down === window.innerHeight))
                return false;
            made = null;
            return true;
        },
        /** The scale for `pages` in `view`; null for a chosen one, and while the one made for
         * pages of their size stands: what is typed never reads the view. */
        scale(
            pages: readonly { readonly viewport: { readonly paper: Size } }[],
            view: HTMLIFrameElement,
        ) {
            if (!fit) return null;
            let width = 0,
                height = 0;
            for (const { viewport } of pages) {
                const { paper } = viewport;
                width = Math.max(width, paper.width);
                height = Math.max(height, paper.height);
            }
            if (made?.width === width && made.height === height) return null;
            const scale = fitScale(fit, view, { width, height });
            if (scale !== null)
                made = { width, height, across: view.clientWidth, down: window.innerHeight };
            return scale;
        },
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
