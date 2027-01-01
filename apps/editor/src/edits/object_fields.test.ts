import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import { frameChange, paintChoices, paintValue } from './object_fields';

const frame = {
    generated: false,
    id: 'lead',
    node: 3,
    columns: 2,
    columnBalance: true,
};
const graph = {
    nodes: [],
    frames: [frame, { ...frame, id: '', generated: true, node: 7 }],
    values: [
        { id: 'harbour', spelled: '(r: 10, g: 20, b: 30)' },
        { id: 'margin', spelled: '12pt' },
    ],
} as unknown as PublishingState;
const set = (field: string, value: string, more = {}) =>
    frameChange(graph, { key: 'lead', field, value, ...more } as never);

test("a frame's length is exact inches in the unit typed; x and y may be negative", () => {
    assert.deepEqual(set('width', '3in'), {
        kind: 'frame-geometry',
        frame: 'lead',
        values: { width: { numerator: '3', denominator: '1' } },
        unit: 'in',
    });
    assert.deepEqual(set('x', '-36pt'), {
        kind: 'frame-geometry',
        frame: 'lead',
        values: { x: { numerator: '1', denominator: '2', negative: true } },
        unit: 'pt',
    });
    assert.deepEqual(set('y', '0'), {
        kind: 'frame-geometry',
        frame: 'lead',
        values: { y: { numerator: '0', denominator: '1' } },
    });
    assert.equal(typeof set('width', '-1in'), 'string');
    assert.equal(typeof set('height', '3'), 'string');
});

test("an inset is every edge's length, or one edge's", () => {
    const two = { numerator: '2', denominator: '1' };
    const edges = ['inset-top', 'inset-right', 'inset-bottom', 'inset-left'];
    assert.deepEqual(set('inset', '2in'), {
        kind: 'frame-geometry',
        frame: 'lead',
        values: Object.fromEntries(edges.map((edge) => [edge, two])),
        unit: 'in',
    });
    assert.deepEqual(set('inset-left', '2in'), {
        kind: 'frame-geometry',
        frame: 'lead',
        values: { 'inset-left': two },
        unit: 'in',
    });
    assert.equal(typeof set('inset-top', '-1in'), 'string');
});

test('columns and balance are written together, the other from the frame', () => {
    assert.deepEqual(set('columns', '3'), {
        kind: 'frame-properties',
        frame: 'lead',
        columns: 3,
        columnBalance: true,
    });
    assert.deepEqual(set('column-balance', 'false'), {
        kind: 'frame-properties',
        frame: 'lead',
        columns: 2,
        columnBalance: false,
    });
    for (const columns of ['0', '1.5', '', '4294967295'])
        assert.equal(typeof set('columns', columns), 'string');
});

test('a box option in points takes a bare number, points or another length', () => {
    const box = (field: string, value: string, more = {}) => ({
        kind: 'box-edit',
        box: 'lead',
        field,
        value,
        ...more,
    });
    assert.deepEqual(set('fill', ''), box('fill', ''));
    assert.deepEqual(set('fill', 'none'), box('fill', 'none'));
    assert.deepEqual(set('stroke-width', ''), box('stroke-width', ''));
    assert.deepEqual(set('corner', '0'), box('corner', '0'));
    assert.equal(typeof set('stroke-width', '-'), 'string');
    assert.deepEqual(set('stroke-width', '2'), box('stroke-width', '2'));
    assert.deepEqual(set('stroke-width', '1.5pt'), box('stroke-width', '1.5'));
    assert.deepEqual(
        set('corner', '1in', { corner: 'top-left' }),
        box('corner', '72', { corner: 'top-left' }),
    );
    assert.deepEqual(
        set('edge-width', '3', { edge: 'left' }),
        box('edge-width', '3', { edge: 'left' }),
    );
    assert.deepEqual(set('first-baseline', '14'), box('first-baseline', '14'));
    assert.deepEqual(set('first-baseline', 'cap-height'), box('first-baseline', 'cap-height'));
    assert.deepEqual(set('fill', 'harbour'), box('fill', 'harbour'));
    assert.equal(typeof set('stroke-width', 'thick'), 'string');
    assert.equal(typeof set('fill', ' '), 'string');
});

test('a generated frame, or none, is not edited here', () => {
    assert.equal(typeof frameChange(graph, { key: '', field: 'x', value: '1in' }), 'string');
    assert.equal(typeof frameChange(graph, { key: 'gone', field: 'x', value: '1in' }), 'string');
});

test("a paint's choices are none, the built-in colours and the document's colours", () => {
    assert.deepEqual(
        paintChoices(graph).map((c) => c.value),
        ['none', 'black', 'white', 'paper', 'registration', 'harbour'],
    );
    assert.equal(paintValue(graph, undefined), 'none');
    assert.equal(paintValue(graph, { kind: 'written' }), '');
    assert.equal(paintValue(graph, { kind: 'named', value: 0 }), 'harbour');
    assert.equal(paintValue(graph, { kind: 'named', name: 'black' }), 'black');
});
