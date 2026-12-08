import { test } from 'node:test';
import assert from 'node:assert/strict';
import { colorOf, paintOf } from './paint_values';

test('a colour spelling gives its screen channels', () => {
    assert.deepEqual(colorOf('(r: 180, g: 80, b: 40)'), [180, 80, 40]);
    assert.deepEqual(colorOf('(c: 80%, m: 10%, y: 0%, k: 20%) #29b8cc'), [41, 184, 204]);
    assert.deepEqual(colorOf('(spot: "Harbour Blue") 40% #93c9f5'), [147, 201, 245]);
    assert.equal(colorOf('12pt'), null);
});

test('a swatch paints a colour or a gradient and nothing else', () => {
    assert.equal(paintOf('(r: 1, g: 2, b: 3)'), 'rgb(1 2 3)');
    const gradient = 'linear-gradient(0deg, #1f4e79 0%, #decba4 100%)';
    assert.equal(paintOf(gradient), gradient);
    assert.equal(paintOf('none'), null);
});
