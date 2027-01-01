// The canvas's rulers, where Word's and InDesign's stand: millimetres along the top and left edges
// of the page view, in the workspaces that show them (View › Rulers, EDITOR_APP "Rulers and the page
// edge"). They lie over the page frame, which fills its pane with them or without, so that nothing
// on the pages moves as they come or go (`keepRoom`).
// Zero is the top left corner of the chosen object's page, else of the page most in view, at the
// canvas's zoom, read from the pages' own boxes in the view, never from text. Each ruler is drawn
// three times as long as it shows: a scroll, or an edited page put in the place of the one measured,
// moves it along its edge or leaves it, and it is drawn again only when the scale, the theme or the
// view's size changes, or the view has moved past what it holds. Typing draws nothing. They are a
// part loaded once a workspace shows them (rulers_loader.ts), their stylesheet with them.
import rulersCss from './rulers.css?text';
import { adoptSheet } from '../kit/adopt_sheet';
import { make } from '../kit/dom';
import type { UiContext } from '../shell/context';
import type { Subject } from '../../state/slices';
import { rulersShown } from '../../state/workspace_state';

const MM = 25.4;
// The step between labels: the smallest that keeps labels this far apart on screen.
const STEPS = [1, 2, 5, 10, 20, 50, 100, 200, 500, 1000];
const LABEL_GAP = 48;

/** The top left corner of the paper of the page the rulers measure, in the view's pixels, with
 * screen pixels to the millimetre. */
interface Zero {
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
        left: box.left - view.x * inch,
        top: box.top - view.y * inch,
        scale: inch / MM,
    };
}

/** Keeps `depth` pixels of room for the rulers at the edges of `frame`'s document, none for 0. A
 * page wider than the view scrolls out from under the left one, and a place scrolled to stands
 * clear of them both (`scroll-padding`, which core/publication_frame.ts hands to the next frame and
 * show_object.ts reads). The pages keep their place in the view, as far as it scrolls. */
function keepRoom(frame: HTMLIFrameElement, depth: number) {
    const { contentDocument: doc, contentWindow: view } = frame;
    const style = doc?.documentElement.style;
    const room = depth ? `${depth}px` : '';
    if (!view || !style || style.paddingInlineStart === room) return;
    const page = doc.querySelector('svg.page');
    const before = page?.getBoundingClientRect().left ?? 0;
    style.paddingInline = room;
    style.scrollPadding = room && `${room} 0 0 ${room}`;
    view.scrollBy((page?.getBoundingClientRect().left ?? 0) - before, 0);
    view.litrynView?.placed();
    // What the frame places in its document's own coordinates, as the caret, goes with the pages.
    view.dispatchEvent(new Event('litryn-view'));
}

/** How the rulers look: their depth but for their line, and the theme's colours and letters. */
interface Look {
    readonly depth: number;
    readonly ticks: string;
    readonly labels: string;
    readonly font: string;
}

/** The look of `corner`, which is the strips', `depth` pixels to its line. */
function lookOf(corner: HTMLElement, depth: number): Look {
    const { outlineColor, color, fontSize, fontFamily } = getComputedStyle(corner);
    return { depth, ticks: outlineColor, labels: color, font: `${fontSize} ${fontFamily}` };
}

/** Where a label stands along its ruler, in pixels. */
interface Label {
    from: number;
    to: number;
}

/** How far to cover the labels at the start and the end of a ruler `length` pixels long, whose
 * `labels` were drawn `by` before where they stand now: one the ruler's end would cut is not shown,
 * as what is left of -40 there reads 0. */
export function cutLabels(labels: readonly Label[], by: number, length: number) {
    const cut = { start: 0, end: 0 };
    for (const label of labels) {
        const [from, to] = [label.from + by, label.to + by];
        if (from < 0 && to > 0) cut.start = to;
        if (from < length && to > length) cut.end = length - from;
    }
    return cut;
}

/** One ruler's ticks and labels on `canvas`, along the top `across` or else down the left,
 * `length` pixels long, its zero `from` its start; where its labels stand. It asks for nothing that
 * waits to be laid out: the canvas has another size here. */
function drawRuler(
    canvas: HTMLCanvasElement,
    across: boolean,
    from: number,
    scale: number,
    length: number,
    look: Look,
): Label[] {
    const labels: Label[] = [];
    const ratio = window.devicePixelRatio || 1;
    const { depth } = look;
    const [width, height] = across ? [length, depth] : [depth, length];
    canvas.style.width = `${width}px`;
    canvas.style.height = `${height}px`;
    canvas.width = Math.round(width * ratio);
    canvas.height = Math.round(height * ratio);
    const g = canvas.getContext('2d');
    if (!g) return labels;
    g.scale(ratio, ratio);
    g.strokeStyle = look.ticks;
    g.fillStyle = look.labels;
    g.font = look.font;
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
        const start = at + 2;
        labels.push({ from: start, to: start + g.measureText(label).width });
        if (across) g.fillText(label, start, depth / 2);
        else {
            g.save();
            g.translate(depth / 2, start);
            g.rotate(-Math.PI / 2);
            g.textAlign = 'right';
            g.fillText(label, 0, 0);
            g.restore();
        }
    }
    g.stroke();
    return labels;
}

/** A ruler along one edge: its strip, and in it a canvas drawn three times as long as the strip,
 * its middle third over the strip when drawn, moved along it with the page it measures. */
