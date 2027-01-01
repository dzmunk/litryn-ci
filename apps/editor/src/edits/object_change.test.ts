import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingChange, PublishingState } from '../protocol';
import { STEPS } from './geometry';
import { followObject, frameDisplacement, objectChange, transformTarget } from './object_change';
import { staysOnPage } from './page_carry';

const leaf = { kind: 'graphic', owner: 0, parent: null, end: 1, reveal: { start: 10, length: 24 } };
const group = { kind: 'group', owner: 0, parent: null, end: 2 };
const wrapped = { ...leaf, parent: 0, end: 2, reveal: { start: 50, length: 24 } };
const graph = (...nodes: unknown[]) =>
    ({ outcome: 0, owners: [{ kind: 'page' }], nodes }) as PublishingState;
const live = { document: '2', revision: '9007199254740993' };
const nextKey = '2:9007199254740994';
const turn: PublishingChange = {
    kind: 'page-tree',
    action: 'transform',
    ids: ['#0'],
    field: 'rotation',
    value: { negative: false, numerator: '90', denominator: '1' },
};

test('a masked object follows its new group as a turned one does, and one unmasked none', () => {
    const mask: PublishingChange = { kind: 'page-tree', action: 'mask', ids: ['#0'], name: 'fade' };
    const follow = followObject(graph(leaf), mask, live);
    assert.deepEqual(follow?.(graph(group, wrapped), nextKey), { from: '#0', to: '#1' });
    assert.equal(followObject(graph(group, wrapped), { ...mask, ids: ['#1'] }, live), null);
    const off: PublishingChange = { kind: 'page-tree', action: 'mask', ids: ['#0'], value: null };
    assert.equal(followObject(graph(leaf), off, live), null);
});

test('the child follows a single new wrapper only on the next reading of this source', () => {
    const follow = followObject(graph(leaf), turn, live);
    if (!follow) throw Error('A single leaf should follow its new group');
    assert.deepEqual(follow(graph(group, wrapped), nextKey), { from: '#0', to: '#1' });
    for (const key of ['2:9007199254740993', '2:9007199254740995', '3:9007199254740994'])
        assert.equal(follow(graph(group, wrapped), key), null);
    for (const wrong of [
        graph(leaf),
        graph(group, wrapped, leaf),
        graph(leaf, wrapped),
        graph({ ...group, parent: 1 }, wrapped),
        graph({ ...group, end: 3 }, wrapped),
        graph(group, { ...wrapped, kind: 'image' }),
        graph(group, { ...wrapped, owner: 1 }),
        graph(group, { ...wrapped, parent: null }),
        graph(group, { ...wrapped, reveal: { start: 50, length: 25 } }),
    ])
        assert.equal(follow(wrong, nextKey), null);
});

test('clearing, editing a sole parent, or selecting an arranged child never predicts a new ordinal', () => {
    assert.equal(followObject(graph(leaf), { ...turn, value: null }, live), null);
    assert.equal(followObject(graph(group, wrapped), { ...turn, ids: ['#1'] }, live), null);
    assert.equal(
        transformTarget(graph({ ...group, values: { arrange: 'row' } }, wrapped), 1),
        null,
    );
    assert.equal(transformTarget(graph({ ...group, end: 3 }, wrapped, leaf), 1)?.group, null);
});

// Two pages written in source and one a paginate's text makes; a rectangle on the first, at x 1in
// and y 2in, held by the first page's body.
const inch = (n: number) => ({ negative: n < 0, numerator: String(Math.abs(n)), denominator: '1' });
const pages = [
    { id: '@page1', flow: null },
    { id: 'back', flow: null },
    { id: '@page2', flow: 0 },
];
const square = {
    id: '',
    page: 0,
    shape: 'rectangle',
    node: 0,
    lengths: [inch(1), inch(2), inch(1), inch(1)],
    rgb: [0, 0, 0],
};
const owners = [
    { kind: 'page', first: 0, end: 1 },
    { kind: 'page', first: 1, end: 1 },
];
const before = {
    outcome: 0,
    pages,
    owners,
    nodes: [{ kind: 'graphic', owner: 0, parent: null, end: 1, id: '', world: [] }],
    frames: [],
    graphics: [square],
    images: [],
} as unknown as PublishingState;

