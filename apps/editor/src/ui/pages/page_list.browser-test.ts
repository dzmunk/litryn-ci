import type { PublishingState } from '../../protocol';
import { assert, test } from '../../testing/browser_harness';
import { pageList } from './page_list';
import { pageThumbnails } from './page_thumbnails';

const inch = { numerator: '1', denominator: '1' };
const page = (id: string) => ({
    id,
    width: inch,
    height: inch,
    flow: null,
    written: null,
    occurrence: 1,
    label: '',
    side: null,
    opening: null,
    spread: null,
});
/** Three one-inch pages, a frame on each; a new graph each time, as each read brings. */
const pages = (frameTop = 0.25) =>
    ({
        pages: [page('a'), page('b'), page('c')],
        flows: [],
        frames: [0, 1, 2].map((index) => ({
            page: index,
            lengths: [
                inch,
                { numerator: String(index === 1 ? frameTop : 0.25), denominator: '1' },
                inch,
                inch,
            ],
        })),
        images: [],
        graphics: [],
    }) as unknown as PublishingState;
const rest = () => new Promise((done) => setTimeout(done, 700));

/** The Pages list of `pages()` in `root`, its thumbnails read from a preview whose page b's
 * lines change with publication 3; `bars` counts the thumbnails' drawn lines. */
function shownList(root: HTMLElement) {
    const style = document.createElement('style');
    style.textContent =
        '.page-row__miniature { display: block; position: relative; width: 52px; height: 52px }';
    const list = document.createElement('ol');
    root.append(style, list);
    const view = {
        litrynPreview: { publication: '1' },
        litrynPageLines: (publication: string, index: number) => [
            [0.1, 0.9, 0.2, 0.05, 'black'],
            [0.1, index === 1 && publication === '3' ? 0.4 : 0.9, 0.5, 0.05, 'black'],
        ],
    };
    const thumbnails = pageThumbnails(
        list,
        () => ({ contentWindow: view }) as unknown as HTMLIFrameElement,
    );
    const chosen: string[] = [];
    const shown = pageList(list, thumbnails, {
        choose: (p) => void chosen.push(p.id),
        act: () => undefined,
    });
    const counted = { bars: 0, changes: [] as MutationRecord[] };
    const fill = CanvasRenderingContext2D.prototype.fillRect;
    CanvasRenderingContext2D.prototype.fillRect = function (...args) {
        ++counted.bars;
        return fill.apply(this, args);
    };
    const observer = new MutationObserver((records) => counted.changes.push(...records));
    return {
        list,
        chosen,
        counted,
        /** Shows publication `publication` of `graph`, `selected` current, and waits for rest. */
        async show(publication: string, graph: PublishingState, selected = 'a') {
            view.litrynPreview.publication = publication;
            shown.show(graph, selected);
            thumbnails.painted();
            await rest();
            counted.changes.push(...observer.takeRecords());
        },
        watch() {
            counted.bars = 0;
            counted.changes.length = 0;
            observer.observe(list, { subtree: true, childList: true, attributes: true });
        },
        end() {
            observer.disconnect();
            CanvasRenderingContext2D.prototype.fillRect = fill;
        },
    };
}

test('a key typed on a page builds no Pages row and draws no thumbnail again', async (root) => {
    const s = shownList(root);
    try {
        await s.show('1', pages());
        assert.equal(s.list.children.length, 3, 'a row per page');
        assert.equal(s.counted.bars, 6, 'each page in view drawn once, at rest');
        s.watch();
        // A new revision and publication, the same pages and lines.
        await s.show('2', pages());
        assert.equal(s.counted.changes.length, 0, 'no row is touched for nothing new shown');
        assert.equal(s.counted.bars, 0, 'and no thumbnail is drawn again for lines that stand');
    } finally {
        s.end();
    }
});

/** How often the first page of `graph` has been read. */
function readings(graph: PublishingState) {
    let times = 0;
    Object.defineProperty(graph.pages[0], 'label', {
        enumerable: true,
        get: () => (++times, ''),
    });
    return () => times;
}

