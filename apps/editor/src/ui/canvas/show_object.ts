// Shows an object the editor selected for the person on the page: Undo or Redo of an object's step
// (edits/history_object) scrolls the page view to the object it selected.
import type { RestoredTarget } from '../../edits/history_object';

/** Scrolls the page view to `element`, unless the person scrolled it since they asked. */
function show(view: Window, element: Element, block: ScrollLogicalPosition) {
    if (view.litrynView?.left()) return;
    element.scrollIntoView({ block, inline: 'nearest' });
    view.litrynView?.placed();
}

/** Scrolls the page view so that the target shows: its handle when the tool draws one, else what
 * paints it, else its page (`page`, its index). A view showing none of it centres it; one showing
 * part of it moves the least that shows it whole (none when it is whole already). */
export function showRestored(
    { contentDocument: doc }: HTMLIFrameElement,
    target: RestoredTarget,
    page: number | null,
) {
    if (!doc) return;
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
    // The view less its scroll bars, which cover what is under them. The scroll is measured here,
    // not left to scrollIntoView, which Firefox misplaces for a transformed SVG group.
    const { clientWidth: width, clientHeight: height } = doc.documentElement;
    const r = element.getBoundingClientRect();
    const shown = r.bottom > 0 && r.top < height && r.right > 0 && r.left < width;
    const nearest = (start: number, end: number, size: number) =>
        start < 0 ? start : end > size ? Math.min(end - size, start) : 0;
    const dx = nearest(r.left, r.right, width);
    const dy = shown ? nearest(r.top, r.bottom, height) : r.top + r.height / 2 - height / 2;
    // Unless the person scrolled the view since they asked.
    if ((!dx && !dy) || view.litrynView?.left()) return;
    view.scrollBy(dx, dy);
    view.litrynView?.placed();
}

/** Adds a page after the others (`add`) and shows it once it is `read`; whether it was added. */
export async function showAdded(
    frame: () => HTMLIFrameElement,
    add: () => Promise<boolean>,
    read: () => Promise<void>,
) {
    frame().contentWindow?.litrynView?.act();
    if (!(await add())) return false;
    const landed = () => {
        const { contentDocument: doc, contentWindow: view } = frame();
        const page = [...(doc?.querySelectorAll('svg.page') ?? [])].at(-1);
        if (page && view) show(view, page, 'start');
    };
    // A change made meanwhile shows its own place.
    void read().then(landed, () => {});
    return true;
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
