// The pages' thumbnails in Pages: each page's text lines greeked as bars, a heading's darker and
// thicker than its text's, over the marks of its frames and pictures. Lines are read from the
// paint the preview holds (`litrynPageLines`), only for rows in view, and only once the
// publications rest: a keystroke draws nothing, and after it only a page whose lines it changed
// is drawn again.
import './page_thumbnails.css';

// The publications rest this long before a thumbnail is drawn again, ms.
const REST = 400;
// Draws wait at most this many rests for the preview to paint the publication read.
const TRIES = 25;
// A line this many times its page's middle height is a heading's.
const HEADING = 1.12;

const median = (values: number[]) => values.sort((a, b) => a - b)[values.length >> 1] ?? 0;

/** Page bars on `canvas`, its pixels sized to its box; `size` is the page's, in inches. */
function drawLines(canvas: HTMLCanvasElement, lines: number[][], size: [number, number]) {
    const scale = window.devicePixelRatio || 1;
    canvas.width = Math.round(canvas.clientWidth * scale);
    canvas.height = Math.round(canvas.clientHeight * scale);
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
    const style = getComputedStyle(canvas);
    const colours = [style.color, style.getPropertyValue('--page-thumbnail-heading')];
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

/** What a Pages list's thumbnails read: each one's canvas and page, and those in view. */
interface Thumbnails {
    // Each page's canvas, kept while its row is built again, with the publication read for it and
    // the lines and size it was drawn with.
    drawn: Map<number, { canvas: HTMLCanvasElement; publication: string; lines: string }>;
    rows: Map<Element, { index: number; size: [number, number] }>;
    shown: Set<Element>;
}

/** Draws again the thumbnails in view whose page's lines differ in the preview's publication;
 * false when one waits for the preview to paint it. */
function drawShown({ drawn, rows, shown }: Thumbnails, frame: HTMLIFrameElement) {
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
        kept.publication = publication;
        const shows = JSON.stringify([lines, row.size, kept.canvas.clientWidth]);
        if (shows === kept.lines) continue;
        kept.lines = shows;
        drawLines(kept.canvas, lines, row.size);
    }
    return painted;
}

/** The thumbnails of the Pages list, read from the preview in `frame` (a new one with each
 * document); the list gives a row's miniature when it builds the row, and takes it back when the
 * row goes. */
export function pageThumbnails(frame: () => HTMLIFrameElement) {
    const t: Thumbnails = { drawn: new Map(), rows: new Map(), shown: new Set() };
    let timer: ReturnType<typeof setTimeout> | undefined;
    let tries = 0;
    const rest = () => {
        clearTimeout(timer);
        timer = setTimeout(() => {
            if (!drawShown(t, frame()) && ++tries < TRIES) rest();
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
            for (const index of t.drawn.keys()) if (index >= count) t.drawn.delete(index);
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
            const kept = t.drawn.get(index) ?? {
                canvas: Object.assign(document.createElement('canvas'), {
                    className: 'page-thumbnails__canvas',
                }),
                publication: '',
                lines: '',
            };
            t.drawn.set(index, kept);
            miniature.prepend(kept.canvas);
            t.rows.set(miniature, { index, size: [...size] });
            observer.observe(miniature);
            tries = 0;
            rest();
        },
    };
}

export type PageThumbnails = ReturnType<typeof pageThumbnails>;