test('a caret moved to another page marks that page, and reads none again', async (root) => {
    const s = shownList(root);
    try {
        const graph = pages(),
            read = readings(graph);
        await s.show('1', graph);
        const first = read();
        s.watch();
        await s.show('1', graph, 'c');
        const marked = [...s.list.querySelectorAll('[aria-current=page]')];
        assert.equal(marked.length, 1, 'one page is the current one');
        assert.ok(s.list.children[2]!.contains(marked[0]!), 'the page the caret came to');
        assert.equal(s.counted.changes.length, 2, 'its mark, and that of the page left');
        await s.show('1', graph, 'c');
        assert.equal(read(), first, 'no page is read again for a caret');
        // Text typed moves what is written after it and brings another graph, of the same tables.
        const typed = { ...graph, owners: [], origin: { start: 1, length: 9 } };
        await s.show('2', typed, 'c');
        assert.equal(read(), first, 'nor for text typed');
        await s.show('3', { ...typed, pages: [...graph.pages] }, 'c');
        assert.ok(read() > first, 'a page list of its own is read');
    } finally {
        s.end();
    }
});

test('a page changed builds its own row and draws its own thumbnail, no other', async (root) => {
    const s = shownList(root);
    try {
        await s.show('1', pages());
        const rows = [...s.list.children];
        s.watch();
        // Page b's frame moved and its text changed.
        await s.show('3', pages(0.5));
        const now = [...s.list.children];
        assert.ok(now[0] === rows[0] && now[2] === rows[2], 'pages a and c keep their rows');
        assert.ok(now[1] !== rows[1], 'page b has a new row');
        const b = (n: Node) => n === s.list || rows[1]!.contains(n) || now[1]!.contains(n);
        assert.ok(
            s.counted.changes.every((c) => [c.target, ...c.addedNodes, ...c.removedNodes].every(b)),
            'only page b’s row is replaced',
        );
        assert.equal(s.counted.bars, 2, 'only page b’s thumbnail is drawn again');
        // Choosing page c marks its kept row, which still chooses its page.
        await s.show('3', pages(0.5), 'c');
        const current = (li: Element) => li.querySelector('button')!.getAttribute('aria-current');
        assert.equal(current(rows[0]!), null, 'a is no longer current');
        assert.equal(current(rows[2]!), 'page', 'c is');
        rows[2]!.querySelector('button')!.click();
        assert.equal(s.chosen.join(), 'c', 'a kept row chooses its page');
    } finally {
        s.end();
    }
});

test('a page moved or deleted moves or takes away its row, keeping the others', () => {
    const list = document.createElement('ol');
    const thumbnails = pageThumbnails(
        list,
        () => ({ contentWindow: null }) as unknown as HTMLIFrameElement,
    );
    const shown = pageList(list, thumbnails, { choose: () => undefined, act: () => undefined });
    const graph = pages();
    shown.show(graph, 'a');
    const [a, b, c] = [...list.children];
    // c moved first: every row's number changes, so each is built again, in the pages' order.
    const moved = pages();
    moved.pages.reverse();
    shown.show(moved, 'a');
    assert.equal(
        [...list.children].map((li) => li.querySelector('button')!.textContent!.slice(0, 6)).join(),
        'Page 1,Page 2,Page 3',
        'the rows follow the pages’ order',
    );
    assert.equal(list.children.length, 3, 'no row is left behind');
    // b deleted: a keeps its row, c's number changes.
    shown.show(pages(), 'a');
    const [a2] = [...list.children];
    const fewer = pages();
    fewer.pages.splice(1, 1);
    fewer.frames.splice(1, 1);
    fewer.frames[1]!.page = 1;
    shown.show(fewer, 'a');
    assert.equal(list.children.length, 2, 'the deleted page’s row is gone');
    assert.ok(list.children[0] === a2, 'page a keeps its row');
    assert.ok(![a, b, c].includes(list.children[1]!), 'the page after it is built again');
});
