// The pages' thumbnails in Pages: each page's text lines greeked as bars, a heading's darker and
// thicker than its text's, over the marks of its frames and pictures. Lines are read from the
// paint the preview holds (`litrynPageLines`), only for rows in view, and only once the
// publications rest: a keystroke draws nothing, and after it only a page whose lines it changed
// is drawn again. A thumbnail's box and colours are read right after the editor's layout, where a
// resize observer started afresh reports, so that drawing one never makes the browser lay the
// editor out at another time (a drag's moves write Properties' fields meanwhile, EDITOR_APP "A
// drag reads no layout"); one whose box changes is drawn again at its new size.
import './page_thumbnails.css';

// The publications rest this long before a thumbnail is drawn again, ms.
const REST = 400;
// Draws wait at most this many rests for the preview to paint the publication read.
const TRIES = 25;
// A line this many times its page's middle height is a heading's.
const HEADING = 1.12;

const median = (values: number[]) => values.sort((a, b) => a - b)[values.length >> 1] ?? 0;

/** Page bars on `canvas`, its pixels sized to its `box`; `size` is the page's, in inches, and
 * `colours` a text line's and a heading's. */
function drawLines(
    canvas: HTMLCanvasElement,
    lines: number[][],
    size: readonly [number, number],
    box: DOMRectReadOnly,
    colours: readonly [string, string],
) {
    const scale = window.devicePixelRatio || 1;
    canvas.width = Math.round(box.width * scale);
    canvas.height = Math.round(box.height * scale);
    const context = canvas.getContext('2d');
    if (!context || !canvas.width || !canvas.height) return;
    const x = canvas.width / size[0],
        y = canvas.height / size[1];
    const middle = median(lines.map((l) => l[3]!));
    // A text line's bar takes under half its pitch, so lines stay apart at any size.
    const pitch = median(
        lines
            .slice(1)
            .map((l, i) => l[2]! - lines[i]![2]!)
            .filter((d) => d > 0),
    );
    const body = Math.min(1.5 * scale, Math.max(0.5 * scale, 0.45 * (pitch || 1) * y));
    for (const [start, end, baseline, height] of lines) {
        const heading = height! > middle * HEADING ? 1 : 0;
        const thick = heading ? 2 * body : body;
        context.fillStyle = colours[heading]!;
        context.fillRect(
            start! * x,
            baseline! * y - thick,
            Math.max(scale, (end! - start!) * x),
            thick,
        );
    }
}

/** A page's canvas, kept while its row is built again: the publication read for it, its lines and
 * its page's size then, and what it was last drawn with. */
interface Kept {
    canvas: HTMLCanvasElement;
    publication: string;
    lines: number[][] | null;
    size: readonly [number, number];
    drawn: string;
}

/** What a Pages list's thumbnails read: each one's canvas and page, and those in view. */
interface Thumbnails {
    drawn: Map<number, Kept>;
    rows: Map<Element, { index: number; size: [number, number] }>;
    shown: Set<Element>;
}

/** Reads the lines of the thumbnails in view whose page's publication is another in the preview,
 * each to be drawn at the next layout (`sizes`); false when one waits for the preview to paint
 * it. */
function readShown(
    { drawn, rows, shown }: Thumbnails,
    frame: HTMLIFrameElement,
    sizes: ResizeObserver,
) {
    const view = frame.contentWindow;
    const publication = view?.litrynPreview?.publication;
    if (!view || !publication) return false;
    let painted = true;
    for (const miniature of shown) {
        const row = rows.get(miniature);
        const kept = row && drawn.get(row.index);
        if (!row || !kept || kept.publication === publication) continue;
        const lines = view.litrynPageLines?.(publication, row.index);
        if (!lines) {
            painted = false;
            continue;
        }
        Object.assign(kept, { publication, lines, size: row.size });
        // Drawn where the next layout reports its box.
        sizes.unobserve(kept.canvas);
        sizes.observe(kept.canvas);
    }
    return painted;
}

/** Draws the thumbnails `entries` report whose lines or box differ from those they were drawn
 * with: the colours read before any canvas is written. */
function drawMeasured(entries: ResizeObserverEntry[], kept: WeakMap<Element, Kept>) {
    const due = entries.flatMap(({ target, contentRect }) => {
        const k = kept.get(target);
        if (!k?.lines) return [];
        const shows = JSON.stringify([k.lines, k.size, contentRect.width, contentRect.height]);
        if (shows === k.drawn) return [];
        k.drawn = shows;
        return [{ k, box: contentRect }];
    });
    if (!due.length) return;
    const style = getComputedStyle(due[0]!.k.canvas);
    const colours = [style.color, style.getPropertyValue('--page-thumbnail-heading')] as const;
    for (const { k, box } of due) drawLines(k.canvas, k.lines!, k.size, box, colours);
}

/** The thumbnails of the Pages list, read from the preview in `frame` (a new one with each
 * document); the list gives a row's miniature when it builds the row, and takes it back when the
 * row goes. */
export function pageThumbnails(frame: () => HTMLIFrameElement) {
    const t: Thumbnails = { drawn: new Map(), rows: new Map(), shown: new Set() };
    const canvases = new WeakMap<Element, Kept>();
    const sizes = new ResizeObserver((entries) => drawMeasured(entries, canvases));
    let timer: ReturnType<typeof setTimeout> | undefined;
    let tries = 0;
    const rest = () => {
        clearTimeout(timer);
        timer = setTimeout(() => {
            if (!readShown(t, frame(), sizes) && ++tries < TRIES) rest();
        }, REST);
    };
    const observer = new IntersectionObserver((entries) => {
        for (const e of entries)
            if (e.isIntersecting) t.shown.add(e.target);
            else t.shown.delete(e.target);
        rest();
    });
    return {
        /** A row's miniature is gone. */
        drop(miniature: Element) {
            observer.unobserve(miniature);
            t.rows.delete(miniature);
            t.shown.delete(miniature);
        },
        /** The document has `count` pages: a canvas past them is let go. */
        trim(count: number) {
            for (const [index, kept] of t.drawn)
                if (index >= count) {
                    sizes.unobserve(kept.canvas);
                    t.drawn.delete(index);
                }
        },
        /** The preview shows another publication: the pages in view are read again at rest, and
         * drawn again where their lines changed. */
        painted() {
            if (!t.shown.size) return;
            tries = 0;
            rest();
        },
        /** Page `index`'s miniature, its page `size` inches; its thumbnail is drawn once in
         * view and the publications rest. */
        add(miniature: HTMLElement, index: number, size: readonly [number, number]) {
            let kept = t.drawn.get(index);
            if (!kept) {
                const canvas = Object.assign(document.createElement('canvas'), {
                    className: 'page-thumbnails__canvas',
                });
                kept = { canvas, publication: '', lines: null, size, drawn: '' };
                canvases.set(canvas, kept);
                t.drawn.set(index, kept);
            }
            miniature.prepend(kept.canvas);
            t.rows.set(miniature, { index, size: [...size] });
            observer.observe(miniature);
            tries = 0;
            rest();
        },
    };
}

export type PageThumbnails = ReturnType<typeof pageThumbnails>;
