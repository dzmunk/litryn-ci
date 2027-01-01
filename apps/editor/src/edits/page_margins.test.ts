import assert from 'node:assert/strict';
import { test } from 'node:test';
import { initialState } from '../state/slices';
import type { PublishingState } from '../protocol';
import { pageMargins } from './page_margins';

test('a page shows its four margins in order, never another document’s', () => {
    const state = initialState();
    state.session.document = 'book';
    assert.equal(pageMargins(state, 0), null);
    const inches = (n: number) => ({ numerator: String(n), denominator: '4' });
    const page = { width: inches(34), height: inches(44), margins: [1, 2, 3, 4].map(inches) };
    state.model.publishing = {
        key: { document: 'book', revision: '2', publication: '12' },
        graph: { outcome: 0, pages: [page] } as unknown as PublishingState,
    };
    assert.deepEqual(pageMargins(state, 0), {
        width: 8.5,
        height: 11,
        top: 0.25,
        right: 0.5,
        bottom: 0.75,
        left: 1,
    });
    assert.equal(pageMargins(state, 1), null);
    state.session.document = 'next';
    assert.equal(pageMargins(state, 0), null);
});