test('a shape carried onto another page written in source is updated with that page', () => {
    const change = objectChange(before.graphics[0]!, before, STEPS, -STEPS, false, 1);
    assert.equal(change.kind, 'graphic-edit');
    if (change.kind !== 'graphic-edit') return;
    assert.deepEqual(
        [change.pageId, change.lengths[0], change.lengths[1]],
        ['back', inch(2), inch(1)],
    );
    assert.equal(staysOnPage(before, before.graphics[0]!, 1), null);
});

test('a frame, an outline, what a group places and a page of a paginate stay on their page', () => {
    const why = (graph: PublishingState, object: unknown, page: number) =>
        staysOnPage(graph, object as PublishingState['graphics'][number], page)?.message;
    assert.match(why(before, { ...square, story: 's' }, 1)!, /text frame/);
    assert.match(why(before, { ...square, shape: 'shape' }, 1)!, /drawn outline/);
    const turned = {
        ...before,
        nodes: [{ ...before.nodes[0], world: ['0', '4294967296', '-4294967296', '0', '0', '0'] }],
    } as unknown as PublishingState;
    assert.match(why(turned, square, 1)!, /group places it/);
    assert.match(why(before, square, 2)!, /Page 3 belongs to a text flow/);
    assert.throws(() => objectChange(before.graphics[0]!, before, 0, 0, false, 2), /Page 3/);
});

test('a shape carried onto another page stays chosen as the last that page holds', () => {
    const change = objectChange(before.graphics[0]!, before, STEPS, -STEPS, false, 1);
    const follow = followObject(before, change, live);
    if (!follow) throw Error('A carried shape should be followed');
    // Written at its unit's nearest step, less than a hundredth of an inch from the place sent.
    const across = { numerator: '1441', denominator: '720', negative: false };
    const moved = { ...square, page: 1, node: 1, lengths: [across, inch(1), inch(1), inch(1)] };
    const frame = { kind: 'frame', owner: 0, parent: null, end: 1, id: 'f' };
    const after = (row: unknown, nodes = [frame, { ...before.nodes[0], owner: 1, end: 2 }]) =>
        ({
            ...before,
            owners: [
                { kind: 'page', first: 0, end: 1 },
                { kind: 'page', first: 1, end: 2 },
            ],
            nodes,
            graphics: [row],
        }) as unknown as PublishingState;
    assert.deepEqual(follow(after(moved), nextKey), { from: '#0', to: '#1' });
    for (const [graph, key] of [
        [after(moved), '2:9007199254740995'],
        [after({ ...moved, lengths: [inch(3), inch(1)] }), nextKey],
        [after({ ...moved, page: 0 }), nextKey],
        [after(moved, [frame, { ...before.nodes[0], owner: 1, end: 3 }]), nextKey],
    ] as const)
        assert.equal(follow(graph, key), null);
});

test('a resize sets the sizes that are the frame’s own, and says where to set the others', () => {
    const inch = (n: number) => ({ numerator: String(n), denominator: '1' });
    const frame = (fits: { grow?: string; wide?: boolean }) =>
        ({ grow: null, wide: false, ...fits, lengths: [1, 1, 3, 2].map(inch) }) as never;
    const resized = (fits: { grow?: string; wide?: boolean }) =>
        frameDisplacement(frame(fits), STEPS, STEPS, true);
    assert.deepEqual(resized({}), { width: inch(4), height: inch(3) });
    assert.deepEqual(resized({ grow: 'down' }), { width: inch(4) });
    assert.deepEqual(resized({ wide: true }), { height: inch(3) });
    assert.throws(() => resized({ grow: 'up', wide: true }), /Automatic size/);
});
