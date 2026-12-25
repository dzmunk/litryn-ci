import assert from 'node:assert/strict';
import { test } from 'node:test';
import { bindsValues, readsValues } from './value_reads';

test('a written value reads the declared names outside its strings and units', () => {
    const ids = new Set(['gap', 'pt', 'rust']);
    assert.deepEqual(readsValues('gap', ids), ['gap']);
    assert.deepEqual(readsValues('gap * 2 + 12pt', ids), ['gap']);
    assert.deepEqual(readsValues('"gap"', ids), []);
    assert.deepEqual(readsValues('(top: rust, bottom: rust)', ids), ['rust']);
    assert.deepEqual(readsValues('12pt', ids), []);
});

test('a field binds to an expression reading a declared value, and nothing that could end it', () => {
    const ids = new Set(['gap']);
    assert.equal(bindsValues('gap', ids), true);
    assert.equal(bindsValues('(gap + 2pt) * 2', ids), true);
    assert.equal(bindsValues('gaps', ids), false);
    assert.equal(bindsValues('12pt', ids), false);
    assert.equal(bindsValues('(gap', ids), false);
    assert.equal(bindsValues('gap)(', ids), false);
    assert.equal(bindsValues('gap, x: 1', ids), false);
    assert.equal(bindsValues('gap){', ids), false);
});
