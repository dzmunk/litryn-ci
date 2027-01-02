// The pages' thumbnails in Pages: each page's shapes and pictures (page_shapes.ts), and over them
// its text lines greeked as bars of their own colour, a heading's darker and thicker than its
// text's. Both are read from the paint the preview holds, only for rows in view, and only once the
// publications rest: a keystroke draws nothing, and after it only a page whose paint it changed is
// drawn again. A thumbnail's box is read right after the editor's layout, where a resize observer
// started afresh reports, so that drawing one never makes the browser lay the editor out at another
// time (a drag's moves write Properties' fields meanwhile, EDITOR_APP "A drag reads no layout");
// one whose box changes is drawn again at its new size.
import './page_thumbnails.css';
import { fault } from '../../messages/say';
import type { PageLine, PageShapes } from '../../native_bridge';
import { make } from '../kit/dom';
import { rowsInView } from '../kit/rows_in_view';
import { drawShapes } from './page_shapes';

// The publications rest this long before a thumbnail is drawn again, ms.
const REST = 400;
// Draws wait at most this many rests for the preview to paint the publication read.
const TRIES = 25;
// A line this many times its page's middle height is a heading's.
const HEADING = 1.12;
// How much of a text line's own colour its bar shows, and a heading's.
const SHOWN = [0.3, 0.67] as const;

const median = (values: number[]) => values.sort((a, b) => a - b)[values.length >> 1] ?? 0;

/** Its page's shapes and pictures, and its lines' bars over them. */
function draw({ canvas, lines, size, under }: Kept, [width, height]: readonly [number, number]) {
    canvas.width = width;
    canvas.height = height;
    const context = canvas.getContext('2d')!;
    if (under.shapes) context.drawImage(under.shapes, 0, 0, width, height);
    const scale = window.devicePixelRatio || 1;
    const x = width / size[0],
        y = height / size[1];
    const middle = median(lines.map((l) => l[3]));
    // A text line's bar takes under half its pitch, so lines stay apart at any size.
    const pitch = median(
        lines
            .slice(1)
            .map((l, i) => l[2] - lines[i]![2])
            .filter((d) => d > 0),
    );
    const body = Math.min(1.5 * scale, Math.max(0.5 * scale, 0.45 * (pitch || 1) * y));
    for (const [start, end, baseline, tall, colour] of lines) {
        const heading = tall > middle * HEADING ? 1 : 0;
        const thick = heading ? 2 * body : body;
        context.fillStyle = colour;
        context.globalAlpha = SHOWN[heading];
        context.fillRect(
            start * x,
            baseline * y - thick,
            Math.max(scale, (end - start) * x),
            thick,
        );
    }
}

/** A page's canvas, kept while its row is built again: the publication read for it, its paint and
 * its page's size then, what it was last drawn with, and its shapes drawn at its pixels. */
interface Kept {
    canvas: HTMLCanvasElement;
    publication: string;
    lines: PageLine[];
    paint: PageShapes | null;
    size: readonly [number, number];
    drawn: string;
    under: { of: string; shapes: HTMLCanvasElement | null };
}

/** A page's canvas, `size` inches, nothing read for it yet. */
const newCanvas = (size: readonly [number, number]): Kept => ({
    canvas: make('canvas', 'page-thumbnails__canvas'),
    publication: '',
    lines: [],
    paint: null,
    size,
    drawn: '',
    under: { of: '', shapes: null },
});

/** What a Pages list's thumbnails read: each one's canvas and page, and those in view. */
interface Thumbnails {
    drawn: Map<number, Kept>;
    rows: Map<Element, { index: number; size: [number, number] }>;
    shown: Set<Element>;
}

/** Reads the paint of the thumbnails in view whose page's publication is another in the preview,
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
        const paint = view.litrynPageShapes?.(publication, row.index) ?? null;
        const shown =
            lines === kept.lines &&
            paint?.markup === kept.paint?.markup &&
            row.size.every((length, i) => length === kept.size[i]);
        Object.assign(kept, { publication, lines, paint, size: row.size });
        if (shown) continue;
        // Drawn where the next layout reports its box.
        sizes.unobserve(kept.canvas);
        sizes.observe(kept.canvas);
    }
    return painted;
}

/** Takes the miniatures of `inView` as those in view; whether they are others. */
function comeIntoView(t: Thumbnails, inView: readonly Element[]) {
    const shown = inView
        .flatMap((row) => row.querySelector('.page-row__miniature') ?? [])
        .filter((miniature) => t.rows.has(miniature));
    if (shown.length === t.shown.size && shown.every((m) => t.shown.has(m))) return false;
    t.shown = new Set(shown);
    return true;
}

