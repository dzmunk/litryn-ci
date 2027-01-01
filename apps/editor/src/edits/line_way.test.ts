import { test } from 'node:test';
import assert from 'node:assert/strict';
import { lineChange, readEnd, tieable } from './line_way';
import { drawnGraphic, tiedTo } from './drawn_line';

const inch = (numerator: string, denominator = '1', negative = false) => ({
    numerator,
    denominator,
    negative,
});
const node = (kind: string, end: number, more: object = {}) => ({
    id: '',
    kind,
    owner: 0,
    end,
    reveal: { start: 0, length: 0 },
    ...more,
});
// A page of a named box, two boxes without a name, a frame, a group round the line, its label, and
// a box of another page.
const nodes = [
    node('graphic', 1, { id: 'check' }),
    node('graphic', 2),
    node('graphic', 3),
    node('frame', 4, { id: 'done' }),
    node('group', 8),
    node('graphic', 6),
    node('frame', 7, { label: true }),
    node('graphic', 8),
    node('graphic', 9, { owner: 1 }),
    node('instance', 10, { use: false }),
];
const shape = (at: number, name = 'rectangle') => ({ id: '', node: at, shape: name, outline: '' });
const line = {
    ...shape(5, 'line'),
    lengths: [inch('1'), inch('2'), inch('1', '2'), inch('3', '1', true)],
};
const graph = {
    nodes,
    graphics: [shape(0), shape(1), shape(2), line, shape(7, 'line'), shape(8)],
} as never;
const change = (field: string, value: string) => lineChange(line as never, field as never, value);
const set = (field: string, value: string | null) => ({
    kind: 'page-tree',
    action: 'set',
    ids: ['#5'],
    field,
    value,
});
const tie = (ends: object) => ({ kind: 'page-tree', action: 'tie', ids: ['#5'], ...ends });

test('a line may be tied to what stands on its page, but no line, label or group round it', () => {
    assert.deepEqual(tieable(graph, line as never), [
        { value: 'check', label: 'check' },
        { value: '#1', label: 'Rectangle' },
        { value: '#2', label: 'Rectangle 2' },
        { value: 'done', label: 'done' },
    ]);
});

test('an end is read as its object and the point of it', () => {
    assert.deepEqual(readEnd('check.top-left'), { object: 'check', point: 'top-left' });
    assert.deepEqual(readEnd('check'), { object: 'check', point: '' });
    assert.deepEqual(readEnd('#4.left'), { object: '#4', point: 'left' });
    assert.deepEqual(readEnd(''), { object: '', point: '' });
});

test('an end is tied to its object, or put at the place where it is drawn', () => {
    assert.deepEqual(change('from', 'check.left'), tie({ from: 'check.left' }));
    assert.deepEqual(change('from', ''), tie({ from: [inch('1'), inch('2')] }));
    assert.deepEqual(change('to', ''), tie({ to: [inch('3', '2'), inch('1', '1', true)] }));
});

test('an option is written as typed, and an empty one goes', () => {
    assert.deepEqual(change('route', 'elbow'), set('route', 'elbow'));
    assert.deepEqual(change('turn-at', ' 8mm '), set('turn-at', '8mm'));
    assert.deepEqual(change('label-at', '20%'), set('label-at', '20%'));
    assert.deepEqual(change('label-side', ''), set('label-side', null));
});

test('a length that is none, or too small, is refused before it is sent', () => {
    for (const [field, value] of [
        ['turn-at', '0mm'],
        ['turn-at', '-2mm'],
        ['corner', '-1pt'],
        ['label-at', '-20%'],
        ['corner', '20%'],
        ['label-at', 'far'],
    ] as const)
        assert.equal(typeof change(field, value), 'string', `${field} ${value}`);
    assert.deepEqual(change('corner', '0mm'), set('corner', '0mm'));
});

test('a shape drawn is unpainted, and a line from or to an object goes between its ends', () => {
    const q = (n: string) => ({ numerator: n, denominator: '1', negative: false });
    const place = [q('1'), q('2'), q('3'), q('4')];
    const drawn = drawnGraphic('p', 'ellipse', place) as { lengths: unknown[] };
    assert.deepEqual(drawn.lengths.at(-1), q('0'));
    const line = drawnGraphic('p', 'line', place) as { lengths: unknown[] };
    assert.deepEqual(line.lengths.at(-1), { ...q('1'), denominator: '72' });
    const tied = drawnGraphic('p', 'line', place, { from: 'check.top', to: [4096, 0] });
    assert.equal(tied.kind, 'page-tree');
    assert.deepEqual(tiedTo({ from: 'check.top', to: [4096, 0] }), ['check']);
});
