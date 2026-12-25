// Pinch zoom scales the document, never the interface: a touchpad pinch (Ctrl+wheel in Chrome,
// Edge and Firefox; gesture events in Safari) and Ctrl+wheel from a mouse are taken from the
// browser, whose own zoom would scale the whole interface and soften the page. While the gesture
// lasts the page as drawn is scaled with a transform about the pointer, so it follows the fingers
// at frame rate; once it rests the editor's own zoom (the one behind the zoom menu)
// draws the pages again at the new scale, sharp, with the point under the pointer kept there.
// What the page draws over its pages rather than in them (the caret, the input's place, the glyph
// tiles near the viewport) follows the transform: the page's window hears `litryn-view` on each
// frame shown and when the transform clears. What makes one pinch is the events' own times: an
// event made within the rest of the pinch's latest one is that pinch, though the page, held up (a
// publication landing, a long layout), took it only after the pinch had rested; it takes the pinch
// on about its point, to end on the page point the pinch began on.
import { clearView, zoomBounded } from './page_scale';

/** How long the gesture is still before the pages are drawn again at its scale. */
const PINCH_REST = 150;

interface PinchPorts {
    readonly frame: () => HTMLIFrameElement;
    /** The zoom shown now. */
    readonly zoom: () => number;
    /** Zooms to `scale`: the pinch keeps its page point under the pointer (bringTo). */
    readonly zoomTo: (scale: number) => void;
}

/** A point on a page: the page's place among the frame's pages and the point's share of its box,
 * which a zoom keeps. */
interface PagePoint {
    readonly page: number;
    readonly fx: number;
    readonly fy: number;
}

interface Gesture {
    from: number;
    scale: number;
    x: number;
    y: number;
    timer: ReturnType<typeof setTimeout> | null;
    base: number; // Safari: the zoom its gesture's scale multiplies.
    /** The page point it keeps at (x, y): the one there when the pinch began. */
    point: PagePoint | null;
    /** When its latest event was made, in milliseconds since the epoch. */
    made: number;
}

/** A pinch that rested: where, on what, and when its latest event was made. */
type Rested = Readonly<Pick<Gesture, 'x' | 'y' | 'base' | 'point' | 'made'>>;

const clamp = zoomBounded;

/** The scale factor one wheel event asks for: a pinch's small deltas zoom finely, a mouse notch
 * by about a quarter. Lines and pages count as 16 and 400 pixels. */
function wheelFactor(event: WheelEvent) {
    const unit = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? 400 : 1;
    const delta = Math.max(-25, Math.min(25, event.deltaY * unit));
    return Math.exp(-delta * 0.01);
}

function documentOf(frame: HTMLIFrameElement) {
    return frame.contentDocument?.getElementById('document') ?? null;
}

/** Tells the page its view moved without a scroll or a resize. */
function viewChanged(frame: HTMLIFrameElement) {
    const view = frame.contentWindow;
    view?.dispatchEvent(new Event('litryn-view'));
}

interface Pinch {
    readonly ports: PinchPorts;
    gesture: Gesture | null;
    rested: Rested | null;
}

/** When `event` was made, in milliseconds since the epoch: by its own window's clock. */
const madeAt = (event: Event) =>
    ((event as UIEvent).view?.performance ?? performance).timeOrigin + event.timeStamp;

// The page as drawn, scaled about the gesture's point: no page is drawn again meanwhile.
function show(ports: PinchPorts, g: Gesture) {
    const page = documentOf(ports.frame());
    if (!page) return;
    const box = page.getBoundingClientRect();
    if (!page.style.transform)
        page.style.transformOrigin = `${g.x - box.left}px ${g.y - box.top}px`;
    page.style.transform = `scale(${g.scale / g.from})`;
    viewChanged(ports.frame());
}

// The gesture rests: the pages are drawn again at its scale, its point kept under the pointer.
function rest(pinch: Pinch) {
    const g = pinch.gesture;
    pinch.gesture = null;
    if (!g) return;
    if (g.timer) clearTimeout(g.timer);
    const page = documentOf(pinch.ports.frame());
    if (page) {
        page.style.transform = '';
        page.style.transformOrigin = '';
        viewChanged(pinch.ports.frame());
    }
    if (g.scale === g.from) return;
    const frame = pinch.ports.frame();
    const point = g.point ?? pointAt(frame, g.x, g.y);
    pinch.rested = { x: g.x, y: g.y, base: g.base, point, made: g.made };
    pinch.ports.zoomTo(g.scale);
    bringTo(frame, point, g.x, g.y);
}