/** The first page in view in the list and the last plus one; [0, 0] for none. */
function shownPages({ rows, shown }: Thumbnails): [number, number] {
    const at = [...shown].map((miniature) => rows.get(miniature)!.index);
    return at.length ? [Math.min(...at), Math.max(...at) + 1] : [0, 0];
}

const unshaped = (error: unknown) => {
    fault(error);
    return null;
};

/** Draws `k` in the box the layout gave it, where its paint or that box differs from what it was
 * drawn with: at once while its shapes and pictures are the same, else once the browser has drawn
 * them at its pixels. */
async function drawMeasured(k: Kept, box: DOMRectReadOnly) {
    const scale = window.devicePixelRatio || 1;
    const pixels = [Math.round(box.width * scale), Math.round(box.height * scale)] as const;
    if (!pixels[0] || !pixels[1]) return;
    const of = `${pixels} ${k.paint?.markup ?? ''}`;
    if (of !== k.under.of) {
        k.under.of = of;
        const shapes = k.paint && (await drawShapes(k.paint, k.size, pixels).catch(unshaped));
        // A later paint, or box, draws its own.
        if (of !== k.under.of) return;
        k.under.shapes = shapes;
        k.drawn = '';
    }
    const shows = JSON.stringify([k.lines, k.size]);
    if (shows !== k.drawn) draw(k, pixels);
    k.drawn = shows;
}

/** The thumbnails of the Pages list in `list`, read from the preview in `frame` (a new one with each
 * document); `lists` hears which pages the list shows, the first and the last plus one, [0, 0]
 * for none. The list gives a row's miniature when it builds the row, and takes it back when the
 * row goes. */
export function pageThumbnails(
    list: HTMLElement,
    frame: () => HTMLIFrameElement,
    lists: (pages: [first: number, end: number]) => void = () => {},
) {
    const t: Thumbnails = { drawn: new Map(), rows: new Map(), shown: new Set() };
    const canvases = new WeakMap<Element, Kept>();
    const sizes = new ResizeObserver((entries) => {
        for (const { target, contentRect } of entries)
            void drawMeasured(canvases.get(target)!, contentRect);
    });
    let timer: ReturnType<typeof setTimeout> | undefined;
    let tries = 0;
    const rest = () => {
        clearTimeout(timer);
        timer = setTimeout(() => {
            if (!readShown(t, frame(), sizes) && ++tries < TRIES) rest();
        }, REST);
    };
    const view = rowsInView(list, (rows) => {
        if (!comeIntoView(t, rows)) return;
        lists(shownPages(t));
        rest();
    });
    return {
        /** A row's miniature is gone. */
        drop(miniature: Element) {
            t.rows.delete(miniature);
            t.shown.delete(miniature);
        },
        /** The rows were drawn, the document's `count` pages: a canvas past them is let go, and
         * those in view are found anew. */
        trim(count: number) {
            view.again();
            for (const [index, kept] of t.drawn)
                if (index >= count) {
                    sizes.unobserve(kept.canvas);
                    t.drawn.delete(index);
                }
        },
        /** The preview shows another publication: the pages in view are read again at rest, and
         * drawn again where their paint changed. */
        painted() {
            if (!t.shown.size) return;
            tries = 0;
            rest();
        },
        /** Page `index`'s miniature, its page `size` inches; its thumbnail is drawn once in
         * view and the publications rest. */
        add(miniature: HTMLElement, index: number, size: readonly [number, number]) {
            const kept = t.drawn.get(index) ?? newCanvas(size);
            canvases.set(kept.canvas, kept);
            t.drawn.set(index, kept);
            miniature.prepend(kept.canvas);
            t.rows.set(miniature, { index, size: [...size] });
        },
    };
}

export type PageThumbnails = ReturnType<typeof pageThumbnails>;
