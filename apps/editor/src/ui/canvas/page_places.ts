// Where the pages stand in their frame's view for the gesture under way (EDITOR_APP "A drag reads no
// layout"): read once at its press, before the press draws anything, and again after a scroll, a
// zoom or a resize of the frame, in the frame's own steps, so that no move reads layout. The page a
// point is over, and where on that page it is, come from these boxes and their matrices. A page an
// installation drew anew meanwhile stands where the page of its id stood until the frame's next
// step reads it. A scroll moves the view under the pointer, and the gesture follows what the
// pointer is then over; any other change read (the frame's size, a zoom, a page drawn anew) moves
// the pages and not the gesture: the point of the view its pointer was last at stays on the point
// of the page it was over.
import { holding, type Gestures, type Installation } from './installation';
import { pageShownAt } from './svg';

/** The pages places are read on: an installation's, with the graph naming them. */
export type PageSet = Pick<Installation, 'pages' | 'context' | 'standIn'>;
type At = { clientX: number; clientY: number };
/** A page's box in the view, the matrix taking its inches to the view and the one taking a point
 * of the view back to them. */
type Place = {
    page: SVGSVGElement;
    index: number;
    box: DOMRectReadOnly;
    screen: DOMMatrix;
    toPage: DOMMatrix;
};

/** A page's own name among the places: its id, or its index where the graph names none (a page
 * drawn before its graph is read). */
const idOf = (set: PageSet, index: number): string | number =>
    (!set.standIn && set.context.graph.pages[index]?.id) || index;

/** The index in `set` of the page `id` names, found first at `hint`; -1 for none. */
function indexOf(set: PageSet, id: string | number, hint: number) {
    if (idOf(set, hint) === id) return hint;
    if (typeof id === 'number') return set.pages[id] ? id : -1;
    return set.standIn ? -1 : set.context.graph.pages.findIndex((page) => page.id === id);
}

/** Point `at` of the view on `page` as `toPage` takes the view to its inches, in the page's own
 * numbers (an SVG point). */
export function pointOn(page: SVGSVGElement, at: At, toPage: DOMMatrix) {
    const p = page.createSVGPoint();
    p.x = at.clientX;
    p.y = at.clientY;
    return p.matrixTransform(toPage);
}

/** Whether a box's size is `width` by `height`, to within a pixel's rounding. */
const sized = (box: DOMRectReadOnly, width: number, height: number) =>
    Math.abs(box.width - width) < 0.5 && Math.abs(box.height - height) < 0.5;

/** Whether two matrices are one. */
const same = (a: DOMMatrix, b: DOMMatrix) =>
    a.a === b.a && a.b === b.b && a.c === b.c && a.d === b.d && a.e === b.e && a.f === b.f;

export class PagePlaces {
    private readonly places = new Map<string | number, Place>();
    private set: PageSet | null = null;
    /** The page pressed, read whether in view or not, and watched for a zoom. */
    private own: string | number = -1;
    private watched: SVGSVGElement | null = null;
    /** The frame's window heard, and what hears it. */
    private view: Window | null = null;
    private heard: AbortController | null = null;
    private sizes: ResizeObserver | null = null;
    private again: { view: Window; frame: number } | null = null;
    /** The point of the view the gesture's pointer was last at, and what each point of the view
     * moves by before it is mapped: so far as the pages moved otherwise than by a scroll. */
    private last: At | null = null;
    private shift = { x: 0, y: 0 };

    /** `live`: whether a gesture still holds the places. */
    constructor(private readonly live: () => boolean) {}

    /** A press at `at` on `page`, one of `set`'s: reads where the pages in view stand, and that
     * page, and again while the gesture lasts after each scroll, zoom or resize of their frame. */
    press(set: PageSet, page: SVGSVGElement, at: At) {
        this.own = idOf(set, set.pages.indexOf(page));
        this.read(set);
        [this.last, this.shift] = [at, { x: 0, y: 0 }];
    }

    /** Point `at` of the frame's view on `page`, one of `set`'s, in the page's inches: where the
     * gesture's pointer now is. */
    point(set: PageSet, page: SVGSVGElement, at: At) {
        const toPage = this.toPage(set, page);
        this.last = at;
        return pointOn(page, at, toPage);
    }

    /** The matrix taking a point of the frame's view to `page`'s inches. */
    toPage(set: PageSet, page: SVGSVGElement) {
        return this.inches(this.placeOf(set, page));
    }

    private inches({ toPage }: Place) {
        const { x, y } = this.shift;
        return x || y ? toPage.translate(x, y) : toPage;
    }

    /** The index in `set` of the page under `at` as the pages were read: that page, found again by
     * its element, else by its id; -1 for none. With `now`, where none of those stands in `set`
     * (a take of a press whose page is gone), the page under `at` now. */
    under(set: PageSet, at: At, now = false) {
        const [x, y] = [at.clientX + this.shift.x, at.clientY + this.shift.y];
        for (const [id, { box, index, page }] of this.places) {
            const inside = x >= box.left && x < box.right && y >= box.top && y < box.bottom;
            if (!inside) continue;
            const kept = set.pages[index] === page ? index : set.pages.indexOf(page);
            const found = kept >= 0 ? kept : indexOf(set, id, index);
            if (found >= 0 || !now) return found;
        }
        return now ? pageShownAt(set.context.root, set.pages, x, y) : -1;
    }

