// The canvas's own elements, kept from one installation to the next (EDITOR_APP "Handles drawn
// again"): an installation asks for each by where it stands and its key, and has the one drawn there
// before, as it stands, while that one is still there; so a press on it, the pointer it holds and the
// browser's own click and double click go on across the redraw. What an installation writes on one is
// written only where it changes (`setAttributes`, `setStyle`, `setText`), and once it is drawn
// (`settle`) whatever it no longer asks for is gone: an element, an attribute, a style. The children
// of each element stand in the order asked for, the fewest moved, for a move ends a press's capture
// and click as a removal does. A redraw that changes nothing writes nothing.

/** Makes an SVG element in the document the canvas draws in. */
type Make = <T extends keyof SVGElementTagNameMap>(name: T) => SVGElementTagNameMap[T];

type Written = { names: Set<string>; styles: Set<string> };
/** What the installation that last asked for each element wrote on it. */
const written = new WeakMap<Element, Written>();

/** Sets each attribute to its value's text where it is not that already; null removes it. */
export function setAttributes(
    element: Element,
    attributes: Record<string, string | number | null>,
) {
    const names = written.get(element)?.names;
    for (const [name, value] of Object.entries(attributes)) {
        if (value === null) {
            if (element.hasAttribute(name)) element.removeAttribute(name);
            continue;
        }
        names?.add(name);
        const text = String(value);
        if (element.getAttribute(name) !== text) element.setAttribute(name, text);
    }
}

/** Sets each style property (by its CSS name) where it is not that already; '' removes it. */
export function setStyle(element: Element, styles: Record<string, string>) {
    const style = (element as SVGElement).style;
    const names = written.get(element)?.styles;
    for (const [name, value] of Object.entries(styles)) {
        if (value) names?.add(name);
        if (style.getPropertyValue(name) !== value) style.setProperty(name, value);
    }
}

/** Sets the element's text where it is not that already. */
export function setText(element: Element, text: string) {
    if (element.textContent !== text) element.textContent = text;
}

/** The elements of the canvas's installations, by parent and key. */
export class KeptElements {
    /** Each parent's elements by key, the latest drawn. */
    private readonly owned = new Map<Element, Map<string, Element>>();
    /** What the installation drawing now asked for under each parent, in order, and the one
     * before's. */
    private asked = new Map<Element, Element[]>();
    private before = new Map<Element, Element[]>();
    private readonly now = new Set<Element>();
    private readonly ours = new WeakSet<Element>();
    /** The copies of the page's paint among them, which hold nothing of the canvas's own. */
    private readonly copies = new WeakSet<Element>();
    /** Elements another of the same key replaced: gone once it is drawn. */
    private replaced: Element[] = [];
    private drawing = false;
    private make: Make | null = null;

    /** An installation begins to ask, making what it asks for with `make`: one still drawing is
     * drawn first. */
    begin(make: Make) {
        if (this.drawing) this.settle();
        this.drawing = true;
        this.make = make;
        this.now.clear();
        this.before = this.asked;
        this.asked = new Map();
    }

    /** `parent`'s element `key`, a `name`: the one drawn there before while it still stands there,
     * else a new one, placed after what was asked for there before it. Asked for while a gesture
     * runs, it is the installation's too. */
    take<T extends keyof SVGElementTagNameMap>(
        parent: Element,
        key: string,
        name: T,
    ): SVGElementTagNameMap[T] {
        let kids = this.owned.get(parent);
        if (!kids) this.owned.set(parent, (kids = new Map()));
        let order = this.asked.get(parent);
        if (!order) this.asked.set(parent, (order = []));
        const was = kids.get(key);
        const stands = was?.parentNode === parent && was.localName === name;
        if (stands && this.now.has(was!)) return was as SVGElementTagNameMap[T];
        const element = stands ? was! : this.make!(name);
        if (!stands) this.put(parent, key, element, was, order);
        this.now.add(element);
        order.push(element);
        written.set(element, { names: new Set(), styles: new Set() });
        // What stands on a page is marked the canvas's own (EDITOR_APP "Handles drawn again").
        if (!this.ours.has(parent)) setAttributes(element, { 'data-canvas': '' });
        return element as SVGElementTagNameMap[T];
    }

    /** `parent`'s element `key` as `copy` is, a copy of what the page paints: the one drawn there
     * before while it is the same, else `copy` in its place. Nothing on it is the canvas's own. */
    keepCopy<T extends Element>(parent: Element, key: string, copy: T): T {
        let kids = this.owned.get(parent);
        if (!kids) this.owned.set(parent, (kids = new Map()));
        let order = this.asked.get(parent);
        if (!order) this.asked.set(parent, (order = []));
        const was = kids.get(key);
        const same = was?.parentNode === parent && !this.now.has(was) && was.isEqualNode(copy);
        const element = same ? (was as T) : copy;
        if (!same) this.put(parent, key, element, was, order);
        this.copies.add(element);
        this.now.add(element);
        order.push(element);
        return element;
    }

