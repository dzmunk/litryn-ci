import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import {
    KEPT_ON_PAGE,
    keptOn,
    keptPoint,
    keptSteps,
    keptTravel,
    offPageKey,
    ontoPage,
    pageExtent,
} from './on_page';

// An A6 page, and a one-inch square an inch in from its top left.
const page = { width: 4.125, height: 5.75 };
const square = { x: 1, y: 1, width: 1, height: 1 };

test('a move that keeps a quarter inch on the page is taken as asked', () => {
    assert.deepEqual(keptTravel(square, page, { x: 2, y: -1.5 }), { x: 2, y: -1.5 });
    // Its far edge a quarter inch inside the left edge; its near edge a quarter inch inside the right.
    assert.deepEqual(keptTravel(square, page, { x: -1.75, y: 0 }), { x: -1.75, y: 0 });
    assert.deepEqual(keptTravel(square, page, { x: 2.875, y: 0 }), { x: 2.875, y: 0 });
});

test('a flick past an edge stops with a quarter inch of the object on the page', () => {
    assert.deepEqual(keptTravel(square, page, { x: 40, y: 100 }), {
        x: page.width - KEPT_ON_PAGE - 1,
        y: page.height - KEPT_ON_PAGE - 1,
    });
    assert.deepEqual(keptTravel(square, page, { x: -40, y: -9 }), {
        x: KEPT_ON_PAGE - 2,
        y: KEPT_ON_PAGE - 2,
    });
});

test('an object smaller than a quarter inch stays whole on the page, a line along its edge too', () => {
    const dot = { x: 1, y: 1, width: 0.125, height: 0.125 };
    assert.deepEqual(keptTravel(dot, page, { x: 9, y: -9 }), { x: page.width - 1.125, y: -1 });
    // A level line has no height: it stays between the page's top and bottom.
    const line = { x: 1, y: 2, width: 2, height: 0 };
    assert.deepEqual(keptTravel(line, page, { x: 0, y: 9 }), { x: 0, y: page.height - 2 });
    assert.deepEqual(keptTravel(line, page, { x: 0, y: -9 }), { x: 0, y: -2 });
});

test('one already farther off goes back toward the page and no farther away', () => {
    const off = { x: 40, y: 1, width: 1, height: 1 };
    assert.deepEqual(keptTravel(off, page, { x: 3, y: 0 }), { x: 0, y: 0 });
    assert.deepEqual(keptTravel(off, page, { x: -30, y: 0 }), { x: -30, y: 0 });
    assert.deepEqual(keptTravel(off, page, { x: -60, y: 0 }), { x: KEPT_ON_PAGE - 41, y: 0 });
});

test('the pointer is held where the move stops', () => {
    assert.deepEqual(keptPoint(square, page, { x: 1.5, y: 1.5 }, { x: 30, y: 2 }), {
        x: 1.5 + page.width - KEPT_ON_PAGE - 1,
        y: 2,
    });
});

test("a box's bounds on its page follow its matrix, a line's run written backward included", () => {
    assert.deepEqual(pageExtent(square, null), square);
    const shifted = { a: 1, b: 0, c: 0, d: 1, e: 1, f: 2 };
    assert.deepEqual(pageExtent(square, shifted), { x: 2, y: 3, width: 1, height: 1 });
    const back = { x: 3, y: 3, width: -2, height: -1 };
    assert.deepEqual(pageExtent(back, null), { x: 1, y: 2, width: 2, height: 1 });
    // A quarter turn about the origin: across becomes down.
    const quarter = { a: 0, b: 1, c: -1, d: 0, e: 3, f: 0 };
    assert.deepEqual(pageExtent({ x: 0, y: 0, width: 2, height: 1 }, quarter), {
        x: 2,
        y: 0,
        width: 1,
        height: 2,
    });
});

test('an arrow at the edge moves as far as it may in whole steps, then not at all', () => {
    // Its near edge a sixty-fourth short of the limit at the right: one step of eight goes.
    const edge = { ...square, x: page.width - KEPT_ON_PAGE - 1 / 64 };
    assert.deepEqual(keptSteps(edge, page, null, 8, 0), { dx: 1, dy: 0 });
    const at = { ...square, x: page.width - KEPT_ON_PAGE };
    assert.deepEqual(keptSteps(at, page, null, 1, 0), { dx: 0, dy: 0 });
    assert.deepEqual(keptSteps(at, page, null, -8, 0), { dx: -8, dy: 0 });
    assert.deepEqual(keptSteps(square, page, null, 8, -8), { dx: 8, dy: -8 });
    // Under a doubling scale a step travels two sixty-fourths on the page.
    const doubled = { a: 2, b: 0, c: 0, d: 2, e: 0, f: 0 };
    assert.deepEqual(keptSteps(edge, page, doubled, 8, 0), { dx: 0, dy: 0 });
    const twoShort = { ...square, x: page.width - KEPT_ON_PAGE - 4 / 64 };
    assert.deepEqual(keptSteps(twoShort, page, doubled, 8, 0), { dx: 2, dy: 0 });
});

