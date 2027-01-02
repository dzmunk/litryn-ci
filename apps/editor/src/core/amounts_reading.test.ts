import { test } from 'node:test';
import assert from 'node:assert/strict';
import { base64Encode } from '../edits/base64';
import { COMPOSITION_FIELDS, type CompositionState, type Snapshot } from '../protocol';
import { withAmounts } from './amounts_reading';

test('the amounts are those Source shows, in a file whose lines end as on Windows too', () => {
    const shown = '\\style(a){\nprotrusion-amounts: (.: 50%)\n}';
    const from = shown.indexOf('(.'),
        to = shown.indexOf('\n}');
    const field = COMPOSITION_FIELDS.indexOf('protrusion-amounts');
    const origins = COMPOSITION_FIELDS.map((_, i) => (i === field ? { from, to } : null));
    const state = { revealable: 1 << field, origins } as unknown as CompositionState;
    const source = base64Encode(new TextEncoder().encode(shown.replaceAll('\n', '\r\n')));
    const current = { revision: '3', source, projection: shown } as Snapshot;
    assert.equal(withAmounts(state, current, '3').amountsText, '(.: 50%)');
    assert.equal(withAmounts(state, current, '4'), state, 'of its own revision alone');
});
