// A shape drawn, or a picture placed, is selected, as InDesign and a word processor select what was
// just drawn, so Properties offers its paint, size and wrap at once (EDITOR_APP "One tool for text
// and objects"). On a page it is the one the draw added; in text, the one the session says it wrote
// (history_follow.ts), but a line turned to its run in a second step, the one painted where it was
// drawn.
import type { PublishingState } from '../../protocol';
import { watchChoice } from './show_object';

/** The one free shape `page` paints over the box `bounds` (1/64 inch) was drawn in, a few pixels
 * either way for its line; null while there is none or more than one. */
function drawnOver(frame: HTMLIFrameElement, page: number, bounds: number[]) {
    const svg = frame.contentDocument?.querySelectorAll('svg.page')[page] as
        | SVGSVGElement
        | undefined;
    const m = svg?.getScreenCTM();
    if (!svg || !m) return null;
    const corner = (x: number, y: number) => {
        const p = svg.createSVGPoint();
        p.x = x / 64;
        p.y = y / 64;
        return p.matrixTransform(m);
    };
    const a = corner(bounds[0]!, bounds[1]!),
        z = corner(bounds[0]! + bounds[2]!, bounds[1]! + bounds[3]!);
    const edges = [Math.min(a.x, z.x), Math.min(a.y, z.y), Math.max(a.x, z.x), Math.max(a.y, z.y)];
    const over = [...svg.querySelectorAll('g[data-object][data-free]')].filter((g) => {
        const r = g.getBoundingClientRect();
        return [r.left, r.top, r.right, r.bottom].every((at, i) => Math.abs(at - edges[i]!) < 6);
    });
    return over.length === 1 ? (over[0]!.getAttribute('data-object') ?? '') : null;
}

/** The free shape drawn on `page` over `bounds` chosen (`choose`) once the page painting it is
 * shown; nothing is chosen when no one shape matches, `waiting` stops (the document changed or the
 * person left the Select tool meanwhile) or the person pressed something else: that is their
 * choice. */
export async function selectDrawn(
    frame: () => HTMLIFrameElement,
    [page, bounds]: [number, number[]],
    waiting: () => boolean,
    choose: (key: string) => unknown,
) {
    const choice = watchChoice([window, frame().contentWindow]);
    try {
        for (let tries = 0; tries < 40 && waiting() && !choice.made; ++tries) {
            const key = drawnOver(frame(), page, bounds);
            if (key !== null) return void (await choose(key));
            await new Promise((resolve) => setTimeout(resolve, 100));
        }
    } finally {
        choice.stop();
    }
}

/** What a drawing tool draws on a page: a shape, or a picture the image tool places. */
type Drawn = 'rectangle' | 'ellipse' | 'line' | 'image';

/** A shape drawn on a page (or a picture placed), selected once the publication of its revision is
 * read, if the person has done nothing since (`interaction`). */
export interface DrawnRequest {
    document: string;
    revision: string;
    interaction: number;
    page: string;
    tool: Drawn;
}

/** The object `tool` last drew on the page `page` (its id) of `graph`: a draw adds its object at
 * the end of the page's body, painted over all it holds. */
export function drawnLast(graph: PublishingState, page: string, tool: Drawn) {
    const at = graph.pages.findIndex((p) => p.id === page);
    if (at < 0) return undefined;
    if (tool === 'image') return graph.images.filter((i) => i.page === at).at(-1);
    return graph.graphics.filter((g) => g.page === at && g.shape === tool).at(-1);
}
