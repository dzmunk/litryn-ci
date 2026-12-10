// The canvas's rulers: millimetres along the top and left edges of the pages' pane, zero at the
// top left corner of the page most in view, at the canvas's zoom. They are drawn from the pages'
// own sizes and places in the preview, never from text. They redraw only when the view moves (a
// scroll, a resize, a zoom, a new frame) and the page in view, its place or its scale changed:
// typing draws nothing.
import './rulers.css';
import { make } from '../kit/dom';
import type { UiContext } from '../shell/context';

const MM = 96 / 25.4;
// The step between labels: the smallest that keeps labels this far apart on screen.
const STEPS = [1, 2, 5, 10, 20, 50, 100, 200, 500, 1000];
const LABEL_GAP = 48;

interface View {
    /** The page's left and top edges in the pane's coordinates, and screen pixels per mm. */
    left: number;
    top: number;
    scale: number;
    width: number;
    height: number;
}

/** The page most in view, as the rulers measure it; null with no page shown. */
function viewOf(frame: HTMLIFrameElement | null): View | null {
    const pages = frame?.contentDocument?.querySelectorAll<SVGSVGElement>('#document svg.page');
    if (!frame || !pages?.length) return null;
    const height = frame.clientHeight;
    let best: { box: DOMRect; page: SVGSVGElement; seen: number } | null = null;
    for (const page of pages) {
        const box = page.getBoundingClientRect();
        const seen = Math.min(box.bottom, height) - Math.max(box.top, 0);
        if (!best || seen > best.seen) best = { box, page, seen };
        if (box.top > height) break;
    }
    const width = Number(best!.page.getAttribute('width')) || 0;
    if (!width) return null;
    return {
        left: frame.offsetLeft + best!.box.left,
        top: frame.offsetTop + best!.box.top,
        scale: (best!.box.width / width) * MM,
        width: frame.offsetLeft + frame.clientWidth,
        height: frame.offsetTop + height,
    };
}

const same = (a: View | null, b: View | null) =>
    a === b ||
    (!!a &&
        !!b &&
        a.left === b.left &&
        a.top === b.top &&
        a.scale === b.scale &&
        a.width === b.width &&
        a.height === b.height);

/** One ruler's ticks and labels: `from` the page's edge in the ruler's pixels. */
function drawRuler(canvas: HTMLCanvasElement, from: number, scale: number, across: boolean) {
    const ratio = window.devicePixelRatio || 1;
    const [length, depth] = across
        ? [canvas.clientWidth, canvas.clientHeight]
        : [canvas.clientHeight, canvas.clientWidth];
    canvas.width = Math.round(canvas.clientWidth * ratio);
    canvas.height = Math.round(canvas.clientHeight * ratio);
    const g = canvas.getContext('2d');
    if (!g) return;
    const style = getComputedStyle(canvas);
    g.scale(ratio, ratio);
    g.strokeStyle = style.getPropertyValue('--ruler-tick');
    g.fillStyle = style.color;
    g.font = `${style.fontSize} ${style.fontFamily}`;
    g.lineWidth = 1;
    g.textBaseline = 'middle';
    const step = STEPS.find((s) => s * scale >= LABEL_GAP) ?? STEPS[STEPS.length - 1]!;
    const minor = step / (step % 5 === 0 || step === 1 ? 5 : 2) || step;
    const first = Math.floor(-from / scale / minor) * minor;
    g.beginPath();
    for (let mm = first; mm * scale + from <= length; mm += minor) {
        const at = Math.round(mm * scale + from) + 0.5;
        const major = Math.abs(mm / step - Math.round(mm / step)) < 1e-6;
        const tick = major ? depth : depth / 3;
        if (across) {
            g.moveTo(at, depth);
            g.lineTo(at, depth - tick);
        } else {
            g.moveTo(depth, at);
            g.lineTo(depth - tick, at);
        }
        if (!major) continue;
        const label = String(Math.round(mm));
        if (across) g.fillText(label, at + 2, depth / 2);
        else {
            g.save();
            g.translate(depth / 2, at + 2);
            g.rotate(-Math.PI / 2);
            g.textAlign = 'right';
            g.fillText(label, 0, 0);
            g.restore();
        }
    }
    g.stroke();
}

/** Hears the preview's scrolls: its frame is replaced as publications are adopted, and a frame's
 * window takes new listeners with each document it loads. */
function frameScrolls(pane: HTMLElement, moved: () => void) {
    let heard: Window | null = null;
    const listen = (loaded: unknown) => {
        const win = pane.querySelector<HTMLIFrameElement>('iframe#native-frame')?.contentWindow;
        if (win === heard && !(loaded instanceof Event)) return;
        heard?.removeEventListener('scroll', moved);
        heard = win ?? null;
        heard?.addEventListener('scroll', moved, { passive: true });
        moved();
    };
    const frames = new MutationObserver(() => listen(null));
    frames.observe(pane, { childList: true });
    pane.addEventListener('load', listen, true);
    listen(null);
    return {
        stop() {
            frames.disconnect();
            pane.removeEventListener('load', listen, true);
            heard?.removeEventListener('scroll', moved);
        },
    };
}

/** Puts the rulers on `pane`'s top and left edges; its frame is the preview in it. */
export function createRulers(ui: UiContext, pane: HTMLElement) {
    const top = make('canvas', 'rulers rulers--top');
    const left = make('canvas', 'rulers rulers--left');
    const corner = make('span', 'rulers rulers--corner');
    for (const part of [top, left, corner]) part.setAttribute('aria-hidden', 'true');
    pane.prepend(corner, top, left);
    let shown: View | null = null;
    let wanted = 0;
    const draw = () => {
        wanted = 0;
        const view = viewOf(pane.querySelector<HTMLIFrameElement>('iframe#native-frame'));
        if (same(view, shown)) return;
        shown = view;
        if (!view) {
            for (const canvas of [top, left]) canvas.width = canvas.height = 0;
            return;
        }
        drawRuler(top, view.left - top.offsetLeft, view.scale, true);
        drawRuler(left, view.top - left.offsetTop, view.scale, false);
    };
    const schedule = () => (wanted ||= requestAnimationFrame(draw));
    const scrolls = frameScrolls(pane, schedule);
    const sizes = new ResizeObserver(schedule);
    sizes.observe(pane);
    const unwatch = [
        ui.store.watch(
            (s) => [s.workspace.zoom, s.workspace.fitWidth] as const,
            schedule,
            (a, b) => a[0] === b[0] && a[1] === b[1],
        ),
        // Its colours are the theme's.
        ui.store.watch(
            (s) => s.workspace.theme,
            () => {
                shown = null;
                schedule();
            },
        ),
    ];
    return {
        destroy() {
            scrolls.stop();
            sizes.disconnect();
            unwatch.forEach((stop) => stop());
            if (wanted) cancelAnimationFrame(wanted);
        },
    };
}