// A point in the frame's viewport: the event's own when it reached the page, else the parent's
// translated into the frame, else the frame's centre.
function point(frame: HTMLIFrameElement, event: MouseEvent, inFrame: boolean) {
    if (inFrame) return { x: event.clientX, y: event.clientY };
    const r = frame.getBoundingClientRect();
    const inside =
        event.clientX >= r.left &&
        event.clientX < r.right &&
        event.clientY >= r.top &&
        event.clientY < r.bottom;
    return inside
        ? { x: event.clientX - r.left, y: event.clientY - r.top }
        : { x: frame.clientWidth / 2, y: frame.clientHeight / 2 };
}

// The gesture asks for `scale` at `at`, by an event made at `made`: shown at once, drawn again
// once it rests. One made within the rest of the rested pinch's latest event goes on with that
// pinch, about its point and on to its page point, though the pages drawn at its rest may have
// slipped (a page that could not scroll so far, a scroll of whole pixels).
function to(pinch: Pinch, scale: number, at: { x: number; y: number }, made: number) {
    if (!pinch.gesture) {
        const from = pinch.ports.zoom();
        const on = pinch.rested && made - pinch.rested.made < PINCH_REST ? pinch.rested : null;
        pinch.gesture = {
            from,
            scale: from,
            x: on?.x ?? at.x,
            y: on?.y ?? at.y,
            timer: null,
            base: on?.base ?? from,
            point: on?.point ?? null,
            made,
        };
    }
    const g = pinch.gesture;
    g.made = Math.max(g.made, made);
    g.scale = clamp(scale);
    show(pinch.ports, g);
    if (g.timer) clearTimeout(g.timer);
    g.timer = setTimeout(() => rest(pinch), PINCH_REST);
}

type Safari = MouseEvent & { scale: number };

export function createPinch(ports: PinchPorts) {
    const pinch: Pinch = { ports, gesture: null, rested: null };
    const at = (event: MouseEvent, inFrame: boolean) => point(ports.frame(), event, inFrame);
    /** Takes the gestures on `target` (the workspace's document or the page's) until `signal`. */
    function install(target: Document, inFrame: boolean, signal?: AbortSignal) {
        const options = { passive: false, signal };
        target.addEventListener(
            'wheel',
            (event) => {
                if (!event.ctrlKey) return;
                event.preventDefault();
                const scale = pinch.gesture?.scale ?? ports.zoom();
                to(pinch, scale * wheelFactor(event), at(event, inFrame), madeAt(event));
            },
            options,
        );
        // Safari: its own gesture events, their scale relative to the gesture's start.
        target.addEventListener(
            'gesturestart',
            (event) => {
                event.preventDefault();
                const scale = pinch.gesture?.scale ?? ports.zoom();
                to(pinch, scale, at(event as MouseEvent, inFrame), madeAt(event));
                pinch.gesture!.base = pinch.gesture!.scale;
            },
            options,
        );
        target.addEventListener(
            'gesturechange',
            (event) => {
                event.preventDefault();
                const e = event as Safari;
                to(
                    pinch,
                    (pinch.gesture?.base ?? ports.zoom()) * e.scale,
                    at(e, inFrame),
                    madeAt(e),
                );
            },
            options,
        );
        target.addEventListener('gestureend', (event) => event.preventDefault(), options);
    }
    return { install, rest: () => rest(pinch) };
}

/** The frame's pages, in their order. */
const pagesOf = (frame: HTMLIFrameElement) => [
    ...(frame.contentDocument?.querySelectorAll<SVGSVGElement>('#document svg.page') ?? []),
];

/** The page point at (x, y) of `page`'s viewport, `page` being the frame's `index`th. */
function pointOn(page: SVGSVGElement, index: number, x: number, y: number): PagePoint {
    const r = page.getBoundingClientRect();
    return {
        page: index,
        fx: r.width ? (x - r.left) / r.width : 0,
        fy: r.height ? (y - r.top) / r.height : 0,
    };
}

