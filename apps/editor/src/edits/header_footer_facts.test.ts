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

test('the owner whose field the page shows is the nearest writing it, else the document', () => {
    const written = owner([{ text: 'Book' }, null, null, null, null]);
    const unset = owner([null, null, null, null, null]);
    const facts = (...owners: MarginOwner[]) => ({ owners, sides: false });
    assert.equal(marginOwner(facts(written, unset), 'header'), 0);
    assert.equal(marginOwner(facts(unset, written), 'header'), 1);
    assert.equal(marginOwner(facts(unset, unset), 'header'), 0);
    // A value an editor cannot show is still the one the page shows.
    assert.equal(marginOwner(facts(written, owner(null)), 'header'), 1);
});
