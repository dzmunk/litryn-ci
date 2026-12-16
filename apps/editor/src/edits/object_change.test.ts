import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingChange, PublishingState } from '../protocol';
import { followObject, transformTarget } from './object_change';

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