    // Stands `element` under `parent` as its `key`, in place of `was`, which goes once drawn.
    private put(
        parent: Element,
        key: string,
        element: Element,
        was: Element | undefined,
        order: Element[],
    ) {
        if (was?.parentNode) this.replaced.push(was);
        this.ours.add(element);
        this.owned.get(parent)!.set(key, element);
        this.place(parent, element, order);
    }

    // A new element goes after the last asked for under its parent; the first, before what the
    // installation before drew there, else last.
    private place(parent: Element, element: Element, order: Element[]) {
        const after = order.findLast((e) => e.parentNode === parent);
        if (after) return after.after(element);
        const first = this.before.get(parent)?.find((e) => e.parentNode === parent);
        if (first) first.before(element);
        else parent.append(element);
    }

    /** The installation is drawn: what it did not ask for goes, and on what it did, whatever it did
     * not write; each parent's children stand in the order asked for. */
    settle() {
        this.drawing = false;
        for (const [parent, kids] of this.owned) {
            const shown = !this.ours.has(parent) || this.now.has(parent);
            for (const [key, element] of kids)
                if (!this.now.has(element)) {
                    kids.delete(key);
                    // One inside an element that goes, goes with it.
                    if (shown) element.remove();
                }
            if (!kids.size) this.owned.delete(parent);
        }
        for (const element of this.replaced) element.remove();
        this.replaced = [];
        for (const element of this.now) {
            if (this.copies.has(element)) continue;
            clean(element);
            // What was put in by hand, never asked for, goes too.
            for (const child of [...element.children]) if (!this.now.has(child)) child.remove();
        }
        for (const [parent, order] of this.asked) arrange(parent, order);
    }

    /** Removes all it drew. */
    clear() {
        for (const element of this.layers()) element.remove();
        for (const element of this.replaced) element.remove();
        this.owned.clear();
        this.now.clear();
        this.asked = new Map();
        this.before = new Map();
        this.replaced = [];
        this.drawing = false;
    }

    /** Its elements on the pages, outside its own. */
    layers() {
        const out: Element[] = [];
        for (const [parent, kids] of this.owned)
            if (!this.ours.has(parent)) out.push(...kids.values());
        return out;
    }
}

// The attributes and styles the installation that asked for `element` did not write go.
function clean(element: Element) {
    const { names, styles } = written.get(element)!;
    for (const name of element.getAttributeNames())
        if (!names.has(name) && (name !== 'style' || !styles.size)) element.removeAttribute(name);
    if (!styles.size) return;
    const style = (element as SVGElement).style;
    for (let i = style.length - 1; i >= 0; i--) {
        const property = style.item(i);
        if (!styles.has(property)) style.removeProperty(property);
    }
}

// Puts `order`, all `parent`'s, in that order among its other children, moving the fewest: those
// already in order stay, the rest go just after the one asked for before them.
function arrange(parent: Element, order: Element[]) {
    const list = order.filter((element) => element.parentNode === parent);
    if (list.length < 2) return;
    const wanted = new Set(list);
    // Each one's place from the end: the canvas draws last on its page, so the walk is short.
    const fromEnd = new Map<Element, number>();
    for (
        let c = parent.lastElementChild;
        c && fromEnd.size < wanted.size;
        c = c.previousElementSibling
    )
        if (wanted.has(c)) fromEnd.set(c, fromEnd.size);
    const stays = increasing(list.map((element) => -fromEnd.get(element)!));
    for (const [k, element] of list.entries()) {
        if (stays.has(k)) continue;
        if (k) list[k - 1]!.after(element);
        else list.find((_, j) => stays.has(j))!.before(element);
    }
}

/** The indices of a longest increasing run within `values`, not necessarily adjacent. */
function increasing(values: readonly number[]) {
    const tails: number[] = [];
    const previous = values.map(() => -1);
    for (const [i, value] of values.entries()) {
        let low = 0,
            high = tails.length;
        while (low < high) {
            const mid = (low + high) >> 1;
            if (values[tails[mid]!]! < value) low = mid + 1;
            else high = mid;
        }
        if (low) previous[i] = tails[low - 1]!;
        tails[low] = i;
    }
    const out = new Set<number>();
    for (let i = tails.at(-1) ?? -1; i >= 0; i = previous[i]!) out.add(i);
    return out;
}
