// The pages the canvas draws over (overlay.ts): those the page view shows and one on each side, in
// their order, so that it draws as much, at the same cost, at 4 pages as at 1,000 (EDITOR_APP
// "Handles drawn again"). The browser tells which pages show as the view scrolls or zooms (an
// IntersectionObserver, which reads no layout); when the pages near the view change, the overlay
// draws over those near then: kept.ts keeps what stands on a page that stays near, found by the
// page element itself, and removes what stood on one that left. The handles of what is chosen, of
// what has the keyboard and of what a press or an arrow waits on are drawn wherever their pages
// stand (`heldKeys`).
import { objectKey } from '../../edits/geometry';
import { groupsHolding } from '../../edits/group_choice';
import type { CanvasObject } from '../../edits/object_change';
import type { CanvasContext, Gestures, Installation } from './installation';

/** Which pages of a page frame show; `moved` is told when those near the view are no longer the
 * ones last drawn over. */
export class NearPages {
    private root: Document | null = null;
    private watch: IntersectionObserver | null = null;
    /** The pages watched, in order, and of them those the view shows. */
    private pages: readonly SVGSVGElement[] = [];
    private readonly watched = new Set<Element>();
    private readonly shown = new Set<Element>();
    /** The first and last page shown, by index, as last seen: kept while none shown stands. */
    private first = 0;
    private last = 0;
    /** The near pages' first and last index, as last drawn over. */
    private drawn = '';
    private waiting: AbortController | null = null;

    constructor(private readonly moved: () => void) {}

    /** The pages near the view among `pages`, all of `root`'s in order, which it watches from now
     * on: the ones drawn over. */
    of(root: Document, pages: readonly SVGSVGElement[]): ReadonlySet<SVGSVGElement> {
        this.follow(root, pages);
        const [from, to] = this.range();
        this.drawn = `${from} ${to}`;
        return new Set(pages.slice(from, to + 1));
    }

    /** Whether the pages near the view are others than those last drawn over. */
    changed() {
        return this.range().join(' ') !== this.drawn;
    }

    /** Tells `moved` again, if they changed, once a pointer or a key is let go: the end of the
     * gesture that held the drawing off. */
    again() {
        if (this.waiting || !this.root) return;
        const waiting = (this.waiting = new AbortController());
        const retry = () => {
            waiting.abort();
            this.waiting = null;
            setTimeout(() => void (this.changed() && this.moved()));
        };
        for (const type of ['pointerup', 'pointercancel', 'keyup'])
            this.root.addEventListener(type, retry, { capture: true, signal: waiting.signal });
    }

    // Watches `pages`, `root`'s, and no others. One drawn anew where a page shown stood is shown
    // until the browser has told of it, as it does of each page newly watched, at its next frame.
    private follow(root: Document, pages: readonly SVGSVGElement[]) {
        if (root !== this.root) {
            this.watch?.disconnect();
            this.waiting?.abort();
            this.waiting = null;
            this.watched.clear();
            this.shown.clear();
            [this.root, this.first, this.last] = [root, 0, 0];
            const Watch = root.defaultView?.IntersectionObserver;
            this.watch = Watch ? new Watch((seen) => this.seen(seen), { root }) : null;
        }
        const anew = pages.filter((p, i) => !this.watched.has(p) && this.shown.has(this.pages[i]!));
        this.pages = pages;
        const now = new Set<Element>(pages);
        for (const page of this.watched)
            if (!now.has(page)) {
                this.watch?.unobserve(page);
                this.watched.delete(page);
                this.shown.delete(page);
            }
        for (const page of pages)
            if (!this.watched.has(page)) {
                this.watch?.observe(page);
                this.watched.add(page);
            }
        for (const page of anew) this.shown.add(page);
    }

    private seen(entries: IntersectionObserverEntry[]) {
        for (const { target, isIntersecting } of entries) {
            if (!this.watched.has(target)) continue;
            if (isIntersecting) this.shown.add(target);
            else this.shown.delete(target);
        }
        if (this.changed()) this.moved();
    }

