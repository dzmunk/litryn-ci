import { test } from 'node:test';
import assert from 'node:assert/strict';
import { groupEdit, groupText } from './group_fields';

const values = (fields: Record<string, string>) => (name: string) => fields[name] ?? '';
const q = (numerator: string, denominator = '1', negative = false) => ({
    numerator,
    denominator,
    negative,
});

test('group angles, lengths and percentages round-trip exact fractions', () => {
    assert.deepEqual(groupEdit('skew-y', values({ 'skew-y': '-1/3' })), {
        field: 'skew',
        value: [q('0'), q('1', '3', true)],
    });
    assert.deepEqual(groupEdit('skew', values({})), { field: 'skew', value: null });
    assert.deepEqual(groupEdit('scale-x', values({ 'scale-x': '-125' })), {
        field: 'scale',
        value: [q('5', '4', true), q('5', '4', true)],
    });
    assert.equal(groupText(q('5', '4', true), '%'), '-125');
    assert.equal(groupText(q('5', '254'), 'mm'), '1/2');
    assert.deepEqual(groupEdit('shadow-blur', values({ 'shadow-blur': '1/2' })), {
        field: 'shadow',
        part: 'blur',
        value: q('5', '254'),
    });
    assert.deepEqual(groupEdit('gap', values({ gap: '0/5' })), { field: 'gap', value: null });
});

test('a partial pair or invalid grid cannot write a group', () => {
    for (const field of ['width', 'y', 'origin-x', 'shadow-y'])
        assert.throws(() => groupEdit(field, values({ [field]: '1' })));
    for (const count of ['0', '65536', '3.5', ''])
        assert.throws(() => groupEdit('columns', values({ columns: count })));
    assert.deepEqual(groupEdit('rows', values({ rows: '65535' })), {
        field: 'rows',
        value: q('65535'),
    });
});
