import { test } from 'node:test';
import assert from 'node:assert/strict';
import { findMatches, replacements } from './find_matches';

const query = (search: string, replace: string) => ({
    search,
    replace,
    caseSensitive: false,
    wholeWord: false,
});

test('the caret follows the last match replaced, however long the replacements are', () => {
    const source = 'A wall hall wall in the town, wallwall.';
    for (const replace of ['rock', 'a longer rock', 'r', '', '😀', 'wallwall']) {
        const q = query('wall', replace);
        const { matches } = findMatches(source, q, 100);
        const { changes, caret } = replacements(source, matches, q)!;
        const text = changes.reduceRight(
            (s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to),
            source,
        );
        assert.equal(text, source.replaceAll('wall', replace));
        assert.equal(text.slice(caret), '.', replace);
    }
});

test('a match the text no longer holds is not replaced', () => {
    const q = query('wall', 'rock');
    const matches = [
        { from: 0, to: 4 },
        { from: 5, to: 9 },
    ];
    assert.deepEqual(replacements('hall wall.', matches, q), {
        changes: [{ from: 5, to: 9, insert: 'rock' }],
        caret: 9,
    });
    assert.equal(replacements('hall hall.', matches, q), null);
});