    /** The near pages' first and last index, one each side of those shown (all of them where the
     * browser cannot tell); those shown are kept for when it has seen none of the pages yet. */
    private range(): [number, number] {
        const n = this.pages.length;
        if (!this.watch) return [0, n - 1];
        const shown = this.pages.flatMap((page, i) => (this.shown.has(page) ? [i] : []));
        if (shown.length) [this.first, this.last] = [shown[0]!, shown.at(-1)!];
        return [Math.max(0, Math.min(this.first, n - 1) - 1), Math.min(n - 1, this.last + 1)];
    }
}

/** The keys of the objects whose handles are drawn wherever their pages stand: the one chosen and
 * those chosen with it, the one that has the keyboard or is to have it again, and the one a press
 * or an arrow waits on. */
export function heldKeys(g: Gestures, context: CanvasContext): ReadonlySet<string> {
    const focused = (context.root.activeElement as HTMLOrSVGElement | null)?.dataset ?? {};
    const pressed = [g.waiting, g.carried].map((press) =>
        press?.kind === 'object' ? press.key : '',
    );
    const keys = [
        g.selected,
        g.focusFrame,
        g.focusFree,
        g.nudge?.target,
        context.selected,
        ...(context.chosen ?? []),
        focused.publishingObject,
        focused.publishingFree,
        focused.publishingInText,
        ...pressed,
    ];
    return new Set(keys.filter((key): key is string => !!key));
}

/** Page `index` where the canvas draws over it. */
export function nearPage(inst: Installation, index: number) {
    const page = inst.pages[index];
    return page && inst.near.has(page) ? page : undefined;
}

/** What each page paints of the objects in text. A page painted anew is a new element (the page's
 * code keeps one only while what it holds is the same, its glyphs aside), so each is read once. */
const painted = new WeakMap<Element, { inText: boolean; free: boolean }>();

/** Whether the pages, all of them, paint an object in text, and one standing free. */
export function paintsInText(pages: readonly SVGSVGElement[]) {
    const found = { inText: false, free: false };
    for (const page of pages) {
        let own = painted.get(page);
        if (!own) {
            own = {
                inText: !!page.querySelector('g[data-object]'),
                free: !!page.querySelector('g[data-free]'),
            };
            painted.set(page, own);
        }
        found.inText ||= own.inText;
        found.free ||= own.free;
    }
    return found;
}

/** The objects in text `selector` finds on the pages the canvas draws over, each with its page,
 * then a held one (`heldKeys`) another page paints. */
export function paintedObjects(inst: Installation, selector: string) {
    const found: [SVGSVGElement, SVGGElement][] = [];
    for (const page of inst.near)
        for (const shape of page.querySelectorAll<SVGGElement>(selector)) found.push([page, shape]);
    const keys = new Set(found.map(([, shape]) => shape.getAttribute('data-object')));
    for (const key of inst.held) {
        // An object in text is `story figure`; no key of an object of the page holds a space.
        if (keys.has(key) || !key.includes(' ')) continue;
        const shape = inst.context.root.querySelector<SVGGElement>(
            `svg.page ${selector}[data-object="${CSS.escape(key)}"]`,
        );
        const page = shape?.closest<SVGSVGElement>('svg.page');
        if (shape && page) found.push([page, shape]);
    }
    return found;
}

/** Whether the select tool draws the handle of `object`, one of the page: its page is drawn over,
 * or it is held (`heldKeys`), or a group holding it is; standing in, only on a page that stands as
 * the graph drew it (overlay.ts `standIn`). */
export function drawsOver(inst: Installation, object: CanvasObject) {
    const page = inst.pages[object.page]!;
    if (inst.standIn && !inst.standIn.has(page)) return false;
    if (inst.near.has(page) || inst.held.has(objectKey(object))) return true;
    const { graph } = inst.context;
    return (
        object.node !== null &&
        inst.held.size > 0 &&
        groupsHolding(graph, object.node).some((node) =>
            inst.held.has(objectKey({ id: graph.nodes[node]!.id, node })),
        )
    );
}