class Strip {
    readonly strip: HTMLElement;
    private readonly canvas = document.createElement('canvas');
    /** The strip's look, its length, its scale, where the page's corner stood in it and where its
     * labels stand, when it was last drawn; how far it stands moved since. */
    private look: Look | null = null;
    private length = 0;
    private scale = 0;
    private drawn: number | null = null;
    private labels: Label[] = [];
    private moved: number | null = null;

    constructor(private readonly across: boolean) {
        this.strip = make('div', across ? 'rulers rulers--top' : 'rulers rulers--left');
        if (across) this.strip.dataset.test = 'canvas.ruler-top';
        else this.strip.dataset.test = 'canvas.ruler-left';
        this.strip.append(this.canvas);
    }

    /** The page's corner at `at`, the strip's pixels, `scale` pixels to the millimetre, the strip
     * `length` pixels long: the ruler moved there, drawn again with another look, scale or length,
     * or past what it holds. */
    show(at: number, scale: number, length: number, look: Look) {
        const held = this.drawn !== null && Math.abs(at - this.drawn) <= length;
        if (!held || look !== this.look || scale !== this.scale || length !== this.length) {
            this.strip.style[this.across ? 'width' : 'height'] = `${length}px`;
            [this.look, this.length, this.scale, this.drawn] = [look, length, scale, at];
            this.moved = null;
            this.labels = drawRuler(this.canvas, this.across, at + length, scale, 3 * length, look);
        }
        const by = Math.round(at - this.drawn! - length);
        if (by === this.moved) return;
        this.moved = by;
        this.canvas.style.transform = this.across ? `translateX(${by}px)` : `translateY(${by}px)`;
        const cut = cutLabels(this.labels, by, length);
        this.strip.style.setProperty('--cut-start', `${cut.start}px`);
        this.strip.style.setProperty('--cut-end', `${cut.end}px`);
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
 * theme), else to place them (the workspace shows them or not, the zoom, the chosen object's page,
 * the pages a publication replaced). Returns what stops it. */
function storeChanges(ui: UiContext, schedule: (again?: boolean) => void) {
    return [
        ui.store.watch(
            (s) => rulersShown(s.workspace),
            () => schedule(),
        ),
        ui.store.watch(
            (s) => s.workspace.zoom,
            () => schedule(),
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

/** Tells the width of `corner`, with its line and to it, once it is laid out, before the frame that
 * shows it first is drawn: asked for, everything that waits to be laid out would be, at once.
 * Returns what stops it. */
function onceLaidOut(corner: HTMLElement, tell: (whole: number, toLine: number) => void) {
    const sizes = new ResizeObserver(([change]) => {
        sizes.disconnect();
        tell(change!.borderBoxSize[0]!.inlineSize, change!.contentRect.width);
    });
    sizes.observe(corner);
    return () => sizes.disconnect();
}

/** Lays the rulers over the top and left edges of the page frame in `pane`, its scroll bars left
 * clear, while the workspace shows them and there is a page to measure. */
export function createRulers(ui: UiContext, pane: HTMLElement) {
    adoptSheet(rulersCss);
    const [top, left] = [new Strip(true), new Strip(false)];
    const corner = make('span', 'rulers rulers--corner');
    const parts = [corner, top.strip, left.strip];
    for (const part of parts) part.setAttribute('aria-hidden', 'true');
    pane.append(...parts);
    // How far they reach into the view, and to their line; nothing until they are laid out.
    let [depth, toLine] = [0, 0];
    let look: Look | null = null,
        // The document in whose next animation frame the rulers are placed, and that frame's id.
        wanted: { shown: Document; id: number } | null = null;
    const place = () => {
        wanted = null;
        if (!depth) return;
        const frame = pane.querySelector<HTMLIFrameElement>('iframe#native-frame');
        const { selection, workspace } = ui.store.get();
        const shown = rulersShown(workspace);
        look ??= lookOf(corner, toLine); // Before anything is written.
        if (frame) keepRoom(frame, shown ? depth : 0);
        const zero = shown && frame ? zeroOf(frame, chosenPage(selection.subject)) : null;
        for (const part of parts) part.hidden = !zero;
        if (!zero) return;
        const { clientWidth, clientHeight } = frame!.contentDocument!.documentElement;
        top.show(zero.left - depth, zero.scale, clientWidth - depth, look);
        left.show(zero.top - depth, zero.scale, clientHeight - depth, look);
    };
    // Placed in the page frame's own animation frame, which lays it out anyway: what they read of
    // its pages is never out of date there (EDITOR_APP "A drag reads no layout"). A frame's new
    // document drops what its old one was asked, so it is asked again.
    const schedule = (again = false) => {
        if (again) look = null;
        const frame = pane.querySelector<HTMLIFrameElement>('iframe#native-frame');
        const shownNow = frame?.contentDocument ?? document;
        if (wanted?.shown === shownNow) return;
        const view = shownNow.defaultView ?? window;
        wanted = { shown: shownNow, id: view.requestAnimationFrame(place) };
    };
    const sizes = new ResizeObserver(() => schedule());
    sizes.observe(pane);
    const stops = [
        onceLaidOut(corner, (...widths) => {
            [depth, toLine] = widths;
            place();
        }),
        frameScrolls(pane, () => schedule()),
        () => sizes.disconnect(),
        ...storeChanges(ui, schedule),
    ];
    return {
        destroy() {
            for (const stop of stops) stop();
            wanted?.shown.defaultView?.cancelAnimationFrame(wanted.id);
        },
    };
}
