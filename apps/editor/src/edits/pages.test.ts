import { test } from 'node:test';
import assert from 'node:assert/strict';
import { draggedLength, lengthText, paperIndex, parseLength, typedUnit } from './pages';

const q = (numerator: string, denominator = '1') => ({ numerator, denominator });

test('a length in any unit is exact inches', () => {
    assert.deepEqual(parseLength('8.5in'), q('17', '2'));
    assert.deepEqual(parseLength('210mm'), q('1050', '127'));
    assert.deepEqual(parseLength('72pt'), q('1'));
    assert.deepEqual(parseLength('3/8in'), q('3', '8'));
    assert.deepEqual(parseLength('1in + 36pt'), q('3', '2'));
    assert.deepEqual(parseLength('1in - 1in'), q('0'));
    assert.deepEqual(parseLength('0'), q('0'));
    assert.deepEqual(parseLength(' 2 cm '), q('100', '127'));
});

test("a length was typed in its first term's unit", () => {
    assert.equal(typedUnit(' 14 pt'), 'pt');
    assert.equal(typedUnit('3/8in'), 'in');
    assert.equal(typedUnit('-5.5mm + 1pt'), 'mm');
    assert.equal(typedUnit('0'), undefined);
    assert.equal(typedUnit('12px'), undefined);
});

test('a dragged length shows a step of its unit', () => {
    assert.equal(draggedLength('1in', 0.098), '1.1in');
    assert.equal(draggedLength('30mm', 0.098), '32.5mm');
    assert.equal(draggedLength('3cm', -0.098), '2.75cm');
    assert.equal(draggedLength('90pt', 0.098), '97pt');
    assert.equal(draggedLength('6pc', 0.098), '6.6pc');
    assert.equal(draggedLength('2.5mm', -0.197), '-2.5mm');
    assert.equal(draggedLength('1.255in', 0.004), '1.255in', 'under half a step');
    assert.equal(draggedLength(undefined, 0.098, 'mm'), '2.5mm', 'unwritten, from zero');
    assert.equal(draggedLength('50%', 1), '50%', 'no length');
});

test('a length without a unit, below zero or past the range is refused with a reason', () => {
    assert.match(parseLength('12') as string, /unit/);
    assert.match(parseLength('12px') as string, /unit/);
    assert.match(parseLength('12constructor') as string, /unit/);
    assert.match(parseLength('1in - 2in') as string, /zero or more/);
    assert.match(parseLength('wide') as string, /Not a length/);
    assert.match(parseLength('1/0in') as string, /denominator/);
    assert.match(parseLength('99999999999999999999in') as string, /too large/);
});

test('a length is shown in the unit that writes it with few decimals, and reads back', () => {
    for (const [value, text] of [
        [q('17', '2'), '8.5in'],
        [q('1050', '127'), '210mm'],
        [q('1', '72'), '1pt'],
        [q('0'), '0in'],
        [q('1', '3'), '24pt'],
        [q('1', '7'), '1/7in'],
    ] as const) {
        assert.equal(lengthText(value), text);
        assert.deepEqual(parseLength(text), value);
    }
});

test('a named paper is found by its exact size', () => {
    assert.equal(paperIndex(q('1050', '127'), q('1485', '127')), 2);
    assert.equal(paperIndex(q('17', '2'), q('11')), 6);
    assert.equal(paperIndex(q('11'), q('17', '2')), 0);
});
