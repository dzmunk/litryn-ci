import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { CanvasObject } from '../../edits/object_change';
import type { PublishingState } from '../../protocol';
import type { CanvasContext, Gestures, Installation } from './installation';
import { drawsOver, heldKeys, NearPages } from './near_pages';

/** The browser's account of which pages show, as a page frame's IntersectionObserver gives it. */
class Watch {
    static made: Watch[] = [];
    readonly watched = new Set<Element>();
    constructor(readonly tell: (entries: IntersectionObserverEntry[]) => void) {
        Watch.made.push(this);
    }
    observe(page: Element) {
        this.watched.add(page);
    }
    unobserve(page: Element) {
        this.watched.delete(page);
    }
    disconnect() {
        this.watched.clear();
    }
    /** The pages `shown` show now, and `gone` no longer. */
    see(shown: Element[], gone: Element[] = []) {
        this.tell([
            ...shown.map((target) => ({ target, isIntersecting: true })),
            ...gone.map((target) => ({ target, isIntersecting: false })),
        ] as unknown as IntersectionObserverEntry[]);
    }
}

/** A page frame's document whose window can tell which pages show (`watching`), and `n` pages. */
function frame(n: number, watching = true) {
    const root = Object.assign(new EventTarget(), {
        defaultView: watching ? { IntersectionObserver: Watch } : {},
    }) as unknown as Document;
    return { root, pages: made(n) };
}
const made = (n: number) =>
    Array.from({ length: n }, (_, i) => ({ index: i }) as unknown as SVGSVGElement);
const indices = (all: readonly SVGSVGElement[], near: ReadonlySet<SVGSVGElement>) =>
    [...near].map((page) => all.indexOf(page));

test('the pages drawn over are those the view shows and one on each side', () => {
    const { root, pages } = frame(103);
    let moved = 0;
    const near = new NearPages(() => moved++);
    // Before the browser has told: the first page, and the one after it.
    assert.deepEqual(indices(pages, near.of(root, pages)), [0, 1]);
    const watch = Watch.made.at(-1)!;
    assert.equal(watch.watched.size, 103, 'every page watched');
    watch.see([pages[0]!]);
    assert.equal(moved, 0, 'the first page shown: those drawn over already');
    watch.see([pages[50]!, pages[51]!], [pages[0]!]);
    assert.equal(moved, 1, 'scrolled: told once');
    assert(near.changed());
    assert.deepEqual(indices(pages, near.of(root, pages)), [49, 50, 51, 52]);
    assert(!near.changed(), 'drawn over');
    watch.see([pages[102]!], [pages[50]!, pages[51]!]);
    assert.deepEqual(indices(pages, near.of(root, pages)), [101, 102], 'the last: one before it');
});

test('pages that replace those shown are drawn over in their place until the browser sees them', () => {
    const { root, pages } = frame(10);
    let moved = 0;
    const near = new NearPages(() => moved++);
    near.of(root, pages);
    const watch = Watch.made.at(-1)!;
    watch.see([pages[4]!, pages[5]!]);
    near.of(root, pages);
    // A publication replaced every page, and one fewer: the old ones are no longer watched.
    const again = made(9);
    assert.deepEqual(indices(again, near.of(root, again)), [3, 4, 5, 6]);
    assert(
        pages.every((page) => !watch.watched.has(page)),
        'the pages gone, unwatched',
    );
    assert.equal(watch.watched.size, 9);
    moved = 0;
    watch.see([again[4]!, again[5]!], [pages[4]!, pages[5]!]);
    assert.equal(moved, 0, 'seen where they were: nothing to draw again');
    // A shorter document: the pages past its end are none of those drawn over.
    const short = made(3);
    assert.deepEqual(indices(short, near.of(root, short)), [1, 2]);
});

test('pages drawn anew beside one that stands are drawn over with it until the browser sees them', () => {
    const { root, pages } = frame(9);
    let moved = 0;
    const near = new NearPages(() => moved++);
    near.of(root, pages);
    const watch = Watch.made.at(-1)!;
    watch.see([pages[2]!, pages[3]!, pages[4]!]);
    assert.deepEqual(indices(pages, near.of(root, pages)), [1, 2, 3, 4, 5]);
    // The pending pages completed: the exact ones stand, the rest are drawn anew where they stood.
    const completed = [...pages.slice(0, 3), ...made(6)];
    assert.deepEqual(indices(completed, near.of(root, completed)), [1, 2, 3, 4, 5]);
    moved = 0;
    watch.see([completed[3]!, completed[4]!], completed.slice(5));
    assert.equal(moved, 0, 'seen where they were: nothing to draw again');
    // An edit draws one anew and the view leaves it before the browser has seen it: shown no more.
    const edited = [...completed.slice(0, 4), ...made(1), ...completed.slice(5)];
    assert.deepEqual(indices(edited, near.of(root, edited)), [1, 2, 3, 4, 5]);
    watch.see([], [edited[4]!]);
    assert.equal(moved, 1);
    assert.deepEqual(indices(edited, near.of(root, edited)), [1, 2, 3, 4]);
});

test('a drawing held off by a gesture is told again once the pointer is let go', async () => {
    const { root, pages } = frame(20);
    let moved = 0;
    const near = new NearPages(() => moved++);
    near.of(root, pages);
    Watch.made.at(-1)!.see([pages[10]!]);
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

test('a page frame whose window cannot tell has every page drawn over', () => {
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
