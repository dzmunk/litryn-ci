// A page's row in Pages (docs/EDITOR_APP.md "Pages: text flows and pages"): its miniature with
// each object's place, its number and label, side, what made it (a paginate, a break, a spread)
// and its accessible name, under a head where an owner's run starts: a text flow (a paginate,
// whose pages its text makes) or a designed page; and its context menu, the verbs its owner
// takes.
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
export function producerOf(graph: PublishingState, index: number) {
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
    const page = producer === graph.pages[index]!.id;
    // A text flow's head is a button: it folds its pages away and opens its menu.
    const head = document.createElement(page ? 'span' : 'button');
    head.className = 'page-row__group';
    head.dataset.test = 'pages.group';
    if (page) head.append(make('b', undefined, producerName(graph, producer)), ' · page');
    else {
        // One run of words beside the icon, which breaks only between them: in a column of the
        // panel's width it takes two lines at most, its count whole.
        const words = make('span');
        words.append(
            'Text\u00a0flow · ',
            make('b', undefined, producerName(graph, producer)),
            ` · ${count}\u00a0page${count === 1 ? '' : 's'}`,
        );
        head.append(words);
        head.setAttribute('aria-expanded', 'true');
        head.title = say('publishing.flow-head', { flow: producerName(graph, producer) });
    }
    prependIcon(head, page ? 'page' : 'pages');
    if (page) head.title = head.textContent;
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
    return { li, button, miniature, head: head instanceof HTMLButtonElement ? head : null };
}

/** The row's context menu: a designed page takes Add, Delete and Move Page; a page a text flow
 * makes takes Go to Page and its flow's verbs, Move Text Flow and its settings, and never Delete
 * (`act` chooses the page first). A blank page a break makes offers no Delete either. */
export function pageRowMenu(
    button: HTMLButtonElement,
    index: number,
    page: Page,
    act: (action: PageAction | 'go') => void,
) {
    if (button.disabled) return;
    const verb = (action: PageAction | 'go') => ({ onSelect: () => act(action) });
    contextMenu(
        button,
        `Page ${index + 1}`,
        () =>
            page.flow !== null
                ? [
                      { ...verb('go'), label: 'Go to Page', test: 'pages.menu-go' },
                      ...flowItems(verb),
                  ]
                : [
                      { ...verb('add'), label: 'Add Page', test: 'pages.menu-add' },
                      {
                          ...verb('delete'),
                          label: 'Delete Page',
                          test: 'pages.menu-delete',
                          disabled: page.opening === 'blank',
                          reason: say('publishing.page-delete-made'),
                      },
                      {
                          ...verb('earlier'),
                          label: 'Move Page Earlier',
                          test: 'pages.menu-earlier',
                      },
                      { ...verb('later'), label: 'Move Page Later', test: 'pages.menu-later' },
                      {
                          ...verb('decorations'),
                          label: 'Decorations…',
                          test: 'pages.menu-decorations',
                      },
                  ],
        { test: 'pages.menu' },
    );
}

/** A text flow's verbs: its settings (its pages' Properties), moving it whole, its decorations,
 * and a designed page added. */
function flowItems(verb: (action: PageAction | 'go') => { onSelect: () => void }) {
    return [
        { ...verb('go'), label: 'Text Flow Settings…', test: 'pages.menu-flow-settings' },
        { ...verb('earlier'), label: 'Move Text Flow Earlier', test: 'pages.menu-earlier' },
        { ...verb('later'), label: 'Move Text Flow Later', test: 'pages.menu-later' },
        { ...verb('decorations'), label: 'Decorations…', test: 'pages.menu-decorations' },
        { ...verb('add'), label: 'Add Page', test: 'pages.menu-add' },
    ];
}

/** A text flow head's menu (its first page chosen by `act`). */
export function flowHeadMenu(
    head: HTMLButtonElement,
    name: string,
    act: (action: PageAction | 'go') => void,
) {
    const verb = (action: PageAction | 'go') => ({ onSelect: () => act(action) });
    contextMenu(head, `Text flow ${name}`, () => flowItems(verb), { test: 'pages.flow-menu' });
}
