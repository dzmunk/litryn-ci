import { test } from 'node:test';
import assert from 'node:assert/strict';
import { decorationsOf, lengthText, paperIndex, parseLength, typedUnit } from './pages';
import type { PublishingState } from '../protocol';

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

test('a page owner’s decorations leave out its headers and footers', () => {
    const owners = [
        { kind: 'flow', id: 'guide' },
        { kind: 'artwork', id: 'mark' },
        { kind: 'artwork', id: '@footer1' },
    ];
    const instance = (artwork: number) => ({
        kind: 'instance',
        owner: 0,
        id: '',
        depth: 0,
        on: 'all',
        artwork,
    });
    const graph = {
        outcome: 0,
        owners,
        nodes: [instance(2), instance(1)],
    } as unknown as PublishingState;
    assert.deepEqual(decorationsOf(graph, 'guide'), ['mark']);
});
