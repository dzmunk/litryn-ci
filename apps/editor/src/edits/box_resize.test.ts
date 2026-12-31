import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import type { CanvasObject } from './object_change';
import { grid, inchesOf } from './geometry';
import { resizeBox, sizedBox, type BoxDrag } from './box_resize';

const lengths = (...steps: number[]) => steps.map((n) => inchesOf(grid(n)));
const original = lengths(64, 128, 256, 128);
const drag: BoxDrag = {
    grip: { across: 1, down: 1 },
    dx: 32,
    dy: -16,
    centred: false,
    proportional: false,
};

test('a corner keeps its opposite point, or its center with Alt, even across that point', () => {
    assert.deepEqual(sizedBox(original, drag).result, lengths(96, 112, 224, 144));
    assert.deepEqual(
        sizedBox(original, { ...drag, centred: true }).result,
        lengths(96, 112, 192, 160),
    );
    assert.deepEqual(sizedBox(original, { ...drag, dx: 288 }).result, lengths(320, 112, 32, 144));
    assert.deepEqual(
        sizedBox(original, { ...drag, proportional: true }).result,
        lengths(32, 112, 288, 144),
    );
    assert.throws(() => sizedBox(original, { ...drag, dx: 256 }));
    assert.throws(() => sizedBox(original, { ...drag, dy: NaN }));
    assert.deepEqual(original, lengths(64, 128, 256, 128));
});
const graph = {
    pages: [{ id: 'p' }],
    bindings: ['x', 'y', 'width', 'height'].map((field) => ({ owner: 'box', field })),
} as unknown as PublishingState;
const box = { id: 'box', page: 0, lengths: original };
const left: BoxDrag = { ...drag, grip: { across: 1, down: 0 } };
test('a frame edge asks for just the relationships it would replace', () => {
    const frame = { ...box, story: 0 } as unknown as CanvasObject;
    const change = resizeBox(graph, frame, left);
    assert.deepEqual(change?.intention, {
        kind: 'frame-geometry',
        frame: 'box',
        values: { x: inchesOf(grid(96)), width: inchesOf(grid(224)) },
    });
    assert.deepEqual(
        change?.bound.map((b) => b.field),
        ['x', 'width'],
    );
    assert.equal(resizeBox(graph, frame, { ...left, dx: 0 }), null);
    assert.throws(() => resizeBox(graph, { ...frame, grow: 'down' } as CanvasObject, left));
});
test('a picture preserves its one written size and centers the unheld axis exactly', () => {
    const image = {
        ...box,
        placed: original,
        digest: 'a'.repeat(64),
        parent: null,
        lengths: [original[0], original[1], null, original[3]],
    } as unknown as CanvasObject;
    const change = resizeBox(graph, image, left);
    assert.deepEqual(change?.intention, {
        kind: 'image-edit',
        operation: 'update',
        pageId: 'p',
        imageId: 'box',
        digest: 'a'.repeat(64),
        lengths: [...lengths(96, 136), null, inchesOf(grid(112))],
    });
    assert.deepEqual(
        change?.bound.map((b) => b.field),
        ['x', 'y', 'height'],
    );
});
