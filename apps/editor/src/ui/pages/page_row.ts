// A page's row in Pages (docs/EDITOR_APP.md "GUI controls"): its miniature with each object's
// place, its number and label, side, what made it (a paginate, a break, a spread) and its
// accessible name, under a head where a paginate's or a page's run starts; and its context menu,
// the Page menu's verbs on that page.
import './page_row.css';
import { say } from '../../messages/say';
import { producerName } from '../../edits/pages';
import type { PageAction } from '../../state/events';
import type { ExactInches, PublishingState } from '../../protocol';
import { make } from '../kit/dom';
import { prependIcon } from '../kit/icons';
import { contextMenu } from '../kit/menu';
import type { PageThumbnails } from './page_thumbnails';

type Page = PublishingState['pages'][number];

const decimal = (q: ExactInches & { negative?: boolean }) =>
    ((q.negative ? -1 : 1) * Number(q.numerator)) / Number(q.denominator);

/** A row's mark of what made its page. */
function made(text: string) {
    const mark = document.createElement('small');
    mark.className = 'page-row__generated';
    mark.dataset.test = 'pages.generated';
    mark.textContent = text;
    return mark;
}

/** Page `index`'s miniature: its proportions, and a mark where each object stands: a frame's
 * outline, a picture's block, a graphic's box. Its greeked text is drawn under them
 * (page_thumbnails.ts). */
function miniatureOf(miniature: HTMLElement, graph: PublishingState, index: number) {
    const page = graph.pages[index]!;
    miniature.className = 'page-row__miniature';
    miniature.setAttribute('aria-hidden', 'true');
    miniature.style.height = `${Math.min(90, (64 * decimal(page.height)) / decimal(page.width))}px`;
    const objects = [
        ...graph.frames.map((o) => ['frame', o] as const),
        ...graph.images.map((o) => ['image', o] as const),
        ...graph.graphics.map((o) => ['graphic', o] as const),
    ];
    for (const [kind, o] of objects.filter(([, o]) => o.page === index)) {
        const mark = document.createElement('i');
        mark.dataset.kind = kind;
        const [x, y, w, h] = o.lengths.map((q, i, all) =>
            decimal(q ?? all[i === 2 ? 3 : 2] ?? { numerator: '1', denominator: '1' }),
        );
        Object.assign(mark.style, {
            left: `${(100 * x) / decimal(page.width)}%`,
            top: `${(100 * y) / decimal(page.height)}%`,
            width: `${(100 * Math.abs(w)) / decimal(page.width)}%`,
            height: `${(100 * Math.abs(h)) / decimal(page.height)}%`,
        });
        miniature.append(mark);
    }
}

/** What made page `index`: its paginate's id (a page written in its text too), or its own. */
function producerOf(graph: PublishingState, index: number) {
    const page = graph.pages[index]!;
    const flow = page.flow ?? page.written;
    return flow === null ? page.id : graph.flows[flow].id;
}

/** The head of a producer's run of pages, on its first: its name, kind and pages. */
function groupHead(graph: PublishingState, index: number) {
    const producer = producerOf(graph, index);
    if (index > 0 && producerOf(graph, index - 1) === producer) return null;
    let count = 1;
    while (index + count < graph.pages.length && producerOf(graph, index + count) === producer)
        ++count;
    const head = document.createElement('span');
    head.className = 'page-row__group';
    head.dataset.test = 'pages.group';
    const page = producer === graph.pages[index]!.id;
    head.append(
        make('b', undefined, producerName(graph, producer)),
        page ? ' · page' : ` · paginate · ${count} page${count === 1 ? '' : 's'}`,
    );
    prependIcon(head, page ? 'page' : 'pages');
    head.title = head.textContent;
    return head;
}

/** What page `index`'s row shows: its row is built again only when this changes. Text typed on
 * a page changes none of it; the page's thumbnail is drawn again from its paint
 * (page_thumbnails.ts). */
export function rowKey(
    graph: PublishingState,
    index: number,
    decorationsOf: (graph: PublishingState, owner: string) => string[] | null,
) {
    const page = graph.pages[index]!;
    const flow = page.flow === null ? null : graph.flows[page.flow]!.id;
    const producer = producerOf(graph, index);
    let run = 0;
    if (index === 0 || producerOf(graph, index - 1) !== producer)
        while (index + run < graph.pages.length && producerOf(graph, index + run) === producer)
            ++run;
    const objects = [graph.frames, graph.images, graph.graphics].map((list) =>
        list.filter((o) => o.page === index).map((o) => o.lengths),
    );
    return JSON.stringify([
        index,
        page,
        flow === null ? null : producerName(graph, flow),
        run ? [producerName(graph, producer), run] : null,
        objects,
        decorationsOf(graph, flow ?? page.id),
    ]);
}

