// The Pages list (docs/EDITOR_APP.md "Pages: text flows and pages"): a row per page, kept by the
// page's id while what it shows stands (`rowKey`), under its owner's head: a text flow's head folds
// its pages away and opens its menu. The list shows pages, not the source's revision: a key typed
// on a page builds no row, and its thumbnail is drawn again from its paint at rest.
import type { PublishingState } from '../../protocol';
import type { PageAction } from '../../state/events';
import { decorationsIn } from '../../edits/decorations';
import { producerName, producerOf } from '../../edits/pages';
import { flowHeadMenu, pageRow, pageRowMenu, placesByPage, rowKey } from './page_row';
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

/** Puts `rows` in the pages' order, moving only a row out of its place. */
function arrange(list: HTMLElement, rows: Iterable<Row>) {
    let at = list.firstElementChild;
    for (const row of rows)
        if (row.li === at) at = at.nextElementSibling;
        else list.insertBefore(row.li, at);
}

/** What a row does: a press chooses its page, its menu acts on it. */
interface PageListActions {
    choose(page: Page): void;
    act(page: Page, action: PageAction): void;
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

/** Page `index`'s row, which chooses the page and acts on it, under its owner's head where the
 * owner's run starts; `rows` are the list's then. */
function rowOf(
    graph: PublishingState,
    index: number,
    { button, head, ...row }: ReturnType<typeof pageRow>,
    actions: PageListActions,
    rows: () => Iterable<Row>,
): Omit<Row, 'key'> {
    const page = graph.pages[index]!,
        producer = producerOf(graph, index);
    button.addEventListener('click', () => actions.choose(page));
    // Its menu acts on it as the Page menu does on the page chosen; Go to Page chooses it.
    const act = (action: PageAction | 'go') =>
        action === 'go' ? actions.choose(page) : actions.act(page, action);
    pageRowMenu(button, index, page, act);
    if (head) flowHead(head, [producer, producerName(graph, producer)], act, rows);
    row.li.append(button);
    return { ...row, button, producer, head };
}

/** The tables of the graph a row is made of, with the decorations. Text typed changes none. */
const LISTED = ['pages', 'flows', 'frames', 'images', 'graphics'] as const;
const decorated = (graph: PublishingState) => JSON.stringify([...decorationsIn(graph)]);

/** Whether `graph`'s rows are those of the graph `shown`. */
const sameRows = (shown: PublishingState | null, graph: PublishingState) =>
    shown === graph ||
    (!!shown &&
        LISTED.every((table) => shown[table] === graph[table]) &&
        decorated(shown) === decorated(graph));

/** The Pages list in `list`, its thumbnails drawn by `thumbnails`. */
export function pageList(list: HTMLElement, thumbnails: PageThumbnails, actions: PageListActions) {
    let rows = new Map<string, Row>(),
        // The graph the rows show, and the row marked current.
        shown: PublishingState | null = null,
        current: Row | undefined;
    /** Draws `graph`'s pages: a row whose page shows what it showed is kept as it stands. */
    function draw(graph: PublishingState) {
        const decorations = decorationsIn(graph);
        const next = new Map<string, Row>(),
            places = placesByPage(graph);
        for (const index of graph.pages.keys()) {
            // A page's id names it; one written twice keeps its rows apart by its place.
            let id = graph.pages[index]!.id;
            while (next.has(id)) id += '\u0000';
            const key = rowKey(graph, index, places[index]!, decorations),
                kept = rows.get(id);
            if (kept?.key === key) {
                next.set(id, kept);
                continue;
            }
            const made = pageRow(graph, index, places[index]!, decorations, thumbnails);
            next.set(id, { ...rowOf(graph, index, made, actions, () => rows.values()), key });
        }
        for (const [id, row] of rows)
            if (next.get(id) !== row) {
                thumbnails.drop(row.miniature);
                row.li.remove();
            }
        thumbnails.trim(graph.pages.length);
        rows = next;
        arrange(list, rows.values());
        fold(rows.values(), foldedFlows);
    }
    return {
        /** Shows `graph`'s pages, `selected` the current one. Every caret moved comes here, so a
         * graph the list shows already is not read again: each read of the document brings a new
         * one, never changed after. */
        show(graph: PublishingState, selected: string) {
            if (!sameRows(shown, graph)) draw(graph);
            shown = graph;
            const now = rows.get(selected);
            if (now === current) return;
            current?.button.removeAttribute('aria-current');
            now?.button.setAttribute('aria-current', 'page');
            current = now;
        },
        /** Another document: no row is kept. */
        clear() {
            foldedFlows.clear();
            for (const row of rows.values()) thumbnails.drop(row.miniature);
            rows = new Map();
            shown = null;
            current = undefined;
            list.replaceChildren();
            thumbnails.trim(0);
        },
    };
}
