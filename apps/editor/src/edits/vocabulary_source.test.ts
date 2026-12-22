import { test } from 'node:test';
import assert from 'node:assert/strict';
import recorded from '../../../../tests/fixtures/name_end.inc';
import {
    atomSource,
    contentsChanges,
    linkableRange,
    linkChanges,
    tableChanges,
} from './vocabulary_source';

// The page's character for a byte after a name: ASCII as itself, any other as a character that
// is not ASCII, as every byte of a multi-byte character is to the native rule; -1 the end.
const char = (byte: number) => (byte < 0 ? '' : String.fromCharCode(byte));

test('an atom ends its name as the native rule does, after every pair of bytes', () => {
    const lines = recorded
        .replace(/\/\*[^]*?\*\//, '')
        .split('\n')
        .map((line) => /^"(-?\d+) ([01]+)\\n"$/.exec(line.trim()))
        .filter((m) => m !== null);
    assert.equal(lines.length, 257);
    for (const [, next, answers] of lines) {
        const byte = Number(next);
        for (let after = -1; after < 256; after++) {
            const needed = answers![answers!.length === 1 ? 0 : after + 1] === '1',
                source = `x${char(byte)}${byte < 0 ? '' : char(after)}`;
            assert.equal(
                atomSource('tab', source, 1),
                needed ? '\\tab()' : '\\tab',
                `before byte ${byte}, then ${after}`,
            );
        }
    }
});

test('a link at a caret shows its address; a selected word becomes its text', () => {
    const source = 'Visit here.';
    assert.deepEqual(linkChanges(source, 6, 6, 'https://example.com'), [
        { from: 6, to: 6, insert: '\\link("https://example.com"){https://example.com}' },
    ]);
    assert.deepEqual(linkChanges(source, 6, 10, 'intro'), [
        { from: 6, to: 10, insert: '\\link(intro){here}' },
    ]);
    assert.deepEqual(linkChanges(source, 6, 6, 'a{b}'), [
        { from: 6, to: 6, insert: '\\link("a{b}")[[a{b}]]' },
    ]);
    assert.throws(() => linkableRange('a\nb', 0, 3), /one line/);
});

test("a block takes the place of the caret's empty paragraph, as the page's Enter writes it", () => {
    const apply = (
        source: string,
        changes: readonly { from: number; to: number; insert: string }[],
    ) =>
        [...changes]
            .sort((a, b) => b.from - a.from)
            .reduce((s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to), source);
    const source = 'x{\\heading{Title}\n\n\\blankline\n\nText.}';
    const at = source.indexOf('\\blankline');
    assert.equal(
        apply(source, contentsChanges(source, at, at)),
        'x{\\heading{Title}\n\n\\contents(depth: 3)\n\nText.}',
    );
    // At the text's end a table is followed by an empty paragraph again.
    const last = 'x{Text.\n\n\\blankline}';
    const end = last.indexOf('\\blankline');
    assert.equal(
        apply(last, tableChanges(last, end, end, '1 x 1')),
        'x{Text.\n\n\\table{\n  \\row{Text}\n}\n\n\\blankline}',
    );
});
