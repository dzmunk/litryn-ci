// Fit Page's scale: the widest and tallest published page whole in the preview, with the margin
// Fit Width keeps. The page sizes are the native viewport's attributes; nothing is measured from
// text, and nothing reflows to fit.
import { ZOOM_SCALES } from '../../commands/canvas_view_specs';

const MARGIN = 48;

/** A zoom within the bounds of every zoom, the zoom menu's first and last scales (10% to 800%). */
export const zoomBounded = (scale: number) =>
    Math.min(ZOOM_SCALES[ZOOM_SCALES.length - 1]!, Math.max(ZOOM_SCALES[0], scale));

export function fitPageScale(frame: HTMLIFrameElement): number | null {
    const pages = [...(frame.contentDocument?.querySelectorAll('#document svg.page') ?? [])];
    const size = (name: string) =>
        Math.max(0, ...pages.map((page) => Number(page.getAttribute(name)) || 0));
    const [width, height] = [size('width'), size('height')];
    const room = [frame.clientWidth - MARGIN, frame.clientHeight - MARGIN] as const;
    if (!width || !height || room[0] <= 0 || room[1] <= 0) return null;
    return Math.min(room[0] / width, room[1] / height);
}
