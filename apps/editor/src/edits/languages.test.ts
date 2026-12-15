import { test } from 'node:test';
import assert from 'node:assert/strict';
import { languageLabel, releaseLanguages } from './languages';

const policies = {
    languages: [
        { tag: 'de', name: 'German', pack: 'de-1996' },
        { tag: 'ja', name: 'Japanese', pack: null },
        { tag: 'th', name: 'Thai', pack: null, lines: 'dictionary' },
        { tag: 7, name: 'Not a row', pack: null },
        { tag: 'xx', name: 'No pack field' },
    ],
};

test('the release languages are the rows with a tag, a name and a pack or none', () => {
    assert.deepEqual(
        releaseLanguages(policies).map((row) => row.tag),
        ['de', 'ja', 'th'],
    );
    assert.deepEqual(releaseLanguages(null), []);
    assert.deepEqual(releaseLanguages({ languages: 'de' }), []);
});

test('each language is labelled with what it gives and where its pack is held', () => {
    const [de, ja, th] = releaseLanguages(policies);
    assert.equal(languageLabel(de, null), 'German — de · hyphenation');
    assert.equal(
        languageLabel(de, new Set(['de-1996'])),
        'German — de · hyphenation · held offline',
    );
    assert.equal(languageLabel(de, new Set(['de'])), 'German — de · hyphenation');
    assert.equal(languageLabel(ja, new Set(['ja'])), 'Japanese — ja · no hyphenation');
    assert.equal(languageLabel(th, null), 'Thai — th · no hyphenation · lines break between words');
});
