import { test } from 'node:test';
import assert from 'node:assert/strict';
import { dropPosition } from './tree_drop';

test('a row that holds children takes its middle half as into', () => {
    assert.equal(dropPosition(0, 24, true), 'before');
    assert.equal(dropPosition(5.9, 24, true), 'before');
    assert.equal(dropPosition(6, 24, true), 'into');
    assert.equal(dropPosition(17.9, 24, true), 'into');
    assert.equal(dropPosition(18, 24, true), 'after');
});

test('a leaf row splits at its middle', () => {
    assert.equal(dropPosition(11.9, 24, false), 'before');
    assert.equal(dropPosition(12, 24, false), 'after');
});
