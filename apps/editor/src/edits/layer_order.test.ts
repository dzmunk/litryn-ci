import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import { rowsOf, stepTarget } from './layer_order';

// A page's box, the line from it with its label, and a second page's box.
const graph = {
    owners: [
        { first: 0, end: 3 },
        { first: 3, end: 4 },
    ],
    nodes: [
        { id: 'read', owner: 0, parent: null, end: 1 },
        { id: '', owner: 0, parent: null, end: 3 },
        { id: '', owner: 0, parent: 1, end: 3, label: true },
        { id: 'far', owner: 1, parent: null, end: 4 },
    ],
    layers: [
        { page: 0, node: 0 },
        { page: 0, node: 1 },
        { page: 0, node: 2 },
        { page: 0, node: null },
        { page: 1, node: 3 },
    ],
} as unknown as PublishingState;

test('a page’s rows leave out the label of a line, which goes where its line goes', () => {
    assert.deepEqual(
        rowsOf(graph, 0).map((row) => row.node),
        [0, 1, null],
    );
    assert.deepEqual(stepTarget(graph, 0, true), { target: '', before: '' });
    assert.deepEqual(stepTarget(graph, 1, false), { target: '', before: 'read' });
});
