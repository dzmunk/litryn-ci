// A toolbar row narrower than its controls: the groups that do not fit move, from the end, into
// a panel the » button opens below it, and move back as the row widens. The controls are the same
// elements in either place, so their state and their commands are unchanged. The row is fitted
// only when its width changes or other items show in it, never per keystroke, and always after the
// frame's layout, never where its fields were just written (EDITOR_APP "A drag reads no layout").
import './toolbar_overflow.css';
import { button } from '../kit/button';
import { make, uid } from '../kit/dom';
import { standAt } from '../kit/stand_at';

/** Whether an item takes space in its row (a hidden one does not). */
const shown = (item: Element) => item.getClientRects().length > 0;

/** The last item still shown in the row. */
const lastShown = (row: HTMLElement) =>
    [...row.children].reverse().find(shown) as HTMLElement | undefined;

/** Reattaching the whole row blurs a field that still fits. Put back only the panel's items,
 * from the end so each goes before its next neighbour, even a hidden one. */
function restoreItems(row: HTMLElement, panel: HTMLElement, items: readonly HTMLElement[]) {
    for (let k = items.length - 1; k >= 0; --k) {
        const item = items[k]!;
        if (item.parentElement === panel) row.insertBefore(item, items[k + 1] ?? null);
    }
}

/** Opens and closes the panel, which stands against the button (kit/stand_at.ts): a click outside
 * or Escape closes it. */
function popover(more: HTMLButtonElement, panel: HTMLElement) {
    let standing: AbortController | undefined;
    const close = () => {
        if (panel.hidden) return;
        panel.hidden = true;
        more.setAttribute('aria-expanded', 'false');
        standing?.abort();
    };
    const open = () => {
        panel.hidden = false;
        more.setAttribute('aria-expanded', 'true');
        standing = standAt(panel, more, more, close);
    };
    more.addEventListener('click', () => (panel.hidden ? open() : close()));
    panel.addEventListener('keydown', (event) => {
        if (event.key !== 'Escape') return;
        event.stopPropagation();
        close();
        more.focus();
    });
    return close;
}

/** `row` in a box as wide as it may be, with a » button after it for the items that do not fit;
 * the box's width alone fits them (the button showing changes the row's, not the box's). */
export function toolbarOverflow(row: HTMLElement, options: { test?: string } = {}) {
    const items = [...row.children] as HTMLElement[];
    const panel = make('div', 'toolbar-overflow__panel');
    panel.setAttribute('role', 'group');
    panel.setAttribute('aria-label', 'More controls');
    panel.id = uid('more-controls');
    panel.hidden = true;
    const more = button({
        label: 'More controls',
        icon: 'chevRight',
        iconOnly: true,
        test: options.test,
    });
    more.classList.add('toolbar-overflow__more');
    more.setAttribute('aria-haspopup', 'true');
    more.setAttribute('aria-expanded', 'false');
    more.setAttribute('aria-controls', panel.id);
    more.hidden = true;
    const close = popover(more, panel);
    const fit = () => {
        close();
        if (panel.childElementCount) restoreItems(row, panel, items);
        more.hidden = true;
        if (!shown(row) || row.scrollWidth <= row.clientWidth) return;
        more.hidden = false;
        while (row.scrollWidth > row.clientWidth) {
            const last = lastShown(row);
            if (!last) break;
            panel.prepend(last);
        }
        // A rule left at the row's end separates nothing.
        for (let tail = lastShown(row); tail?.dataset.rule !== undefined; tail = lastShown(row))
            panel.prepend(tail);
    };
    // Which items showed when the row was last fitted for them.
    let fitted = '';
    const root = make('div', 'toolbar-overflow');
    row.classList.add('toolbar-overflow__row');
    root.append(row, more, panel);
    const observer = new ResizeObserver(fit);
    observer.observe(root);
    return {
        root,
        /** Fits the row again where other items show in it now than when it last did, once the
         * frame has laid it out: observed afresh, the box is reported after the next layout. */
        refit() {
            const now = items.map((item) => (item.hidden ? '-' : '+')).join('');
            if (now === fitted) return;
            fitted = now;
            observer.unobserve(root);
            observer.observe(root);
        },
        destroy() {
            close();
            observer.disconnect();
        },
    };
}
