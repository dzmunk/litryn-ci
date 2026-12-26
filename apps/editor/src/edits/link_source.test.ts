import { test } from 'node:test';
import assert from 'node:assert/strict';
import { linkableRange, linkAt, linkChanges, relinkChanges, unlinkChanges } from './link_source';

const apply = (source: string, changes: readonly { from: number; to: number; insert: string }[]) =>
    changes.reduceRight((s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to), source);
/** `source` with the link round `word` taken away, or led to `target`. */
const unlinked = (source: string, word = 'WORD') => {
    const at = source.indexOf(word);
    return apply(source, unlinkChanges(source, at, at));
};
const relinked = (source: string, target: string, word = 'WORD') => {
    const at = source.indexOf(word);
    return apply(source, relinkChanges(source, at, at, target));
};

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

test('the link a caret stands in is found, nested ones innermost', () => {
    const s = 'See \\link("https://a.example/\\"q"){the big site} now.';
    const at = s.indexOf('big');
    assert.equal(linkAt(s, at, at)?.target, 'https://a.example/"q');
    assert.equal(linkAt(s, 0, 0), null);
    assert.equal(linkAt(s, s.indexOf('now'), s.indexOf('now')), null);
    const n = 'x \\link(intro){a \\link(b){c} d}';
    assert.equal(linkAt(n, n.indexOf('c}'), n.indexOf('c}'))?.target, 'b');
    assert.equal(linkAt(n, n.indexOf('a '), n.indexOf('a '))?.target, 'intro');
});

test('a link is read however its options and its body are written', () => {
    for (const [link, target] of [
        ['\\link( -- a (note\n "https://a.example"){WORD}', 'https://a.example'],
        ['\\link(color: red, target: intro)\n{WORD}', 'intro'],
        ['\\link(intro, font-size: (1 + 2) * 3pt)[=[a]]WORD]=]', 'intro'],
        ['\\link([[https://a.example/"q]]){WORD}', 'https://a.example/"q'],
        ['\\link{WORD}', ''],
    ])
        assert.equal(linkAt(link!, link!.indexOf('WORD'), link!.indexOf('WORD'))?.target, target);
});

test('Remove Link keeps the text as written, exact text escaped where prose needs it', () => {
    const cases = [
        ['See \\link("https://a.example"){the \\strong{WORD}} now.', 'See the \\strong{WORD} now.'],
        ['See \\link("https://a.example")[[WORD]] now.', 'See WORD now.'],
        ['A \\link("u")[=[WORD {b} \\c | ]] d]=] z', 'A WORD \\{b\\} \\\\c | ]] d z'],
        // Its brackets' own line ends go with them, and a blank line, which parts nothing there.
        ['A \\link(u)[[\nWORD\n\n  b\n]] z', 'A WORD\n  b z'],
        ['A\n\\link(u)[[\n\nWORD\n\n]]\nz', 'A\nWORD\nz'],
        ['A\n\\link(u){\n  WORD\n}\nz', 'A\nWORD\nz'],
        // A bar in a cell of its row, and a `--` that would start a line.
        ['\\row{\\link(u)[[WORD | b]] | c}', '\\row{WORD \\| b | c}'],
        ['\\row{\\strong{\\link(u)[[WORD | b]]} | c}', '\\row{\\strong{WORD | b} | c}'],
        [
            '\\row{\\link(u){WORD | \\| \\strong{b | c}} | d}',
            '\\row{WORD \\| \\| \\strong{b | c} | d}',
        ],
        ['One.\n\\link(u){-- WORD}', 'One.\n\\-- WORD'],
        ['One. \\link(u)[[-- WORD\n-- b]]', 'One. -- WORD\n\\-- b'],
        // A command without options or body beside it ends its name.
        ['\\tab\\link(u){WORD}s', '\\tab()WORDs'],
        ['\\link(u){WORD\\tab}s', 'WORD\\tab()s'],
        ['\\link(u){WORD\\tab} s', 'WORD\\tab s'],
    ];
    for (const [source, text] of cases)
        assert.equal(unlinked(`\\paginate{${source!}}`), `\\paginate{${text!}}`);
    assert.throws(() => unlinkChanges('A \\link(u){WORD}', 0, 0), /link/i);
});

test("Edit Link changes the target's own bytes and nothing else", () => {
    const note = 'See \\link( -- keep this\n "https://a.example"){WORD} now.';
    assert.equal(
        relinked(note, 'https://b.example/"q'),
        'See \\link( -- keep this\n "https://b.example/\\"q"){WORD} now.',
    );
    assert.equal(relinked(note, 'intro'), 'See \\link( -- keep this\n intro){WORD} now.');
    assert.equal(
        relinked('\\link(color: red, target : a, underline: true)\n{WORD}', 'b'),
        '\\link(color: red, target : b, underline: true)\n{WORD}',
    );
    assert.equal(relinked('\\link(color: red){WORD}', 'b'), '\\link(b, color: red){WORD}');
    assert.equal(relinked('\\link(){WORD}', 'b'), '\\link(b){WORD}');
    assert.equal(relinked('\\link{WORD}', 'b'), '\\link(b){WORD}');
    assert.throws(() => relinked(note, ''), /address or an id/);
});
