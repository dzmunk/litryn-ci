import assert from 'node:assert/strict';
import { test } from 'node:test';
import { say } from '../messages/say';
import { listShown, listSpelling } from './list_change';

test('A list option is spelled as Source writes it, the typed unit kept', () => {
    assert.deepEqual(listSpelling('marker', '–'), { value: '"–"' });
    assert.deepEqual(listSpelling('marker', 'x'.repeat(16)), say('edits.marker-length'));
    assert.deepEqual(listSpelling('marker-gap', '6'), { value: '6pt' });
    assert.deepEqual(listSpelling('marker-gap', '2mm'), { value: '2mm' });
    assert.match(listSpelling('marker-gap', 'wide') as string, /length/);
    assert.deepEqual(listSpelling('numbering', 'roman'), { value: 'roman' });
    assert.deepEqual(listSpelling('numbering', '({n})'), { value: '"({n})"' });
    assert.match(listSpelling('numbering', 'Step') as string, /\{n\}/);
    assert.deepEqual(listSpelling('numbering', ' '), { value: '' });
});

test('A written string shows its text; other values show as written', () => {
    assert.equal(listShown('"–"'), '–');
    assert.equal(listShown('roman'), 'roman');
    assert.equal(listShown(null), '');
});
