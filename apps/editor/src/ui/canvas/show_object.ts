// Shows an object the editor selected for the person on the page: Undo or Redo of an object's step
// (edits/history_object) scrolls the page view to the object it selected.
import type { RestoredTarget } from '../../edits/history_object';

/** Scrolls the page view so that the target shows: its handle when the tool draws one, else what
 * paints it, else its page (`page`, its index). */
export function showRestored(doc: Document, target: RestoredTarget, page: number | null) {
    const key = CSS.escape(target.key);
    const element =
        doc.querySelector(
            target.kind === 'object'
                ? `[data-publishing-object="${key}"]`
                : `[data-publishing-free="${key}"],[data-publishing-in-text="${key}"]`,
        ) ??
        (target.kind === 'in-text'
            ? doc.querySelector(`svg.page g[data-object="${key}"]`)
            : null) ??
        (page === null ? null : doc.querySelectorAll('svg.page')[page]);
    element?.scrollIntoView({ block: 'center', inline: 'nearest' });
}
