import assert from 'node:assert/strict';
import { test } from 'node:test';
import { movablePiece, movedPiece, nearestOn, shareText, wayData, wayPoints } from './line_path';

const start = { x: 0, y: 0 },
    end = { x: 4, y: 2 };
/** Right, down and right again, both corners rounded and an arrowhead left out at its end. */
const rounded = 'M 0 0 L 0.9 0 C 0.95 0 1 0.05 1 0.1 L 1 1.9 C 1 1.95 1.05 2 1.1 2 L 3.8 2';
const corners = [start, { x: 1, y: 0 }, { x: 1, y: 2 }, end];

test('a painted way reads as its corners, from where the line starts to where it ends', () => {
    assert.deepEqual(wayPoints(rounded, start, end), corners);
});

test('a label in a line leaves its way whole', () => {
    const broken = 'M 0 0 L 1 0 L 1 0.5 M 1 1.5 L 1 2 L 4 2';
    assert.deepEqual(wayPoints(broken, start, end), corners);
    assert.deepEqual(wayPoints('M 0 0 L 1 0.5 M 3 1.5 L 4 2', start, end), [start, end]);
});

test('a line painted nowhere runs from its start to its end', () => {
    assert.deepEqual(wayPoints('', start, end), [start, end]);
});

test('the place of a way nearest a point is a share of its whole length', () => {
    assert.deepEqual(nearestOn(corners, { x: 1.5, y: 1 }), { share: 1 / 3, at: { x: 1, y: 1 } });
    assert.deepEqual(nearestOn(corners, { x: 9, y: 9 }), { share: 1, at: end });
    assert.equal(shareText(1 / 3), '33%');
});

test('the piece after the first turn moves along the first, on a way of three pieces or more', () => {
    assert.deepEqual(movablePiece(corners), {
        middle: { x: 1, y: 1 },
        toward: { x: 1, y: 0 },
        length: 1,
    });
    assert.equal(wayData(movedPiece(corners, 0.5)), 'M0 0L1.5 0L1.5 2L4 2');
    assert.equal(movablePiece([start, { x: 4, y: 0 }, end]), null);
});
