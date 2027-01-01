import { test } from 'node:test';
import assert from 'node:assert/strict';
import {
    bareUnit,
    draggedLength,
    lengthTexts,
    measuredText,
    frameTexts,
    objectTexts,
    numberText,
    pageUnits,
    paperIndex,
    parseLength,
    parseSignedLength,
    producerName,
    typedUnit,
} from './pages';
import { type PublishingState, storyName } from '../protocol';

test('a text flow has the same number on its pages and in its story', () => {
    const graph = {
        pages: [
            { id: 'cover', flow: null },
            { id: '@@paginate1/1', flow: 0 },
            { id: 'plate', flow: null, written: 0 },
            { id: '@guide/1', flow: 1 },
        ],
        flows: [{ id: '@paginate1' }, { id: 'guide' }],
    } as unknown as PublishingState;
    assert.equal(storyName('@@paginate1'), 'Text flow 1');
    assert.equal(storyName('guide'), 'guide');
    assert.equal(producerName(graph, '@paginate1'), 'Text flow 1');
    assert.equal(producerName(graph, 'guide'), 'guide');
    assert.deepEqual(pageUnits(graph), [
        { id: 'cover', label: 'Page 1' },
        { id: '@paginate1', label: 'Text flow 1 (from page 2)' },
        { id: 'guide', label: 'Text flow guide (from page 4)' },
    ]);
});

const q = (numerator: string, denominator = '1') => ({ numerator, denominator });

test('a length in any unit is exact inches', () => {
    assert.deepEqual(parseLength('8.5in'), q('17', '2'));
    assert.deepEqual(parseLength('210mm'), q('1050', '127'));
    assert.deepEqual(parseLength('72pt'), q('1'));
    assert.deepEqual(parseLength('3/8in'), q('3', '8'));
    assert.deepEqual(parseLength('10pt / 3'), q('5', '108'));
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
    assert.match(parseLength('1in / 0') as string, /denominator/);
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
        assert.deepEqual(lengthTexts([value]), [text]);
        assert.deepEqual(parseLength(text), value);
    }
});

test('a place may lie below zero, a sum worked out whole', () => {
    assert.deepEqual(parseSignedLength('-1in + 36pt'), { ...q('1', '2'), negative: true });
    assert.deepEqual(parseSignedLength('2cm'), { ...q('100', '127'), negative: false });
    assert.match(parseSignedLength('-12') as string, /unit/);
});

test('a number shows as a short decimal, else as the fraction it is', () => {
    assert.equal(numberText({ ...q('5', '4'), negative: true }, 100n), '-125');
    assert.equal(numberText(q('1', '8'), 100n), '12.5');
    assert.equal(numberText(q('2', '3'), 100n), '200/3');
    assert.equal(numberText(null), '');
});

test("one object's lengths show in the one unit that writes the most of them short", () => {
    const mm = [q('0'), q('100', '127'), q('300', '127')];
    assert.deepEqual(lengthTexts(mm), ['0mm', '20mm', '60mm'], 'zero in the unit of the others');
    const drawn = [q('13', '8'), q('25', '9'), q('2'), q('5', '4')];
    assert.deepEqual(lengthTexts(drawn), ['117pt', '200pt', '144pt', '90pt']);
    const left = { ...q('1', '2'), negative: true };
    assert.deepEqual(lengthTexts([left, null, q('1', '7')]), ['-0.5in', '', '1/7in']);
});

test("a frame's gutter shows in the unit of its other lengths and does not choose it", () => {
    const box = [q('13', '20'), q('27', '10'), q('59', '10'), q('11', '10')];
    const none = Array.from({ length: 4 }, () => q('0'));
    const gutter = q('20', '127');
    assert.deepEqual(
        objectTexts([...box, ...none, gutter]),
        ['0.65in', '2.7in', '5.9in', '1.1in', '0in', '0in', '0in', '0in', '4mm'],
        'laid out in inches',
    );
    assert.equal(objectTexts([...box, ...none, q('1', '4')])[8], '0.25in');
});

test('a size a frame takes from its text shows as it measures, in the unit of its other lengths', () => {
    const odd = q('27485026549', '17179869184');
    const page = { width: q('1050', '127'), height: q('1485', '127') } as never;
    const texts = (x: ReturnType<typeof q>, fits: { grow?: string; wide?: boolean }) =>
        frameTexts(
            { grow: null, wide: false, ...fits, lengths: [x, q('0'), odd, odd] } as never,
            page,
        );
    assert.deepEqual(texts(q('100', '127'), { wide: true, grow: 'down' }), [
        ...['20mm', '0mm', '40.64mm', '40.64mm'],
    ]);
    assert.deepEqual(texts(q('1', '4'), { grow: 'up' }).slice(3), ['1.6in']);
    assert.equal(texts(q('0'), { wide: true, grow: 'down' })[2], '40.64mm', 'else of its page');
});

test('a bare number is in the unit of the length shown, else of those beside it, else in points', () => {
    assert.equal(bareUnit('12mm', '1in'), 'mm');
    assert.equal(bareUnit('', '1in', '3mm'), 'in');
    assert.equal(bareUnit('0', 'auto'), 'pt');
});

test('a named paper is found by its exact size', () => {
    assert.equal(paperIndex(q('1050', '127'), q('1485', '127')), 2);
    assert.equal(paperIndex(q('17', '2'), q('11')), 6);
    assert.equal(paperIndex(q('11'), q('17', '2')), 0);
});

test('a length nobody wrote shows as it measures, in the unit asked for', () => {
    assert.equal(measuredText(q('8454646399', '4294967296'), 'mm'), '50mm');
    assert.equal(measuredText({ ...q('1', '3'), negative: true }, 'in'), '-0.333in');
    assert.equal(measuredText(q('1', '3'), 'pt'), '24pt');
});
