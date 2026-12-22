// The Pages list (docs/EDITOR_APP.md "Pages: text flows and pages"): a row per page, kept by the
// page's id while what it shows stands (`rowKey`), under its owner's head: a text flow's head folds
// its pages away and opens its menu. The list shows pages, not the source's revision: a key typed
// on a page builds no row, and its thumbnail is drawn again from its paint at rest.
import type { PublishingState } from '../../protocol';
import type { PageAction } from '../../state/events';
import { producerName } from '../../edits/pages';
import { flowHeadMenu, pageRow, pageRowMenu, producerOf, rowKey } from './page_row';
import type { PageThumbnails } from './page_thumbnails';

type Page = PublishingState['pages'][number];

interface Row {
    li: HTMLLIElement;
    button: HTMLButtonElement;
    miniature: HTMLElement;
    key: string;
    /** Its owner: a text flow's id, or the page's own. */
    producer: string;
    head: HTMLButtonElement | null;
}

/** Shows each row but those of a folded text flow, whose head alone stays. */
function fold(rows: Iterable<Row>, folded: ReadonlySet<string>) {
    for (const row of rows) {
        const away = folded.has(row.producer);
        if (row.head) {
            row.head.setAttribute('aria-expanded', String(!away));
            row.button.hidden = away;
            row.li.hidden = false;
        } else row.li.hidden = away;
    }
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

/** Text flows folded away, by id, for the document shown. */
const foldedFlows = new Set<string>();

/** A text flow's head: a click folds its pages away or shows them again, and its menu's verbs act
 * on its first page, which stands for the whole flow. */
function flowHead(
    head: HTMLButtonElement,
    [producer, name]: [string, string],
    act: (action: PageAction | 'go') => void,
    rows: () => Iterable<Row>,
) {
    head.addEventListener('click', () => {
        if (foldedFlows.has(producer)) foldedFlows.delete(producer);
        else foldedFlows.add(producer);
        fold(rows(), foldedFlows);
    });
    flowHeadMenu(head, name, act);
}

/** The Pages list in `list`, its thumbnails drawn by `thumbnails`. */
export function pageList(list: HTMLElement, thumbnails: PageThumbnails, actions: PageListActions) {
    let rows = new Map<string, Row>();
    const build = (
        graph: PublishingState,
        index: number,
        decorationsOf: Parameters<typeof rowKey>[2],
        key: string,
    ): Row => {
        const page = graph.pages[index]!;
        const { li, button, miniature, head } = pageRow(graph, index, decorationsOf, thumbnails);
        const producer = producerOf(graph, index);
        button.addEventListener('click', () => actions.choose(page, index));
        // Its menu acts on it as the Page menu does on the page chosen; Go to Page chooses it.
        const act = (action: PageAction | 'go') =>
            action === 'go' ? button.click() : actions.act(page, index, action, button);
        pageRowMenu(button, index, page, act);
        const named: [string, string] = [producer, producerName(graph, producer)];
        if (head) flowHead(head, named, act, () => rows.values());
        li.append(button);
        return { li, button, miniature, key, producer, head };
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
            for (const [id, row] of rows)
                if (next.get(id) !== row) {
                    thumbnails.drop(row.miniature);
                    row.li.remove();
                }
            thumbnails.trim(graph.pages.length);
            rows = next;
            arrange(list, [...next.values()], graph, selected);
            fold(rows.values(), foldedFlows);
        },
        /** Another document: no row is kept. */
        clear() {
            foldedFlows.clear();
            for (const row of rows.values()) thumbnails.drop(row.miniature);
            rows = new Map();
            list.replaceChildren();
            thumbnails.trim(0);
        },
    };
}
