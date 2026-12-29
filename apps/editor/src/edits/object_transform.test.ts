import { test } from 'node:test';
import assert from 'node:assert/strict';
import { rotationEdit, transformEdit } from './object_transform';

const q = (n: string, d = '1', negative = false) => ({ numerator: n, denominator: d, negative });
const absent = { rotation: null, scale: null };
test('quarter turns use the signed angle, crossing either full turn without rounding', () => {
    assert.deepEqual(transformEdit(absent, 'right'), {
        field: 'rotation',
        value: q('90', '1', true),
    });
    assert.deepEqual(transformEdit({ ...absent, rotation: q('270') }, 'left').value, q('360'));
    assert.deepEqual(
        transformEdit({ ...absent, rotation: q('901', '3') }, 'left').value,
        q('91', '3'),
    );
    assert.deepEqual(
        transformEdit({ ...absent, rotation: q('901', '3', true) }, 'right').value,
        q('91', '3', true),
    );
    assert.deepEqual(
        transformEdit({ ...absent, rotation: q('90', '1', true) }, 'left').value,
        q('0'),
    );
});
test('reflections toggle one exact scale factor without touching the model', () => {
    const x = q('9007199254740993', '9007199254740992', true);
    const y = q('2', '7');
    const values = { ...absent, scale: [x, y] };
    assert.deepEqual(transformEdit(absent, 'flip-y'), {
        field: 'scale',
        value: [q('1'), q('1', '1', true)],
    });
    assert.deepEqual(transformEdit(values, 'flip-x').value, [{ ...x, negative: false }, y]);
    assert.deepEqual(transformEdit(values, 'flip-y').value, [x, { ...y, negative: true }]);
    assert.equal(x.negative, true);
    assert.equal(y.negative, false);
});

test('a pointer turn keeps a fractional angle and wraps past a full turn', () => {
    assert.deepEqual(rotationEdit(q('1079', '3'), 15).value, q('44', '3'));
    assert.deepEqual(rotationEdit(q('1079', '3', true), -15).value, q('44', '3', true));
});
