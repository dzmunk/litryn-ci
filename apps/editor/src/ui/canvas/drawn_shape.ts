// A shape drawn, or a picture placed, is selected, as InDesign and a word processor select what was
// just drawn, so Properties offers its paint, size and wrap at once (EDITOR_APP "One tool for text
// and objects"). On a page it is the one the draw added; in text, the one the session says it wrote
// (history_follow.ts), a line turned to its run in a second step too.
import type { PublishingState } from '../../protocol';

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