// An A6 page holding a rectangle forty inches to its right, and a group an inch in whose rectangle
// stands thirty inches across inside it.
const inches = (n: number) => ({
    numerator: String(Math.abs(n) * 64),
    denominator: '64',
    negative: n < 0,
});
const IDENTITY = ['4294967296', '0', '0', '4294967296', '0', '0'];
const shifted = (x: number, y: number) => [
    ...IDENTITY.slice(0, 4),
    ...[x, y].map((v) => String(v * 4294967296)),
];
const node = (kind: string, start: number, end: number, more = {}) => ({
    id: '',
    kind,
    owner: 0,
    parent: null,
    depth: 0,
    end,
    reveal: { start, length: 10 },
    world: IDENTITY,
    effects: {},
    ...more,
});
const rectangle = (at: number, x: number, y: number) => ({
    id: '',
    page: 0,
    shape: 'rectangle',
    node: at,
    rgb: [0, 0, 0],
    lengths: [inches(x), inches(y), inches(1), inches(1)],
});
const lost = {
    outcome: 0,
    owners: [{ kind: 'page' }, { kind: 'artwork' }],
    pages: [{ id: 'p', width: inches(4.125), height: inches(5.75) }],
    frames: [],
    images: [],
    graphics: [rectangle(0, 40, 1), rectangle(2, 30, 0), rectangle(3, -3, 1)],
    nodes: [
        node('graphic', 10, 1),
        node('group', 30, 3, { values: {} }),
        node('graphic', 40, 3, { parent: 1, depth: 1, world: shifted(1, 2) }),
        node('graphic', 60, 4, { owner: 1 }),
    ],
} as unknown as PublishingState;

test("Problems' object is the page's own top-level one whose call holds the problem", () => {
    assert.equal(offPageKey(lost, 10), '#0');
    assert.equal(offPageKey(lost, 18), '#0');
    assert.equal(offPageKey(lost, 30), '#1');
    // Between two calls, in one a group holds, and in an artwork's, none is.
    assert.equal(offPageKey(lost, 25), null);
    assert.equal(offPageKey(lost, 45), null);
    assert.equal(offPageKey(lost, 60), null);
});

test('Bring onto Page moves an object the least way that puts it whole on its page', () => {
    const change = ontoPage(lost, '#0');
    assert.equal(change.kind, 'graphic-edit');
    if (change.kind !== 'graphic-edit') return;
    // Its right edge to the page's: x 3.125in, y as it was.
    assert.deepEqual(change.lengths.slice(0, 2), [
        { numerator: '25', denominator: '8', negative: false },
        { numerator: '1', denominator: '1', negative: false },
    ]);
    // On an A6 page, 105mm (2100/508in) wide, a whole sixty-fourth farther, so none of it stays
    // past the edge: its right edge at 4.125in.
    const width = { numerator: '2100', denominator: '508' };
    const a6 = { ...lost, pages: [{ id: 'p', width, height: inches(5.75) }] };
    const moved = ontoPage(a6 as unknown as PublishingState, '#0');
    if (moved.kind !== 'graphic-edit') throw Error(moved.kind);
    assert.deepEqual(moved.lengths[0], { numerator: '25', denominator: '8', negative: false });
    // A group moves by its own place: its rectangle's right edge to the page's.
    assert.deepEqual(ontoPage(lost, '#1'), {
        kind: 'page-tree',
        action: 'translate',
        ids: ['#1'],
        dx: { numerator: '223', denominator: '8', negative: true },
        dy: { numerator: '0', denominator: '1', negative: false },
    });
});

test('one already on its page, or with nothing that has a box, is said and left', () => {
    const near = { ...lost, graphics: [rectangle(0, 1, 1)] } as unknown as PublishingState;
    assert.throws(() => ontoPage(near, '#0'), /stands on its page already/);
    assert.throws(() => ontoPage(lost, '#9'), /not known here/);
});

test('an object carried onto another page lands where asked, a quarter inch of it kept there', () => {
    assert.deepEqual(keptOn(square, page, { x: 2, y: 3 }), { x: 2, y: 3 });
    assert.deepEqual(keptOn(square, page, { x: -9, y: 40 }), {
        x: KEPT_ON_PAGE - 1,
        y: page.height - KEPT_ON_PAGE,
    });
    // Smaller than a quarter inch, it stays whole on the page.
    const dot = { x: 1, y: 1, width: 0.125, height: 0.125 };
    assert.deepEqual(keptOn(dot, page, { x: 9, y: -9 }), { x: page.width - 0.125, y: 0 });
});
