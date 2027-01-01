import assert from 'node:assert/strict';
import { test } from 'node:test';
import { targetAt, targetsOf } from './line_target';

/** A box at (x, y) as a line finds it. */
const box = (key: string, x: number, y: number, width: number, height: number) => ({
    key,
    points: [0, 1, 2, 3, 4, 5, 6, 7, 8].map((k) => ({
        x: x + (width * (k % 3)) / 2,
        y: y + (height * Math.floor(k / 3)) / 2,
    })),
    holds: (at: { x: number; y: number }) =>
        at.x >= x && at.x <= x + width && at.y >= y && at.y <= y + height,
});
const pixel = 1 / 96;
const backdrop = box('page', 0, 0, 8, 10);
const check = box('check', 1, 1, 2, 1);
const save = box('save', 5, 1, 2, 1);
const all = [check, save, backdrop];

test('an end near one of the eight points of an object goes to that point', () => {
    const found = targetAt(all, { x: 3.05, y: 1.52 }, pixel);
    assert.equal(found?.end, 'check.right');
    assert.deepEqual(found?.at, { x: 3, y: 1.5 });
});

test('an end inside an object and near no point of it goes to the object, its middle too', () => {
    assert.equal(targetAt(all, { x: 2, y: 1.5 }, pixel)?.end, 'check');
    assert.equal(targetAt(all, { x: 2, y: 1.5 }, pixel)?.marked, false);
});

test('an end goes to no object its other end is tied to', () => {
    const other = { at: { x: 2, y: 1.5 }, key: 'check' };
    assert.equal(targetAt([check], { x: 3, y: 1.5 }, pixel, other), null);
});

test('a line over a backdrop is not tied to it', () => {
    const over = targetsOf(all, { x: 1, y: 4 }, { x: 6, y: 5 }, pixel);
    assert.deepEqual(over, { from: null, to: null });
    const between = targetsOf(all, { x: 2, y: 1.5 }, { x: 5, y: 1.5 }, pixel);
    assert.deepEqual([between.from?.end, between.to?.end], ['check', 'save.left']);
    const out = targetsOf(all, { x: 2, y: 1.5 }, { x: 4, y: 6 }, pixel);
    assert.deepEqual([out.from?.end, out.to], ['check', null]);
});