/** The page point at (x, y) of the frame's viewport: on the page under it, or the nearest. */
function pointAt(frame: HTMLIFrameElement, x: number, y: number): PagePoint | null {
    const distance = (page: SVGSVGElement) => {
        const r = page.getBoundingClientRect();
        return Math.max(r.top - y, y - r.bottom, 0) + Math.max(r.left - x, x - r.right, 0);
    };
    const pages = pagesOf(frame);
    let best = -1;
    pages.forEach((page, i) => {
        if (best < 0 || distance(page) < distance(pages[best])) best = i;
    });
    return best < 0 ? null : pointOn(pages[best], best, x, y);
}

/** Scrolls the frame so `point` stands at (x, y) of its viewport. Where the frame cannot scroll that
 * far (a page narrower than the pane is centred; a document's edge) the page keeps its place. */
function bringTo(frame: HTMLIFrameElement, point: PagePoint | null, x: number, y: number) {
    const after = point && pagesOf(frame)[point.page]?.getBoundingClientRect();
    if (after)
        frame.contentWindow?.scrollBy(
            after.left + point.fx * after.width - x,
            after.top + point.fy * after.height - y,
        );
}

/** Runs `zoom` with no caret in sight, keeping the first lines shown in the frame's viewport: the
 * top edge of the topmost page whose top edge is in sight stays where it is, from its left end
 * when that is in sight too, else from the view's middle across; with no top edge in sight, the
 * page point at the view's middle stays (bringTo). */
export function keepView(frame: HTMLIFrameElement, zoom: () => void) {
    const [width, height] = [frame.clientWidth, frame.clientHeight];
    // An edge at the viewport's own edge, to within a pixel's rounding, is in sight.
    const inSight = (at: number, extent: number) => at > -1 && at < extent;
    let top: { page: SVGSVGElement; index: number; box: DOMRect } | null = null;
    for (const [index, page] of pagesOf(frame).entries()) {
        const box = page.getBoundingClientRect();
        const edge = inSight(box.top, height) && box.right > 0 && box.left < width;
        if (edge && (!top || box.top < top.box.top)) top = { page, index, box };
    }
    const [x, y] = top
        ? [inSight(top.box.left, width) ? top.box.left : width / 2, top.box.top]
        : [width / 2, height / 2];
    const point = top ? pointOn(top.page, top.index, x, y) : pointAt(frame, x, y);
    zoom();
    bringTo(frame, point, x, y);
}

/** Keeps the page point in the middle of the frame's viewport in its middle across, and at its
 * height, through the pane's change of size that the rest of this task makes. */
export function keepMiddle(frame: HTMLIFrameElement) {
    const middle = () => frame.clientWidth / 2;
    const y = frame.clientHeight / 2,
        point = pointAt(frame, middle(), y);
    queueMicrotask(() => bringTo(frame, point, middle(), y));
}

/** The page's caret and its box in the frame's viewport, when it is in sight there. */
export function caretInSight({ contentDocument: doc }: HTMLIFrameElement) {
    const caret = doc?.querySelector<SVGElement>('[data-native-edit=caret]');
    if (!doc || !caret) return null;
    const before = caret.getBoundingClientRect(),
        { left, top, right, bottom } = clearView(doc);
    return before.bottom > top && before.top < bottom && before.right >= left && before.left < right
        ? { caret, before }
        : null;
}

/** Scrolls a rescaled page so that its caret, in sight at `before`, stays there and whole. */
export function keepCaret(target: HTMLIFrameElement, caret: SVGElement, before: DOMRect) {
    const win = target.contentWindow;
    const after = caret.getBoundingClientRect();
    win?.scrollBy(after.left - before.left, after.top - before.top);
    // A larger caret can extend below its old top even after anchoring.
    const r = caret.getBoundingClientRect(),
        view = clearView(caret.ownerDocument),
        pad = 12;
    const by = (low: number, high: number, from: number, to: number) =>
        low < from + pad ? low - from - pad : high > to - pad ? high - to + pad : 0;
    win?.scrollBy(
        by(r.left, r.right, view.left, view.right),
        by(r.top, r.bottom, view.top, view.bottom),
    );
    win?.litrynView?.placed();
}
