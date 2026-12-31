import assert from 'node:assert/strict';
import { test } from 'node:test';
import { paragraphSet } from './paragraph_change';
import { styleField } from './style_change';

test('a field typed as an expression reading a declared value binds it; a literal stays one', () => {
    const space = styleField('space-after')!;
    const values = new Set(['gutter', 'accent']);
    assert.deepEqual(paragraphSet(space, ' gutter * 2 ', values), {
        bound: { field: 'space-after', value: 'gutter * 2' },
    });
    assert.deepEqual(paragraphSet(space, 'gutter', values), {
        bound: { field: 'space-after', value: 'gutter' },
    });
    // A literal is checked as its field's, never bound.
    assert.equal('bound' in (paragraphSet(space, '6pt', values) as object), false);
    // A name no `\let` declares, or none declared, is the literal's refusal.
    assert.equal(typeof paragraphSet(space, 'gutters', values), 'string');
    assert.equal(typeof paragraphSet(space, 'gutter'), 'string');
});
