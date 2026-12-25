import { test } from 'node:test';
import assert from 'node:assert/strict';
import { degreesBetween } from './turn_handle';

const center = { x: 2, y: 3 };
const top = { x: 2, y: 1 };

test('a turn follows the short arc across the angle boundary, counterclockwise positive', () => {
    assert.equal(degreesBetween(center, top, { x: 3, y: 3 }, false), -90);
    assert.equal(degreesBetween(center, top, { x: 1, y: 3 }, false), 90);
    assert.equal(degreesBetween(center, { x: 1, y: 3.1 }, { x: 1, y: 2.9 }, false), -11);
    assert.equal(degreesBetween(center, top, center, false), 0);
});

test('Shift steps a drag by 15 degrees in either direction', () => {
    assert.equal(degreesBetween(center, top, { x: 2.2, y: 2 }, true), -15);
    assert.equal(degreesBetween(center, top, { x: 1.6, y: 2 }, true), 15);
    assert.equal(degreesBetween(center, top, { x: 1.6, y: 2 }, false), 22);
});
