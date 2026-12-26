import { test } from 'node:test';
import assert from 'node:assert/strict';
import { bodyTextChanges } from './body_text.ts';

/** `source` with the paragraph holding `word` made body text, and what stands at the caret. */
function made(source: string, word: string) {
    const at = source.indexOf(word);
    const { changes, caret } = bodyTextChanges(source, at, at);
    const text = changes.reduceRight(
        (s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to),
        source,
    );
    return { text, at: text.slice(caret, caret + word.length) };
}

test('a heading made body text keeps its text and the caret among the same words', () => {
    assert.deepEqual(made('A.\n\n\\heading(level: 2){Works \\strong{done}}\n\nB.', 'done'), {
        text: 'A.\n\nWorks \\strong{done}\n\nB.',
        at: 'done',
    });
});

test('a quote of two paragraphs becomes the two paragraphs', () => {
    assert.deepEqual(made('\\quote{One.\n\nTwo.}', 'Two'), { text: 'One.\n\nTwo.', at: 'Two' });
});

test('what was a heading stays a paragraph beside text no blank line parts it from', () => {
    const cases = [
        ['\\paginate{\nOne.\n  \\heading{WORD}\nTwo.\n}', '\\paginate{\nOne.\n\n  WORD\n\nTwo.\n}'],
        ['\\paginate{One.\\heading{WORD}Two.}', '\\paginate{One.\n\nWORD\n\nTwo.}'],
        ['\\paginate{\\heading{WORD}\r\nTwo.}', '\\paginate{WORD\r\n\r\nTwo.}'],
        ['\\paginate{One.\n\n\\quote(style: q){WORD}}', '\\paginate{One.\n\nWORD}'],
        // Braces on lines of their own leave no empty line behind.
        [
            '\\paginate{\nOne.\n\n\\quote{\n  WORD\n\n  Two.\n}\n\nThree.\n}',
            '\\paginate{\nOne.\n\nWORD\n\n  Two.\n\nThree.\n}',
        ],
        ['\\paginate{One.\\quote{\n  WORD\n}Two.}', '\\paginate{One.\n\nWORD\n\nTwo.}'],
    ];
    for (const [source, text] of cases)
        assert.deepEqual(made(source!, 'WORD'), { text, at: 'WORD' });
});

test('exact text is escaped, and a `--` its line would then start with', () => {
    assert.equal(
        made('\\paginate{\n\\heading[=[-- a {b}\n\nWORD \\c]=]\n}', 'WORD').text,
        '\\paginate{\n\\-- a \\{b\\}\nWORD \\\\c\n}',
    );
    assert.equal(made('One.\\heading{-- WORD}', 'WORD').text, 'One.\n\n\\-- WORD');
});

test('body text already, or a heading with an id however it is written, is refused', () => {
    assert.throws(() => made('Plain words.', 'words'), /body text already/);
    for (const options of [
        'intro',
        'id: intro',
        'level: 2, id: intro',
        'level: 2, -- a\n id : intro',
    ])
        assert.throws(
            () => made(`\\paginate{\\heading(${options}){WORD}\n\nSee \\ref(intro).}`, 'WORD'),
            /named intro/,
        );
});
