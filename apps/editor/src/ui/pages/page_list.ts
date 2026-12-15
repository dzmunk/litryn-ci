// The Pages list (docs/EDITOR_APP.md "GUI controls"): a row per page, kept by the page's id while
// what it shows stands (`rowKey`). The list shows pages, not the source's revision: a key typed on
// a page builds no row.
import type { PublishingState } from '../../protocol';
import type { PageAction } from '../../state/events';
import { pageRow, pageRowMenu, rowKey } from './page_row';

type Page = PublishingState['pages'][number];

interface Row {
    li: HTMLLIElement;
    button: HTMLButtonElement;
    key: string;
}

/** Puts `rows` in the pages' order, moving only a row out of its place, and marks the current. */
function arrange(list: HTMLElement, rows: Row[], graph: PublishingState, selected: string) {
    let at = list.firstElementChild;
    for (const row of rows)
        if (row.li === at) at = at.nextElementSibling;
        else list.insertBefore(row.li, at);
    for (const [index, row] of rows.entries()) {
        const current = graph.pages[index]!.id === selected;
        if (current === (row.button.getAttribute('aria-current') === 'page')) continue;
        if (current) row.button.setAttribute('aria-current', 'page');
        else row.button.removeAttribute('aria-current');
    }
}

/** What a row does: a press chooses its page, its menu acts on it. */
interface PageListActions {
    choose(page: Page, index: number): void;
    act(page: Page, index: number, action: PageAction, button: HTMLButtonElement): void;
}

/** The Pages list in `list`. */
export function pageList(list: HTMLElement, actions: PageListActions) {
    let rows = new Map<string, Row>();
    const build = (
        graph: PublishingState,
        index: number,
        decorationsOf: Parameters<typeof rowKey>[2],
        key: string,
    ): Row => {
        const page = graph.pages[index]!;
        const { li, button } = pageRow(graph, index, decorationsOf);
        button.addEventListener('click', () => actions.choose(page, index));
        // Its menu acts on it as the Page menu does on the page chosen.
        pageRowMenu(button, index, page, (action) => actions.act(page, index, action, button));
        li.append(button);
        return { li, button, key };
    };
    return {
        /** Shows `graph`'s pages, `selected` the current one: a row whose page shows what it
         * showed is kept as it stands. */
        show(
            graph: PublishingState,
            selected: string,
            decorationsOf: Parameters<typeof rowKey>[2],
        ) {
            const next = new Map<string, Row>();
            for (const index of graph.pages.keys()) {
                // A page's id names it; one written twice keeps its rows apart by its place.
                let id = graph.pages[index]!.id;
                while (next.has(id)) id += '\u0000';
                const key = rowKey(graph, index, decorationsOf),
                    kept = rows.get(id);
                if (kept?.key === key) next.set(id, kept);
                else next.set(id, build(graph, index, decorationsOf, key));
            }
            for (const [id, row] of rows) if (next.get(id) !== row) row.li.remove();
            rows = next;
            arrange(list, [...next.values()], graph, selected);
        },
        /** Another document: no row is kept. */
        clear() {
            rows = new Map();
            list.replaceChildren();
        },
    };
}
