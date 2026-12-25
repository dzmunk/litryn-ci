// The canvas's rulers, where Word's and InDesign's stand: millimetres along the top and left edges
// of the page view, in the pane's margins kept for them, while Select objects is on (EDITOR_APP
// "Rulers and the page edge").
// Zero is the top left corner of the chosen object's page, else of the page most in view, at the
// canvas's zoom, read from the pages' own boxes in the view, never from text. Each ruler is drawn
// three times as long as it shows, for one page, zoom and size of the view: a scroll moves it along
// its edge, and it is drawn again only when the page it measures, the zoom or the view changes, or
// the view has moved past what it holds. Typing draws nothing. They are a part loaded at the first
// tool they stand beside (rulers_loader.ts), their stylesheet with them.
import rulersCss from './rulers.css?text';
import { adoptSheet } from '../kit/adopt_sheet';
import { make } from '../kit/dom';
import type { UiContext } from '../shell/context';
import type { Subject } from '../../state/slices';

const MM = 25.4;
// The step between labels: the smallest that keeps labels this far apart on screen.
const STEPS = [1, 2, 5, 10, 20, 50, 100, 200, 500, 1000];
const LABEL_GAP = 48;

/** The page the rulers measure, and the top left corner of its paper in the view's pixels, with
 * screen pixels to the millimetre. */
interface Zero {
    page: Element;
    left: number;
    top: number;
    scale: number;
}

/** The page the rulers measure in the page frame `frame`: the one at `chosen`, else the one most in
 * view; null with none shown. The pages stand in order down the frame. */
function zeroOf(frame: HTMLIFrameElement, chosen: number | null): Zero | null {
    const pages = frame.contentDocument?.getElementById('document')?.children;
    if (!pages?.length) return null;
    let at = chosen !== null && chosen < pages.length ? chosen : -1;
    if (at < 0) {
        const height = frame.clientHeight;
        // The first page whose foot stands below the view's top, then the one most shown.
        let [low, high] = [0, pages.length - 1];
        while (low < high) {
            const mid = (low + high) >> 1;
            if (pages[mid]!.getBoundingClientRect().bottom <= 0) low = mid + 1;
            else high = mid;
        }
        for (let i = low, seen = 0; i < pages.length; i++) {
            const box = pages[i]!.getBoundingClientRect();
            if (box.top >= height) break;
            const shown = Math.min(box.bottom, height) - Math.max(box.top, 0);
            if (shown > seen) [seen, at] = [shown, i];
        }
    }
    const page = at < 0 ? null : pages[at]!.querySelector<SVGSVGElement>('svg.page');
    const view = page?.viewBox.baseVal;
    if (!page || !view?.width) return null;
    // The paper's corner is the origin of the page's inches, inside a box that may hold more.
    const box = page.getBoundingClientRect(),
        inch = box.width / view.width;
    return {
        page,
        left: frame.offsetLeft + box.left - view.x * inch,
        top: frame.offsetTop + box.top - view.y * inch,
        scale: inch / MM,
    };
}

/** One ruler's ticks and labels on `canvas`, along the top `across` or else down the left,
 * `length` pixels long, its zero `from` its start. */
