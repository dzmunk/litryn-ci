import { test } from 'node:test';
import assert from 'node:assert/strict';
import { parseQuantity, stepQuantity } from './quantity';

const lengths = ['mm', 'pt', 'in'];

test('a quantity keeps its spelling, one space around each operator', () => {
    assert.equal(parseQuantity('92mm+3pt', lengths), '92mm + 3pt');
    assert.equal(parseQuantity('  -1.5 ', []), '-1.5');
    assert.equal(parseQuantity('.5in - 2pt', lengths), '.5in - 2pt');
    assert.equal(parseQuantity('', lengths), null);
});

test('a quantity naming another unit, or two terms without an operator, is refused', () => {
    assert.equal(parseQuantity('12px', lengths), null);
    assert.equal(parseQuantity('12pt 3pt', lengths), null);
    assert.equal(parseQuantity('wide', lengths), null);
    assert.equal(parseQuantity('12mm', []), null);
});

test('stepping moves the last term in exact decimal arithmetic', () => {
    assert.equal(stepQuantity('100mm + 3pt', 1), '100mm + 4pt');
    assert.equal(stepQuantity('100mm + 4pt', -10), '100mm - 6pt');
    assert.equal(stepQuantity('0.1', 0.2), '0.3');
    assert.equal(stepQuantity('1', -3), '-2');
    assert.equal(stepQuantity('12pt', 0.1), '12.1pt');
    assert.equal(stepQuantity('12.25pt', -0.1), '12.15pt');
    assert.equal(stepQuantity('12pt', 3 * 0.1), '12.3pt');
    assert.equal(stepQuantity('12pt', -7 * 0.1), '11.3pt');
});

test('stepping keeps all written decimal places, even beyond binary floating-point precision', () => {
    assert.equal(stepQuantity('1.0000000000000001pt', 1), '2.0000000000000001pt');
    assert.equal(stepQuantity('1.50mm', -0.5), '1.00mm');
    assert.equal(stepQuantity('10mm - 2.50pt', 2.5), '10mm + 0.00pt');
    const fraction = '0'.repeat(100) + '1';
    assert.equal(stepQuantity('0.' + fraction + 'pt', -1), '-0.' + '9'.repeat(101) + 'pt');
});