/** Page `index`'s row and its button, read-only where a paginate, a break or a spread made it;
 * `decorationsOf` names the decorations of a page or paginate by id; `thumbnails` draws its
 * greeked text. */
export function pageRow(
    graph: PublishingState,
    index: number,
    decorationsOf: (graph: PublishingState, owner: string) => string[] | null,
    thumbnails: PageThumbnails,
) {
    const page = graph.pages[index]!;
    const li = document.createElement('li'),
        button = document.createElement('button'),
        miniature = document.createElement('span');
    li.dataset.test = 'pages.row';
    li.dataset.testKey = String(index + 1);
    const head = groupHead(graph, index);
    if (head) li.append(head);
    button.dataset.test = 'pages.select';
    miniatureOf(miniature, graph, index);
    // With a binding a page has a side (LANGUAGE §7).
    // Its label when it is not its place (LANGUAGE §7): ii, A-1, or no number.
    const label = page.label === String(index + 1) ? '' : ` · ${page.label || 'no number'}`;
    button.append(
        miniature,
        document.createTextNode(`Page ${index + 1}${label}${page.side ? ` · ${page.side}` : ''}`),
    );
    const flow = page.flow === null ? null : graph.flows[page.flow];
    if (flow) {
        // Generated pages are derived from their flow and stay read-only.
        button.append(made(`${producerName(graph, flow.id)} · ${page.occurrence}`));
        button.dataset.generated = 'true';
        button.title = /^@/.test(flow.id)
            ? say('publishing.page-made-by', { maker: producerName(graph, flow.id) })
            : say('publishing.page-made-by-paginate', { paginate: flow.id });
    }
    // What a break made of it (LANGUAGE §7): a blank page carries nothing and is never
    // source; an opened page takes the first: decorations.
    if (page.opening) button.append(made(page.opening === 'blank' ? 'blank' : 'opens'));
    if (page.spread) button.append(made(page.spread === 'first' ? 'spread' : 'beside'));
    if (page.opening === 'blank') {
        button.dataset.generated = 'true';
        button.title = say(
            page.flow === null ? 'publishing.page-blank-spread' : 'publishing.page-blank-break',
        );
    }
    button.setAttribute(
        'aria-label',
        `Page ${index + 1}${label ? `, numbered ${page.label || 'nothing'}` : ''}${page.side ? `, ${page.side} page` : ''}${flow ? `, generated page ${page.occurrence} of ${producerName(graph, flow.id)}, read-only` : ''}${page.opening === 'blank' ? ', blank page, read-only' : page.opening === 'opened' ? ', opened by a page break' : ''}${page.spread === 'first' ? ', first page of a spread' : page.spread ? ', in a spread' : ''}${(() => {
            const decorations = decorationsOf(graph, flow ? flow.id : page.id);
            return decorations?.length ? ', decorations ' + decorations.join(', ') : '';
        })()}`,
    );
    // The blank page before a root spread is no source: it has no actions.
    if (page.opening === 'blank' && page.flow === null) button.disabled = true;
    thumbnails.add(miniature, index, [decimal(page.width), decimal(page.height)]);
    return { li, button, miniature };
}

/** The row's context menu: Add, Delete and Move Page on that page (`act` chooses it first).
 * A page a paginate makes, or a blank one, offers no Delete Page. */
export function pageRowMenu(
    button: HTMLButtonElement,
    index: number,
    page: Page,
    act: (action: PageAction) => void,
) {
    if (button.disabled) return;
    const generated = page.flow !== null || page.opening === 'blank';
    const verb = (action: PageAction) => ({ onSelect: () => act(action) });
    contextMenu(
        button,
        `Page ${index + 1}`,
        () => [
            { ...verb('add'), label: 'Add Page', test: 'pages.menu-add' },
            {
                ...verb('delete'),
                label: 'Delete Page',
                test: 'pages.menu-delete',
                disabled: generated,
                reason: say('publishing.page-delete-made'),
            },
            { ...verb('earlier'), label: 'Move Page Earlier', test: 'pages.menu-earlier' },
            { ...verb('later'), label: 'Move Page Later', test: 'pages.menu-later' },
        ],
        { test: 'pages.menu' },
    );
}