function drawRuler(
    canvas: HTMLCanvasElement,
    across: boolean,
    from: number,
    scale: number,
    length: number,
) {
    const strip = canvas.parentElement!;
    const ratio = window.devicePixelRatio || 1;
    const depth = across ? strip.clientHeight : strip.clientWidth;
    const [width, height] = across ? [length, depth] : [depth, length];
    canvas.style.width = `${width}px`;
    canvas.style.height = `${height}px`;
    canvas.width = Math.round(width * ratio);
    canvas.height = Math.round(height * ratio);
    const g = canvas.getContext('2d');
    if (!g) return;
    const style = getComputedStyle(strip);
    g.scale(ratio, ratio);
    g.strokeStyle = style.outlineColor;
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

/** A ruler along one edge: its strip, and in it a canvas drawn three times as long as the strip,
 * its middle third over the strip when drawn, moved along it with the page it measures. */
class Strip {
    readonly strip: HTMLElement;
    private readonly canvas = document.createElement('canvas');
    /** The strip's length, and where the page's corner stood in it, when it was last drawn. */
    private length = 0;
    private drawn: number | null = null;

    constructor(private readonly across: boolean) {
        this.strip = make('div', across ? 'rulers rulers--top' : 'rulers rulers--left');
        if (across) this.strip.dataset.test = 'canvas.ruler-top';
        else this.strip.dataset.test = 'canvas.ruler-left';
        this.strip.append(this.canvas);
    }

    /** The page's corner at `at`, the strip's pixels, `scale` pixels to the millimetre: the ruler
     * moved there, drawn again where `fresh` or past what it holds. */
    show(at: number, scale: number, fresh: boolean) {
        if (fresh || this.drawn === null || Math.abs(at - this.drawn) > this.length) {
            this.length = this.across ? this.strip.clientWidth : this.strip.clientHeight;
            this.drawn = at;
            drawRuler(this.canvas, this.across, at + this.length, scale, 3 * this.length);
        }
        const by = Math.round(at - this.drawn - this.length);
        this.canvas.style.transform = this.across ? `translateX(${by}px)` : `translateY(${by}px)`;
    }

    clear() {
        this.canvas.width = this.canvas.height = 0;
        this.drawn = null;
    }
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
    return () => {
        frames.disconnect();
        pane.removeEventListener('load', listen, true);
        heard?.removeEventListener('scroll', moved);
    };
}

/** The chosen object's page, by its index; null with none chosen. */
const chosenPage = (subject: Subject) =>
    subject.kind === 'nothing' || subject.kind === 'text' ? null : subject.page - 1;

/** Calls `schedule` as what the rulers show changes: `again` where they are to be drawn again (the
 * zoom, the theme), else to move them (the chosen object's page, the pages a publication
 * replaced). Returns what stops it. */
function storeChanges(ui: UiContext, schedule: (again?: boolean) => void) {
    return [
        ui.store.watch(
            (s) => [s.workspace.zoom, s.workspace.fitWidth] as const,
            () => schedule(true),
            (a, b) => a[0] === b[0] && a[1] === b[1],
        ),
        ui.store.watch(
            (s) => chosenPage(s.selection.subject),
            () => schedule(),
        ),
        ui.store.watch(
            (s) => s.publication,
            () => schedule(),
        ),
        // Its colours are the theme's.
        ui.store.watch(
            (s) => s.workspace.theme,
            () => schedule(true),
        ),
    ];
}

/** Puts the rulers in `pane`'s top and left margins, beside the page frame in it, shown while
 * Select objects or a drawing tool is on, shown at once for `tool`, the tool shown now. */
export function createRulers(ui: UiContext, pane: HTMLElement, tool: string) {
    adoptSheet(rulersCss);
    const strips = [new Strip(true), new Strip(false)] as const;
    const corner = make('span', 'rulers rulers--corner');
    const parts = [corner, ...strips.map((s) => s.strip)];
    for (const part of parts) part.setAttribute('aria-hidden', 'true');
    pane.prepend(...parts);
    let shown = false,
        zero: Zero | null = null,
        fresh = true,
        // The document in whose next animation frame the rulers are placed, and that frame's id.
        wanted: { shown: Document; id: number } | null = null;
    const place = () => {
        wanted = null;
        const frame = pane.querySelector<HTMLIFrameElement>('iframe#native-frame');
        const subject = ui.store.get().selection.subject;
        const next = shown && frame ? zeroOf(frame, chosenPage(subject)) : null;
        const redraw = fresh || next?.page !== zero?.page || next?.scale !== zero?.scale;
        fresh = false;
        if (!next && zero) for (const strip of strips) strip.clear();
        zero = next;
        if (!next) return;
        strips[0].show(next.left - strips[0].strip.offsetLeft, next.scale, redraw);
        strips[1].show(next.top - strips[1].strip.offsetTop, next.scale, redraw);
    };
    // Placed in the page frame's own animation frame, which lays it out anyway: what they read of
    // its pages is never out of date there (EDITOR_APP "A drag reads no layout"). A frame's new
    // document drops what its old one was asked, so it is asked again.
    const schedule = (again = false) => {
        fresh ||= again;
        const frame = pane.querySelector<HTMLIFrameElement>('iframe#native-frame');
        const shownNow = frame?.contentDocument ?? document;
        if (wanted?.shown === shownNow) return;
        const view = shownNow.defaultView ?? window;
        wanted = { shown: shownNow, id: view.requestAnimationFrame(place) };
    };
    const showFor = (shownTool: string) => {
        shown = shownTool !== 'text' && shownTool !== '';
        for (const part of parts) part.hidden = !shown;
        schedule(true);
    };
    const sizes = new ResizeObserver(() => schedule(true));
    sizes.observe(pane);
    const stops = [
        frameScrolls(pane, () => schedule()),
        () => sizes.disconnect(),
        ui.events.on('tool-shown', showFor),
        ...storeChanges(ui, schedule),
    ];
    showFor(tool);
    return {
        destroy() {
            for (const stop of stops) stop();
            wanted?.shown.defaultView?.cancelAnimationFrame(wanted.id);
        },
    };
}
