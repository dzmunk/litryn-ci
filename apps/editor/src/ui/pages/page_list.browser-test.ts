import type { PublishingState } from '../../protocol';
import { assert, test } from '../../testing/browser_harness';
import { pageList } from './page_list';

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
/** Three one-inch pages, a frame on each, page b's at `top`; a new graph each time, as each read
 * brings. */
const pages = (top = 0.25) =>
    ({
        pages: [page('a'), page('b'), page('c')],
        flows: [],
        frames: [0, 1, 2].map((index) => ({
            page: index,
            lengths: [
                inch,
                { numerator: String(index === 1 ? top : 0.25), denominator: '1' },
                inch,
                inch,
            ],
        })),
        images: [],
        graphics: [],
    }) as unknown as PublishingState;

/** The Pages list in `root`, and the mutations made in it while watched. */
function shownList(root: HTMLElement) {
    const list = document.createElement('ol');
    root.append(list);
    const chosen: string[] = [];
    const shown = pageList(list, { choose: (p) => void chosen.push(p.id), act: () => undefined });
    const changes: MutationRecord[] = [];
    const observer = new MutationObserver((records) => changes.push(...records));
    return {
        list,
        chosen,
        changes,
        show(graph: PublishingState, selected = 'a') {
            shown.show(graph, selected, () => []);
            changes.push(...observer.takeRecords());
        },
        watch() {
            changes.length = 0;
            observer.observe(list, { subtree: true, childList: true, attributes: true });
        },
        end: () => observer.disconnect(),
    };
}

test('a key typed on a page builds no Pages row', (root) => {
    const s = shownList(root);
    s.show(pages());
    assert.equal(s.list.children.length, 3, 'a row per page');
    s.watch();
    // A new revision and publication, the same pages.
    s.show(pages());
    s.end();
    assert.equal(s.changes.length, 0, 'no row is touched for nothing new shown');
});

test('a page changed builds its own row, no other, and a kept row still chooses', (root) => {
    const s = shownList(root);
    s.show(pages());
    const rows = [...s.list.children];
    s.watch();
    // Page b's frame moved.
    s.show(pages(0.5));
    s.end();
    const now = [...s.list.children];
    assert.ok(now[0] === rows[0] && now[2] === rows[2], 'pages a and c keep their rows');
    assert.ok(now[1] !== rows[1], 'page b has a new row');
    const b = (n: Node) => n === s.list || rows[1]!.contains(n) || now[1]!.contains(n);
    assert.ok(
        s.changes.every((c) => [c.target, ...c.addedNodes, ...c.removedNodes].every(b)),
        'only page b’s row is replaced',
    );
    // Choosing page c marks its kept row, which still chooses its page.
    s.show(pages(0.5), 'c');
    const current = (li: Element) => li.querySelector('button')!.getAttribute('aria-current');
    assert.equal(current(rows[0]!), null, 'a is no longer current');
    assert.equal(current(rows[2]!), 'page', 'c is');
    rows[2]!.querySelector('button')!.click();
    assert.equal(s.chosen.join(), 'c', 'a kept row chooses its page');
});

test('a page moved or deleted moves or takes away its row, keeping the others', () => {
    const list = document.createElement('ol');
    const shown = pageList(list, { choose: () => undefined, act: () => undefined });
    const graph = pages();
    shown.show(graph, 'a', () => []);
    const [a, b, c] = [...list.children];
    // c moved first: every row's number changes, so each is built again, in the pages' order.
    const moved = pages();
    moved.pages.reverse();
    shown.show(moved, 'a', () => []);
    assert.equal(
        [...list.children].map((li) => li.querySelector('button')!.textContent!.slice(0, 6)).join(),
        'Page 1,Page 2,Page 3',
        'the rows follow the pages’ order',
    );
    assert.equal(list.children.length, 3, 'no row is left behind');
    // b deleted: a keeps its row, c's number changes.
    shown.show(pages(), 'a', () => []);
    const [a2] = [...list.children];
    const fewer = pages();
    fewer.pages.splice(1, 1);
    fewer.frames.splice(1, 1);
    fewer.frames[1]!.page = 1;
    shown.show(fewer, 'a', () => []);
    assert.equal(list.children.length, 2, 'the deleted page’s row is gone');
    assert.ok(list.children[0] === a2, 'page a keeps its row');
    assert.ok(![a, b, c].includes(list.children[1]!), 'the page after it is built again');
});
