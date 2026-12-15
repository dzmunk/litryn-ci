// Pinch zoom scales the document, never the interface: a touchpad pinch (Ctrl+wheel in Chrome,
// Edge and Firefox; gesture events in Safari) and Ctrl+wheel from a mouse are taken from the
// browser, whose own zoom would scale the whole interface and soften the page. While the gesture
// lasts the page as drawn is scaled with a transform about the pointer, so it follows the fingers
// at frame rate; once it rests the editor's own zoom (the one behind Ctrl+= and the zoom menu)
// draws the pages again at the new scale, sharp, with the point under the pointer kept there.
// What the page draws over its pages rather than in them (the caret, the input's place, the glyph
// tiles near the viewport) follows the transform: the page's window hears `litryn-view` on each
// frame shown and when the transform clears.
import { zoomBounded } from './page_scale';

/** How long the gesture is still before the pages are drawn again at its scale. */
const PINCH_REST = 150;

interface PinchPorts {
    readonly frame: () => HTMLIFrameElement;
    /** The zoom shown now. */
    readonly zoom: () => number;
    /** Zooms to `scale`, keeping the page point at (x, y) of the frame's viewport where it is. */
    readonly zoomAt: (scale: number, x: number, y: number) => void;
}

interface Gesture {
    from: number;
    scale: number;
    x: number;
    y: number;
    timer: ReturnType<typeof setTimeout> | null;
    base: number; // Safari: the zoom its gesture's scale multiplies.
}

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
}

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
    if (g.scale !== g.from) pinch.ports.zoomAt(g.scale, g.x, g.y);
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

// The gesture asks for `scale` at `at`: shown at once, drawn again once it rests.
function to(pinch: Pinch, scale: number, at: { x: number; y: number }) {
    if (!pinch.gesture) {
        const from = pinch.ports.zoom();
        pinch.gesture = { from, scale: from, x: at.x, y: at.y, timer: null, base: from };
    }
    const g = pinch.gesture;
    g.scale = clamp(scale);
    show(pinch.ports, g);
    if (g.timer) clearTimeout(g.timer);
    g.timer = setTimeout(() => rest(pinch), PINCH_REST);
}

type Safari = MouseEvent & { scale: number };

export function createPinch(ports: PinchPorts) {
    const pinch: Pinch = { ports, gesture: null };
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
                to(pinch, scale * wheelFactor(event), at(event, inFrame));
            },
            options,
        );
        // Safari: its own gesture events, their scale relative to the gesture's start.
        target.addEventListener(
            'gesturestart',
            (event) => {
                event.preventDefault();
                to(pinch, pinch.gesture?.scale ?? ports.zoom(), at(event as MouseEvent, inFrame));
                pinch.gesture!.base = pinch.gesture!.scale;
            },
            options,
        );
        target.addEventListener(
            'gesturechange',
            (event) => {
                event.preventDefault();
                const e = event as Safari;
                to(pinch, (pinch.gesture?.base ?? ports.zoom()) * e.scale, at(e, inFrame));
            },
            options,
        );
        target.addEventListener('gestureend', (event) => event.preventDefault(), options);
    }
    return { install, rest: () => rest(pinch) };
}

/** Runs `zoom`, then scrolls the frame so the page point at (x, y) of its viewport is there
 * again: the page under it (or the nearest) keeps the pointer's fraction of it. Where the frame
 * cannot scroll that far (a page narrower than the pane is centred; a document's edge) the page
 * keeps its place. */
export function keepPoint(frame: HTMLIFrameElement, x: number, y: number, zoom: () => void) {
    const pages = [
        ...(frame.contentDocument?.querySelectorAll<SVGSVGElement>('#document svg.page') ?? []),
    ];
    const distance = (page: SVGSVGElement) => {
        const r = page.getBoundingClientRect();
        return Math.max(r.top - y, y - r.bottom, 0) + Math.max(r.left - x, x - r.right, 0);
    };
    const page = pages.reduce<SVGSVGElement | null>(
        (best, next) => (!best || distance(next) < distance(best) ? next : best),
        null,
    );
    const before = page?.getBoundingClientRect();
    const fx = before?.width ? (x - before.left) / before.width : 0;
    const fy = before?.height ? (y - before.top) / before.height : 0;
    zoom();
    const after = page?.getBoundingClientRect();
    if (after)
        frame.contentWindow?.scrollBy(
            after.left + fx * after.width - x,
            after.top + fy * after.height - y,
        );
}

/** Scrolls a rescaled page so that its caret, in sight at `before`, stays there and whole. */
export function keepCaret(target: HTMLIFrameElement, caret: SVGElement, before: DOMRect) {
    const win = target.contentWindow;
    const after = caret.getBoundingClientRect();
    win?.scrollBy(after.left - before.left, after.top - before.top);
    // A larger caret can extend below its old top even after anchoring.
    const r = caret.getBoundingClientRect(),
        pad = 12;
    const by = (low: number, high: number, extent: number) =>
        low < pad ? low - pad : high > extent - pad ? high - extent + pad : 0;
    win?.scrollBy(
        by(r.left, r.right, target.clientWidth),
        by(r.top, r.bottom, target.clientHeight),
    );
    win?.litrynView?.placed();
}
