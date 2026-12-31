import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mappedOutline, resizedPoints, through, type OutlineShape } from './outline_points';

const box = { x: 1, y: 2, width: 4, height: 2 };
const resized = (shape: OutlineShape, d: string, next = { x: 0, y: 2, width: 8, height: 3 }) =>
    mappedOutline(d, resizedPoints(shape, [d], box, next));

// A 4 by 2 box with quarter-inch corners at its top left and bottom right, as native writes one.
const rounded =
    'M 1.25 2 L 5 2 L 5 3.75 C 5 3.9 4.9 4 4.75 4 L 1 4 L 1 2.25 C 1 2.1 1.1 2 1.25 2 Z';

test('a rectangle resized moves its sides and keeps its corners', () => {
    assert.equal(resized('rectangle', 'M 1 2 L 5 2 L 5 4 L 1 4 Z'), 'M 0 2 L 8 2 L 8 5 L 0 5 Z');
    const words = resized('rectangle', rounded).split(' ').map(Number);
    const expected =
        'M 0.25 2 L 8 2 L 8 4.75 C 8 4.9 7.9 5 7.75 5 L 0 5 L 0 2.25 C 0 2.1 0.1 2 0.25 2 Z';
    for (const [i, value] of expected.split(' ').map(Number).entries())
        assert(Number.isNaN(value) ? Number.isNaN(words[i]) : Math.abs(words[i]! - value) < 1e-9);
});

test('an edge strip keeps its thickness', () => {
    const strip = 'M 1 2 L 5 2 L 4.75 2.25 L 1.25 2.25 Z';
    assert.equal(resized('rectangle', strip), 'M 0 2 L 8 2 L 7.75 2.25 L 0.25 2.25 Z');
});

test('corners that no longer fit shrink alike', () => {
    const next = { x: 1, y: 2, width: 0.25, height: 2 };
    const words = resized('rectangle', rounded, next).split(' ').map(Number);
    // Both radii are halved: 0.25 of 0.5 inches across is left.
    assert(Math.abs(words[1]! - 1.125) < 1e-9 && Math.abs(words[8]! - 3.875) < 1e-9);
});

test("an ellipse's curve scales and the room around it keeps its margin", () => {
    assert.equal(resized('ellipse', 'M 3 2 C 4 2 5 2.5 5 3'), 'M 4 2 C 6 2 8 2.75 8 3.5');
    assert.equal(resized('ellipse', 'M 0.5 1.5 L 5.5 4.5'), 'M -0.5 1.5 L 8.5 5.5');
});

test('a side that is all corner scales', () => {
    assert.equal(
        resized('rectangle', 'M 3 2 L 5 3 L 3 4 L 1 3 Z'),
        'M 4 2 L 8 3.5 L 4 5 L 0 3.5 Z',
    );
});

test('points in a turned space move in the space of the box', () => {
    // A quarter turn: (x, y) stands at (-y, x) of the box's space.
    const space = { a: 0, b: 1, c: -1, d: 0, e: 0, f: 0 };
    const at = through(space, (x, y) => [x + 1, y * 2]);
    const [x, y] = at(3, -4);
    assert(Math.abs(x - 6) < 1e-9 && Math.abs(y + 5) < 1e-9);
});
