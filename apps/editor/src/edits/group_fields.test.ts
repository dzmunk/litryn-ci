import { test } from 'node:test';
import assert from 'node:assert/strict';
import { groupEdit } from './group_fields';

const values = (fields: Record<string, string>) => (name: string) => fields[name] ?? '';
const given = (name: string, value: string) => groupEdit(name, values({ [name]: value }));
const q = (numerator: string, denominator = '1', negative = false) => ({
    numerator,
    denominator,
    negative,
});

test('a length in its unit, an angle and a share are written exactly as typed', () => {
    assert.deepEqual(given('skew-y', '-1/3'), {
        field: 'skew',
        value: [q('0'), q('1', '3', true)],
    });
    assert.deepEqual(given('skew', ''), { field: 'skew', value: null });
    assert.deepEqual(given('rotation', '22.5°'), { field: 'rotation', value: q('45', '2') });
    assert.deepEqual(given('opacity', '2/3%'), { field: 'opacity', value: q('1', '150') });
    assert.deepEqual(given('shadow-blur', '0.5mm'), {
        field: 'shadow',
        part: 'blur',
        value: q('5', '254'),
    });
    assert.deepEqual(given('gap', '0pt'), { field: 'gap', value: null });
});

test('half a pair stands with what the other half is when it is left out', () => {
    assert.deepEqual(given('x', '-18pt'), {
        field: 'position',
        value: [q('1', '4', true), q('0')],
    });
    assert.deepEqual(given('shadow-y', '2mm'), {
        field: 'shadow',
        part: 'offset',
        value: [q('5', '127'), q('10', '127')],
    });
    // One scale is both axes'.
    assert.deepEqual(given('scale-x', '-125%'), {
        field: 'scale',
        value: [q('5', '4', true), q('5', '4', true)],
    });
    assert.deepEqual(given('y', ''), { field: 'position', value: null });
});

test('an effect’s colour is a colour or a swatch by its name', () => {
    assert.deepEqual(given('glow-paint', '#ff8000'), {
        field: 'glow',
        part: 'paint',
        value: { rgb: [255, 128, 0] },
    });
    assert.deepEqual(given('shadow-paint', 'dusk'), {
        field: 'shadow',
        part: 'paint',
        value: 'dusk',
    });
});

test('a box of one side, or no whole number of rows or columns, writes nothing', () => {
    for (const side of ['width', 'height']) assert.throws(() => given(side, '1in'));
    for (const count of ['0', '65536', '3.5', '']) assert.throws(() => given('columns', count));
    assert.deepEqual(given('rows', '65535'), { field: 'rows', value: q('65535') });
});
