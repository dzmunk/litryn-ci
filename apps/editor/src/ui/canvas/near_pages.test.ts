import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { CanvasObject } from '../../edits/object_change';
import type { PublishingState } from '../../protocol';
import type { CanvasContext, Gestures, Installation } from './installation';
import { drawsOver, heldKeys, NearPages } from './near_pages';

/** A page frame's view that says which pages it shows, as the page's own code measures them. */
class View extends EventTarget {
    private shown: readonly [number, number] = [0, 0];
    litrynViewport = () => this.shown;
    /** The pages `first` to before `end` show now. */
    show(first: number, end: number) {
        this.shown = [first, end];
        this.dispatchEvent(new Event('litryn-viewed'));
    }
}

/** A page frame's document, its view one that says which pages show (`telling`), and `n` pages. */
function frame(n: number, telling = true) {
    const view = telling ? new View() : new EventTarget();
    const root = Object.assign(new EventTarget(), { defaultView: view }) as unknown as Document;
    return { root, view: view as View, pages: made(n) };
}
const made = (n: number) =>
    Array.from({ length: n }, (_, i) => ({ index: i }) as unknown as SVGSVGElement);
const indices = (all: readonly SVGSVGElement[], near: ReadonlySet<SVGSVGElement>) =>
    [...near].map((page) => all.indexOf(page));

test('the pages drawn over are those the view shows and one on each side', () => {
    const { root, view, pages } = frame(103);
    let moved = 0;
    const near = new NearPages(() => moved++);
    // Before the view has measured: the first page.
    assert.deepEqual(indices(pages, near.of(root, pages)), [0]);
    view.show(0, 1);
    assert.equal(moved, 1, 'the first page shown: the one after it is near');
    assert.deepEqual(indices(pages, near.of(root, pages)), [0, 1]);
    view.show(50, 52);
    assert.equal(moved, 2, 'scrolled: told once');
    assert(near.changed());
    assert.deepEqual(indices(pages, near.of(root, pages)), [49, 50, 51, 52]);
    assert(!near.changed(), 'drawn over');
    view.show(102, 103);
    assert.deepEqual(indices(pages, near.of(root, pages)), [101, 102], 'the last: one before it');
});

test('pages that replace those shown are drawn over in their place', () => {
    const { root, view, pages } = frame(10);
    let moved = 0;
    const near = new NearPages(() => moved++);
    near.of(root, pages);
    view.show(4, 6);
    near.of(root, pages);
    // A publication replaced every page, and one fewer.
    const again = made(9);
    moved = 0;
    assert.deepEqual(indices(again, near.of(root, again)), [3, 4, 5, 6]);
    view.show(4, 6);
    assert.equal(moved, 0, 'the same places shown: nothing to draw again');
    // A shorter document: the pages past its end are none of those drawn over.
    const short = made(3);
    assert.deepEqual(indices(short, near.of(root, short)), [1, 2]);
});

test('another page frame is heard from then on, the one before no longer', () => {
    const before = frame(5),
        now = frame(5);
    let moved = 0;
    const near = new NearPages(() => moved++);
    near.of(before.root, before.pages);
    near.of(now.root, now.pages);
    before.view.show(3, 4);
    assert.equal(moved, 0);
    now.view.show(3, 4);
    assert.equal(moved, 1);
    assert.deepEqual(indices(now.pages, near.of(now.root, now.pages)), [2, 3, 4]);
});

test('a drawing held off by a gesture is told again once the pointer is let go', async () => {
    const { root, view, pages } = frame(20);
    let moved = 0;
    const near = new NearPages(() => moved++);
    near.of(root, pages);
    view.show(10, 11);
    assert.equal(moved, 1);
    near.again();
    near.again();
    root.dispatchEvent(new Event('pointermove'));
    await new Promise((resolve) => setTimeout(resolve));
    assert.equal(moved, 1, 'nothing let go yet');
    root.dispatchEvent(new Event('pointerup'));
    root.dispatchEvent(new Event('keyup'));
    await new Promise((resolve) => setTimeout(resolve));
    assert.equal(moved, 2, 'told once, when the pointer was let go');
    near.of(root, pages);
    near.again();
    root.dispatchEvent(new Event('pointerup'));
    await new Promise((resolve) => setTimeout(resolve));
    assert.equal(moved, 2, 'drawn over meanwhile: not told');
});

test('a page frame whose view does not say which pages show has every page drawn over', () => {
    const { root, pages } = frame(5, false);
    const near = new NearPages(() => {
        throw Error('never told');
    });
    assert.deepEqual(indices(pages, near.of(root, pages)), [0, 1, 2, 3, 4]);
    assert(!near.changed());
});

test('the handles drawn wherever their pages stand: the choice, the keyboard and what waits', () => {
    const focused = { dataset: { publishingInText: 'text 7' } };
    const context = {
        root: { activeElement: focused },
        selected: 'logo',
        chosen: ['logo', '#12'],
    } as unknown as CanvasContext;
    const g = {
        selected: '',
        focusFrame: '@frame2',
        nudge: { target: 'mark' },
        waiting: { kind: 'object', key: 'pressed' },
        carried: { kind: 'text' },
    } as unknown as Gestures;
    assert.deepEqual([...heldKeys(g, context)].sort(), [
        '#12',
        '@frame2',
        'logo',
        'mark',
        'pressed',
        'text 7',
    ]);
});

test('an object of a far page has its handle drawn while it or a group holding it is held', () => {
    const pages = made(3);
    const graph = {
        owners: [{ kind: 'page' }],
        nodes: [
            { kind: 'group', id: 'boat', owner: 0, parent: null },
            { kind: 'rectangle', id: '', owner: 0, parent: 0 },
            { kind: 'rectangle', id: 'buoy', owner: 0, parent: null },
        ],
    } as unknown as PublishingState;
    const inst = (held: string[]) =>
        ({
            context: { graph },
            pages,
            near: new Set([pages[0]]),
            held: new Set(held),
        }) as unknown as Installation;
    const hull = { id: '', node: 1, page: 2 } as unknown as CanvasObject;
    const buoy = { id: 'buoy', node: 2, page: 2 } as unknown as CanvasObject;
    const near = { id: 'near', node: null, page: 0 } as unknown as CanvasObject;
    assert(drawsOver(inst([]), near), 'on a page drawn over');
    assert(!drawsOver(inst([]), hull) && !drawsOver(inst([]), buoy), 'far, none held');
    assert(drawsOver(inst(['buoy']), buoy) && !drawsOver(inst(['buoy']), hull), 'itself held');
    assert(drawsOver(inst(['boat']), hull) && !drawsOver(inst(['boat']), buoy), 'its group held');
    assert(drawsOver(inst(['#1']), hull), 'held by its node');
});
