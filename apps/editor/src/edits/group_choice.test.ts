import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import {
    enteredGroups,
    goneInto,
    groupNamed,
    groupsHolding,
    nodeNamed,
    pressChooses,
    pressable,
} from './group_choice';

// A page holding a group (0) of a rectangle (1), a group `inner` (2) of an ellipse (3), and a
// group (4) holding a picture alone (5); a line (6) standing alone; a group (7) holding a picture
// alone (8) at the top of the page; and a rectangle (9) a paginate's text holds.
const graph = {
    outcome: 0,
    owners: [{ kind: 'page' }, { kind: 'flow' }],
    nodes: [
        { kind: 'group', id: '', owner: 0, parent: null, end: 6 },
        { kind: 'graphic', id: '', owner: 0, parent: 0, end: 2 },
        { kind: 'group', id: 'inner', owner: 0, parent: 0, end: 4 },
        { kind: 'graphic', id: '', owner: 0, parent: 2, end: 4 },
        { kind: 'group', id: '', owner: 0, parent: 0, end: 6 },
        { kind: 'image', id: '', owner: 0, parent: 4, end: 6 },
        { kind: 'graphic', id: 'rule', owner: 0, parent: null, end: 7 },
        { kind: 'group', id: '', owner: 0, parent: null, end: 9 },
        { kind: 'image', id: '', owner: 0, parent: 7, end: 9 },
        { kind: 'graphic', id: '', owner: 1, parent: null, end: 10 },
    ],
    layers: [0, 2, 4, 7].map((node) => ({ page: 0, node })),
} as unknown as PublishingState;

test('a group holds what it holds, a picture its own group apart', () => {
    assert.deepEqual(groupsHolding(graph, 3), [2, 0]);
    assert.deepEqual(groupsHolding(graph, 1), [0]);
    assert.deepEqual(groupsHolding(graph, 5), [0], 'the group around a picture alone is its own');
    assert.deepEqual(groupsHolding(graph, 8), []);
    assert.deepEqual(groupsHolding(graph, 6), []);
    assert.deepEqual(groupsHolding(graph, 9), [], 'an object in text is chosen as it is');
    assert.deepEqual(groupsHolding(graph, 2), [0]);
    assert.deepEqual(
        ['#3', 'inner', 'rule', '#10', '', 'gone', '#x'].map((key) => nodeNamed(graph, key)),
        [3, 2, 6, -1, -1, -1, -1],
    );
});

test("a group named by its key is one a press chooses, never a picture's own", () => {
    assert.deepEqual(groupNamed(graph, '#0'), { kind: 'group', id: '', node: 0, page: 0 });
    assert.deepEqual(groupNamed(graph, 'inner'), { kind: 'group', id: 'inner', node: 2, page: 0 });
    for (const key of ['#4', '#7', 'rule', '#9', 'gone'])
        assert.equal(groupNamed(graph, key), undefined, key);
});

test('a press chooses the outermost group holding the object, or the object standing alone', () => {
    for (const node of [1, 2, 3, 5]) assert.equal(pressChooses(graph, node, []), 0);
    assert.equal(pressChooses(graph, 6, []), 6);
    assert.equal(pressChooses(graph, 8, []), 8, 'a picture in its own group is the picture');
    assert.equal(pressChooses(graph, 9, []), 9);
    assert.deepEqual(
        [0, 1, 2, 3, 6, 8].filter((node) => pressable(graph, node, [])),
        [0, 6, 8],
    );
});

test('a double click goes into a group: its objects are chosen, a group within it whole', () => {
    assert.equal(goneInto(graph, 0, 3), 2);
    assert.equal(goneInto(graph, 0, 1), 1);
    assert.equal(goneInto(graph, 0, 5), 5);
    assert.equal(goneInto(graph, 2, 3), 3);
    // Inside `inner` the groups holding it are gone into too: its siblings are chosen as they are.
    const inside = enteredGroups(graph, ['#3']);
    assert.deepEqual(inside, [2, 0]);
    assert.deepEqual(
        [0, 1, 2, 3, 5, 6].filter((node) => pressable(graph, node, inside)),
        [1, 3, 5, 6],
    );
    // A choice of `inner` itself stands inside the group holding it, not inside `inner`.
    assert.deepEqual(enteredGroups(graph, ['inner']), [0]);
    assert.deepEqual(
        [0, 1, 2, 3].filter((node) => pressable(graph, node, [0])),
        [1, 2],
    );
});

test('objects chosen together stand inside the groups holding them all', () => {
    assert.deepEqual(enteredGroups(graph, ['#1', '#3']), [0]);
    assert.deepEqual(enteredGroups(graph, ['#3', 'rule']), []);
    assert.deepEqual(enteredGroups(graph, ['#3', 'gone']), []);
    assert.deepEqual(enteredGroups(graph, []), []);
    assert.equal(pressChooses(graph, 3, [0]), 2, 'outside `inner`, a press chooses it whole');
});