    /** `page`'s place as read; drawn anew since, where the page of its id stood until the frame's
     * next step reads it. One no press read is read now. */
    private placeOf(set: PageSet, page: SVGSVGElement): Place {
        this.set = set;
        for (const place of this.places.values()) if (place.page === page) return place;
        const index = set.pages.indexOf(page);
        const place = index < 0 ? undefined : this.places.get(idOf(set, index));
        if (place) {
            this.readAgain(set);
            return place;
        }
        this.hear(set);
        const read = index < 0 ? null : this.readOne(set, index);
        if (!read) throw Error('Native page transform unavailable.');
        return read;
    }

    private readOne(set: PageSet, index: number) {
        const page = set.pages[index]!;
        const matrix = page.getScreenCTM();
        if (!matrix) return null;
        const box = page.getBoundingClientRect();
        const place = { page, index, box, screen: matrix, toPage: matrix.inverse() };
        this.places.set(idOf(set, index), place);
        return place;
    }

    /** Reads the pages in view, one past each end of the view, and the page pressed. The pages
     * stand in rows down the frame, in their order. With `keep`, the point of the view the pointer
     * was last at stays on the point of the pressed page it was over, wherever that page now is. */
    private read(set: PageSet, keep = false) {
        const held = keep && this.last ? this.places.get(this.own) : undefined;
        const over = held && pointOn(held.page, this.last!, this.inches(held));
        this.hear(set);
        this.set = set;
        this.places.clear();
        const { pages } = set;
        const height = set.context.root.documentElement.clientHeight;
        let [low, high] = [0, pages.length - 1];
        while (low < high) {
            const mid = (low + high) >> 1;
            if (pages[mid]!.getBoundingClientRect().bottom <= 0) low = mid + 1;
            else high = mid;
        }
        for (let i = Math.max(0, low - 1); i < pages.length; i++) {
            const place = this.readOne(set, i);
            if (place && place.box.top >= height) break;
        }
        const own = indexOf(set, this.own, 0);
        if (own >= 0 && !this.places.has(this.own)) this.readOne(set, own);
        const now = over && this.places.get(this.own);
        if (now && !same(now.screen, held!.screen)) {
            const p = now.page.createSVGPoint();
            [p.x, p.y] = [over.x, over.y];
            const seen = p.matrixTransform(now.screen);
            this.shift = { x: seen.x - this.last!.clientX, y: seen.y - this.last!.clientY };
        }
        this.watch();
    }

    /** Reads the places again in the frame's next step. */
    private readAgain(set: PageSet) {
        const view = set.context.root.defaultView;
        if (!view || this.again?.view === view) return;
        if (this.again) this.again.view.cancelAnimationFrame(this.again.frame);
        const frame = view.requestAnimationFrame(() => {
            this.again = null;
            this.refresh(true);
        });
        this.again = { view, frame };
    }

    /** The places read again while a gesture holds them, with `keep` where the pages moved
     * otherwise than by a scroll; else let go. */
    private refresh(keep = false) {
        if (this.live() && this.set) this.read(this.set, keep);
        else this.stop();
    }

    /** Hears the scrolls and resizes of `set`'s frame, and the pressed page's size. */
    private hear(set: PageSet) {
        const view = set.context.root.defaultView;
        if (!view || view === this.view) return;
        this.stop();
        this.view = view;
        this.heard = new AbortController();
        const options = { passive: true, signal: this.heard.signal };
        view.addEventListener('scroll', () => this.refresh(), options);
        view.addEventListener('resize', () => this.refresh(true), options);
        this.sizes = new view.ResizeObserver(([seen]) => {
            const place = this.places.get(this.own);
            const { width, height } = seen?.contentRect ?? { width: 0, height: 0 };
            if (place?.page === seen?.target && !sized(place.box, width, height))
                this.refresh(true);
        });
    }

    /** Watches the page pressed: a zoom changes its size. */
    private watch() {
        const page = this.places.get(this.own)?.page ?? null;
        if (page === this.watched) return;
        this.sizes?.disconnect();
        this.watched = page;
        if (page) this.sizes?.observe(page);
    }

    private stop() {
        this.heard?.abort();
        this.sizes?.disconnect();
        if (this.again) this.again.view.cancelAnimationFrame(this.again.frame);
        [this.heard, this.sizes, this.view, this.again, this.watched, this.last] = [
            null,
            null,
            null,
            null,
            null,
            null,
        ];
        this.shift = { x: 0, y: 0 };
        this.places.clear();
    }
}

/** The places `g`'s gestures read, made when a gesture first asks for them: kept while a gesture
 * holds them, a press waits or one is carried. */
export const placesOf = (g: Gestures) =>
    (g.places ??= new PagePlaces(() => holding(g) || !!g.waiting || !!g.carried));
