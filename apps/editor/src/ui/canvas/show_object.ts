// Shows an object the editor selected for the person on the page: Undo or Redo of an object's step
// (edits/history_object) scrolls the page view to the object it selected.
import type { RestoredTarget } from '../../edits/history_object';

/** Scrolls the page view so that the target shows: its handle when the tool draws one, else what
 * paints it, else its page (`page`, its index). A view already showing any of it stays where it
 * is. */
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
    const view = doc.defaultView;
    if (!element || !view) return;
    const r = element.getBoundingClientRect();
    const shown =
        r.bottom > 0 && r.top < view.innerHeight && r.right > 0 && r.left < view.innerWidth;
    if (!shown) element.scrollIntoView({ block: 'center', inline: 'nearest' });
}

/** Watches for a choice the person makes from now on in the editor or its page view: a press of
 * a pointer or a key. Undo or Redo selects its object only where none was made meanwhile. */
export function watchChoice(views: readonly (Window | null | undefined)[]) {
    const watched = views.filter((view): view is Window => !!view?.addEventListener);
    const watch = { made: false, stop: () => {} };
    const made = () => {
        watch.made = true;
    };
    for (const view of watched)
        for (const type of ['pointerdown', 'keydown'])
            view.addEventListener(type, made, { capture: true });
    watch.stop = () => {
        for (const view of watched)
            for (const type of ['pointerdown', 'keydown'])
                view.removeEventListener(type, made, { capture: true });
    };
    return watch;
}
