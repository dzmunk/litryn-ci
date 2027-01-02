// Which rows of a long list stand in view, found by halving as it scrolls or a size changes: an
// observer of each row would be asked about every one of them at each frame, whatever it draws.

/** The element that scrolls `list`. */
function scrollerOf(list: HTMLElement) {
    for (let at = list.parentElement; at; at = at.parentElement)
        if (/auto|scroll/.test(getComputedStyle(at).overflowY)) return at;
    return document.documentElement;
}

/** Where `row` stands: one that makes no box itself (`display: contents`), where its last child
 * does. */
function placeOf(row: Element) {
    const own = row.getClientRects().length > 0;
    return (own ? row : (row.lastElementChild ?? row)).getBoundingClientRect();
}

/** The first of `rows`, from the top down, that ends below `y`; their number when none does. */
function firstBelow(rows: readonly Element[], y: number) {
    let low = 0,
        high = rows.length;
    while (low < high) {
        const middle = (low + high) >> 1;
        if (placeOf(rows[middle]!).bottom > y) high = middle;
        else low = middle + 1;
    }
    return low;
}

/** Tells `tell` which children of `list` stand in view each time the list scrolls, or it or what
 * scrolls it changes size, right after the layout that did; and once more after `again`, for rows
 * that changed within the same size. */
export function rowsInView(list: HTMLElement, tell: (rows: readonly Element[]) => void) {
    let scroller: Element | null = null;
    const find = () => {
        const whole = scroller === document.documentElement;
        const view = whole
            ? new DOMRect(0, 0, innerWidth, innerHeight)
            : scroller!.getBoundingClientRect();
        const rows = [...list.children].filter((row) => !(row as HTMLElement).hidden);
        const first = firstBelow(rows, view.top);
        let end = first;
        while (end < rows.length && placeOf(rows[end]!).top < view.bottom) ++end;
        tell(view.height ? rows.slice(first, end) : []);
    };
    const sizes = new ResizeObserver(() => {
        const now = scrollerOf(list);
        if (now !== scroller) {
            if (scroller) sizes.unobserve(scroller);
            sizes.observe((scroller = now));
        }
        find();
    });
    document.addEventListener(
        'scroll',
        ({ target }) => {
            if (scroller && (target === scroller || target === document)) find();
        },
        { capture: true, passive: true },
    );
    const again = () => {
        sizes.unobserve(list);
        sizes.observe(list);
    };
    again();
    return { again };
}
