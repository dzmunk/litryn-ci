import { test } from 'node:test';
import assert from 'node:assert/strict';
import { evaluateEntry } from './quantity_entry';

const lengths = ['mm', 'pt', 'in', 'cm', 'pc'];

test('a bare number among terms with a unit takes the field unit, and one unit folds exactly', () => {
    assert.equal(evaluateEntry('12pt+2', '11pt', lengths, 'pt'), '14pt');
    assert.equal(evaluateEntry('12pt - 2.5', '', lengths, 'pt'), '9.5pt');
    assert.equal(evaluateEntry('0.1 + 0.2', '', [], undefined), '0.3');
    assert.equal(evaluateEntry('10mm+2', '', lengths), '12mm', 'without a field unit, the first');
    assert.equal(evaluateEntry('12+2', '', lengths, 'pt'), '14', 'bare numbers alone stay bare');
});

test('a single term is written as typed: a typed unit stays, a bare number stays bare', () => {
    assert.equal(evaluateEntry('1in', '25.4mm', lengths, 'mm'), '1in');
    assert.equal(evaluateEntry('12', '11pt', lengths, 'pt'), '12');
    assert.equal(evaluateEntry('  14.50pt ', '', lengths, 'pt'), '14.50pt');
});

test('terms of different units are kept for the engine to evaluate', () => {
    assert.equal(evaluateEntry('92mm+3pt', '', lengths, 'mm'), '92mm + 3pt');
    assert.equal(evaluateEntry('92mm - 3pt + 1', '', lengths, 'mm'), '92mm - 3pt + 1mm');
});

test('* and / scale the current value, exactly when the answer terminates', () => {
    assert.equal(evaluateEntry('*1.5', '12pt', lengths, 'pt'), '18pt');
    assert.equal(evaluateEntry('/2', '15mm', lengths, 'mm'), '7.5mm');
    assert.equal(evaluateEntry('/ 8', '1in', lengths, 'mm'), '0.125in');
    assert.equal(evaluateEntry('×2', '0.6em', ['em'], 'em'), '1.2em');
    assert.equal(evaluateEntry('/3', '12pt', lengths, 'pt'), '4pt');
    assert.equal(
        evaluateEntry('/3', '10pt', lengths, 'pt'),
        '10pt / 3',
        'left exact for the engine',
    );
});

test('a fraction is worked out, or left a division where no decimal is it', () => {
    assert.equal(evaluateEntry('3/8in', '', lengths, 'mm'), '0.375in');
    assert.equal(evaluateEntry('-1/3in', '', lengths, 'mm'), '-1in / 3');
    assert.equal(evaluateEntry('10pt / 3', '', lengths, 'pt'), '10pt / 3');
    assert.equal(evaluateEntry('1/4', '', lengths, 'pt'), '0.25', 'a bare one stays bare');
});

test('what is not a quantity the field takes is refused', () => {
    assert.equal(evaluateEntry('1/0in', '', lengths, 'pt'), null);
    assert.equal(evaluateEntry('1in/2in', '', lengths, 'pt'), null, 'no length');
    assert.equal(evaluateEntry('/0', '12pt', lengths, 'pt'), null);
    assert.equal(evaluateEntry('*1.5', '92mm + 3pt', lengths, 'mm'), null, 'scaling one term only');
    assert.equal(evaluateEntry('*x', '12pt', lengths, 'pt'), null);
    assert.equal(evaluateEntry('12px', '', lengths, 'pt'), null);
    assert.equal(evaluateEntry('', '12pt', lengths, 'pt'), null);
});
