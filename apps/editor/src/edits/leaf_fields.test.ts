import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import { leafChange, leafRefusal } from './leaf_fields';

const inch = (n: string, negative = false) => ({ numerator: n, denominator: '1', negative });
const box = {
    id: '',
    node: 4,
    page: 0,
    shape: 'rectangle',
    outline: '',
    lengths: [inch('1'), inch('2'), inch('3'), inch('1')],
    rgb: [10, 20, 30],
    fill: { kind: 'written' },
    fillWritten: true,
};
// As a shape is drawn: no fill, its `rgb` zero.
const outline = { ...box, node: 9, rgb: [0, 0, 0], fill: { kind: 'none' }, fillWritten: false };
const line = {
    ...box,
    id: 'rule',
    node: 5,
    shape: 'line',
    lengths: [inch('1'), inch('1'), inch('2'), inch('0')],
};
const path = { ...box, id: 'wave', node: 6, shape: 'path' };
const picture = {
    id: '',
    node: 8,
    page: 1,
    digest: 'a'.repeat(64),
    lengths: [inch('1'), inch('1'), inch('2'), null],
    parent: 7,
};
const graph = {
    pages: [{ id: 'first' }, { id: 'second' }],
    graphics: [box, line, path, outline],
    images: [picture],
    nodes: Object.assign([], { 7: { values: { fit: 'cover', contentAlign: 'top' } } }),
} as unknown as PublishingState;
const set = (key: string, field: string, value: string, more = {}) =>
    leafChange(graph, { key, field, value, ...more } as never);

test("a shape's place or size rewrites its call with that one length", () => {
    assert.deepEqual(set('#4', 'x', '72pt'), {
        kind: 'graphic-edit',
        operation: 'update',
        graphicId: '#4',
        pageId: 'first',
        shape: 'rectangle',
        lengths: [inch('1'), inch('2'), inch('3'), inch('1')],
        rgb: [10, 20, 30],
    });
    const wide = set('#4', 'width', '4in') as { lengths: unknown[] };
    assert.deepEqual(wide.lengths, [inch('1'), inch('2'), inch('4'), inch('1')]);
    // A box's size is more than zero; only a line's ends lie either side of its start.
    assert.match(set('#4', 'width', '-1in') as string, /line/);
    assert.match(set('#4', 'height', '0') as string, /more than 0/);
    const back = set('rule', 'width', '-1in') as { lengths: unknown[] };
    assert.deepEqual(back.lengths[2], inch('1', true));
    assert.match(set('rule', 'width', '0') as string, /ends/);
    // A path's size is its segments'.
    assert.equal(typeof set('wave', 'x', '1in'), 'string');
});

test("a shape's colour is a swatch by name or a colour as #rrggbb", () => {
    assert.deepEqual(set('#4', 'fill', 'sand'), {
        kind: 'graphic-paint',
        graphic: '#4',
        color: 'sand',
    });
    // None is the engine's to take out or to write over a style's fill.
    assert.deepEqual(set('#4', 'fill', 'none'), {
        kind: 'graphic-paint',
        graphic: '#4',
        color: 'none',
    });
    assert.deepEqual((set('#4', 'fill', '#FF8000') as { rgb: number[] }).rgb, [255, 128, 0]);
    assert.equal(typeof set('#4', 'fill', 'not a name'), 'string');
    // Black is a change to a shape with no fill, whose `rgb` is black already.
    assert.deepEqual(set('#9', 'fill', '#000000'), {
        kind: 'graphic-paint',
        graphic: '#9',
        color: 'black',
    });
    assert.deepEqual((set('#4', 'fill', '#000000') as { rgb: number[] }).rgb, [0, 0, 0]);
});

test("a shape's stroke parts, print colour and wrap are one option each", () => {
    assert.deepEqual(set('#4', 'stroke', 'script'), {
        kind: 'box-edit',
        box: '#4',
        field: 'stroke',
        value: 'script',
    });
    assert.equal(typeof set('#4', 'stroke', ' '), 'string');
    // Its stroke's width is not its own width.
    assert.deepEqual(set('#4', 'stroke-width', '2pt'), {
        kind: 'graphic-line',
        graphic: '#4',
        part: 'width',
        value: '2',
    });
    assert.deepEqual(set('rule', 'dash', 'dotted'), {
        kind: 'graphic-line',
        graphic: 'rule',
        part: 'dash',
        value: 'dotted',
    });
    assert.deepEqual(set('#4', 'cmyk', '80 10.50 0 20'), {
        kind: 'graphic-line',
        graphic: '#4',
        part: 'cmyk',
        value: '80 10.5 0 20',
    });
    for (const shares of ['80 10 0', '101 0 0 0', '1.234 0 0 0'])
        assert.match(set('#4', 'cmyk', shares) as string, /percentage/);
    assert.deepEqual(set('#4', 'wrap-gap', '4.50pt'), {
        kind: 'graphic-line',
        graphic: '#4',
        part: 'wrap-gap',
        value: '4.5',
    });
    assert.match(set('#4', 'wrap-gap', 'wide') as string, /points/);
    assert.deepEqual(set('#4', 'corner', '6pt', { corner: 'top-left' }), {
        kind: 'box-edit',
        box: '#4',
        field: 'corner',
        value: '6',
        corner: 'top-left',
    });
    // The session's refusal of an option reads as its rule.
    assert.match(leafRefusal(graph, { key: '#4', field: 'cmyk', value: '' }) ?? '', /artwork/);
    assert.equal(leafRefusal(graph, { key: '#4', field: 'x', value: '' }), undefined);
});

test("a picture's size written clears the other, which follows its aspect", () => {
    assert.deepEqual(set('#8', 'height', '3in'), {
        kind: 'image-edit',
        operation: 'update',
        imageId: '#8',
        pageId: 'second',
        digest: 'a'.repeat(64),
        lengths: [inch('1'), inch('1'), null, inch('3')],
    });
    // Empty: its natural size.
    assert.deepEqual((set('#8', 'width', '') as { lengths: unknown[] }).lengths, [
        inch('1'),
        inch('1'),
        null,
        null,
    ]);
    assert.equal(typeof set('#8', 'width', '-2in'), 'string');
});

test("a picture's fit is its group's, kept aligned; Fit once and Replace", () => {
    assert.deepEqual(set('#8', 'fit', 'contain'), {
        kind: 'image-edit',
        imageId: '#8',
        operation: 'fit',
        fit: 'contain',
        contentAlign: 'top',
    });
    assert.deepEqual(set('#8', 'fit', 'none'), {
        kind: 'image-edit',
        imageId: '#8',
        operation: 'fit',
        fit: 'none',
    });
    assert.deepEqual(set('#8', 'content-align', 'bottom-right'), {
        kind: 'image-edit',
        imageId: '#8',
        operation: 'fit',
        fit: 'cover',
        contentAlign: 'bottom-right',
    });
    assert.deepEqual(set('#8', 'fit-once', ''), {
        kind: 'image-edit',
        imageId: '#8',
        operation: 'fit-once',
    });
    const replaced = set('#8', 'file', 'b'.repeat(64), { png: 'AAAA' }) as Record<string, unknown>;
    assert.equal(replaced.digest, 'b'.repeat(64));
    assert.equal(replaced.png, 'AAAA');
    assert.deepEqual(replaced.lengths, [inch('1'), inch('1'), inch('2'), null]);
    assert.equal(leafChange(graph, { key: 'nothing', field: 'x', value: '1in' }), undefined);
});
