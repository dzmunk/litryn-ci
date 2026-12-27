import assert from 'node:assert/strict';
import { test } from 'node:test';
import { quoted, unquoted } from './string_literal';

test('a string is written with its quotes and control characters escaped, and read back', () => {
    for (const [text, written] of [
        ['', '""'],
        ['A view', '"A view"'],
        ['the "Wren" at C:\\boats', '"the \\"Wren\\" at C:\\\\boats"'],
        ['one\ntwo\tthree', '"one\\ntwo\\tthree"'],
        ['a\x07b', '"a\\u{7}b"'],
        ['é — 漢😀 {n}', '"é — 漢😀 {n}"'],
    ] as const) {
        assert.equal(quoted(text), written);
        assert.equal(unquoted(written), text);
    }
    assert.equal(unquoted('"a\\u{2014}b"'), 'a—b');
    for (const other of ['', 'title', '"a" + "b"', '"a', '"a\\"', '"\\q"', '"\\u{110000}"', '12pt'])
        assert.equal(unquoted(other), null, other);
});
