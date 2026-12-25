import { test } from 'node:test';
import assert from 'node:assert/strict';
import { type MarginOwner, inherited, marginOwner } from './header_footer_facts';

const owner = (header: MarginOwner['header']): MarginOwner => ({
    id: '',
    kind: 'document',
    name: '',
    header,
    footer: [null, null, null, null, null],
});

test('a field shows what the owners above give its pages, nearer replacing further', () => {
    const owners = [
        owner([{ text: 'Book' }, null, null, null, null]),
        owner([null, 'none', { text: 'Left' }, null, null]),
        owner([null, null, null, null, null]),
    ];
    // The document alone: its text on every page.
    assert.equal(inherited(owners, 1, 'header', 0), 'Book');
    assert.equal(inherited(owners, 1, 'header', 1), 'Book');
    // The paginate's record replaces the keys it names: none on first pages, Left on left ones.
    assert.equal(inherited(owners, 2, 'header', 1), '');
    assert.equal(inherited(owners, 2, 'header', 2), 'Left');
    assert.equal(inherited(owners, 2, 'header', 4), 'Book');
    assert.equal(inherited(owners, 2, 'header', 0), 'Book');
    assert.equal(inherited(owners, 2, 'footer', 0), '');
});

test('the owner whose field the page shows is the graph’s, else the document', () => {
    const written = owner([{ text: 'Book' }, null, null, null, null]);
    const unset = owner([null, null, null, null, null]);
    const facts = (shown: { owner: number; slot: number } | null) => ({
        owners: [written, unset],
        sides: false,
        shown: { header: shown, footer: null },
    });
    assert.equal(marginOwner(facts({ owner: 1, slot: 1 }), 'header'), 1);
    assert.equal(marginOwner(facts({ owner: 0, slot: 0 }), 'header'), 0);
    // None written: the document.
    assert.equal(marginOwner(facts(null), 'footer'), 0);
});
