import { test } from 'node:test';
import assert from 'node:assert/strict';
import { linkableRange, linkChanges, linkedTo, relinkChanges, unlinkChanges } from './link_source';
import { around, entries } from './written';

const apply = (source: string, changes: readonly { from: number; to: number; insert: string }[]) =>
    changes.reduceRight((s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to), source);
/** The link round WORD in `source`, as the session's reading tells it. */
function linkOf(source: string) {
    const call = around(source, source.indexOf('WORD')).findLast((c) => c.name === 'link')!;
    const written = entries(source, call.open, call.close).find(
        (e) => !e.name || e.name === 'target',
    )!;
    return {
        target: source.slice(written.value, written.to),
        value: [written.value, written.to] as const,
        body: [call.close + 1, call.to] as const,
        call: [call.from, call.to] as const,
    };
}
const unlinked = (source: string) => apply(source, unlinkChanges(source, linkOf(source)));
const relinked = (source: string, target: string) =>
    apply(source, relinkChanges(linkOf(source), target));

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

test('words of two cells of a row take no link, words round a bar that parts none do', () => {
    const range = (marked: string) => {
        const from = marked.indexOf('~');
        const source = marked.replaceAll('~', '');
        return () => linkableRange(source, from, marked.lastIndexOf('~') - 1);
    };
    for (const row of [
        '\\row{~a | b~ | c}',
        '\\row{a~ |~ b}',
        '\\row(align: top){\n  a | ~b | c~\n}',
    ])
        assert.throws(range(`\\table{${row}}`), /words of one cell/, row);
    for (const text of [
        '~a | b~',
        '\\table{\\row{\\strong{~a | b~} | c}}',
        '\\table{\\row{~a~ | b}}',
    ])
        range(text)();
});

test('a link’s target reads as a person writes it', () => {
    const read = (target: string) => linkedTo(linkOf(`\\link(${target}){WORD}`));
    assert.equal(read('"https://a.example/\\"q"'), 'https://a.example/"q');
    assert.equal(read('[=[https://a.example/[[1]]]=]'), 'https://a.example/[[1]]');
    assert.equal(read('intro'), 'intro');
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
    assert.throws(() => relinked(note, ''), /address or an id/);
});
