// The pages the canvas draws over (overlay.ts): those the page view shows and one on each side, in
// their order, so that it draws as much, at the same cost, at 4 pages as at 1,000 (EDITOR_APP
// "Handles drawn again"). Which pages show is the page view's own account, measured once a frame
// (app/native_viewport.js); when it is another, the overlay draws over those near then: kept.ts
// keeps what stands on a page that stays near, found by the page element itself, and removes what
// stood on one that left. The handles of what is chosen, of what has the keyboard and of what a
// press or an arrow waits on are drawn wherever their pages stand (`heldKeys`).
import { objectKey } from '../../edits/geometry';
import { groupsHolding } from '../../edits/group_choice';
import type { CanvasObject } from '../../edits/object_change';
import type { CanvasContext, Gestures, Installation } from './installation';

/** Which pages of a page frame are near its view; `moved` is told when they are no longer the ones
 * last drawn over. */
export class NearPages {
    private root: Document | null = null;
    /** How many pages `root` has. */
    private count = 0;
    /** The near pages' first and last index, as last drawn over. */
    private drawn = '';
    private watching: AbortController | null = null;
    private waiting: AbortController | null = null;

    constructor(private readonly moved: () => void) {}

    /** The pages near the view among `pages`, all of `root`'s in order: the ones drawn over. */
    of(root: Document, pages: readonly SVGSVGElement[]): ReadonlySet<SVGSVGElement> {
        this.follow(root);
        this.count = pages.length;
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

    /** Hears from now on when `root`'s view shows other pages. */
    private follow(root: Document) {
        if (root === this.root) return;
        this.root = root;
        this.watching?.abort();
        this.waiting?.abort();
        this.waiting = null;
        this.watching = new AbortController();
        root.defaultView?.addEventListener(
            'litryn-viewed',
            () => void (this.changed() && this.moved()),
            { signal: this.watching.signal },
        );
    }

    /** The near pages' first and last index, one each side of those shown; all of them where the
     * view does not say. */
    private range(): [number, number] {
        const shown = this.root?.defaultView?.litrynViewport?.();
        if (!shown) return [0, this.count - 1];
        const [first, end] = shown;
        return [Math.max(0, Math.min(first, this.count - 1) - 1), Math.min(this.count - 1, end)];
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
