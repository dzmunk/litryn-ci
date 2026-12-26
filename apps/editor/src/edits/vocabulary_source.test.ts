import { test } from 'node:test';
import assert from 'node:assert/strict';
import recorded from '../../../../tests/fixtures/name_end.inc';
import { breakChanges } from './break_source';
import { figureChanges } from './picture_source';
import {
    atomSource,
    contentsChanges,
    endnotesChanges,
    equationChanges,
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

/** `document` with what `make` puts in at its `|`. */
function put(
    document: string,
    make: (
        source: string,
        from: number,
        to: number,
    ) => readonly { from: number; to: number; insert: string }[],
) {
    const at = document.indexOf('|');
    const source = document.slice(0, at) + document.slice(at + 1);
    return make(source, at, at).reduceRight(
        (s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to),
        source,
    );
}
const table = (source: string, from: number, to: number) => tableChanges(source, from, to, '1 x 1');
const figure = (source: string, from: number, to: number) =>
    figureChanges(source, from, to, null, 'f');
const equation = (source: string, from: number, to: number) =>
    equationChanges(source, from, to).changes;
const TABLE = '\\table{\n  \\row{Text}\n}',
    FIGURE = '\\figure(f){\n  \\caption{Caption}\n}',
    CONTENTS = '\\contents(depth: 3)';

test("a block takes the place of the caret's empty paragraph, as the page's Enter writes it", () => {
    assert.equal(
        put('\\paginate{\\heading{Title}\n\n\\blank|line\n\nText.}', contentsChanges),
        `\\paginate{\\heading{Title}\n\n${CONTENTS}\n\nText.}`,
    );
    // At the text's end a table is followed by an empty paragraph again.
    assert.equal(
        put('\\paginate{Text.\n\n|\\blankline}', table),
        `\\paginate{Text.\n\n${TABLE}\n\n\\blankline}`,
    );
});

type Case = [document: string, make: typeof table, made: string];

test('a block follows the paragraph that holds the caret, however that is written', () => {
    const cases: Case[] = [
        ['\\paginate{One WO|RD.}', contentsChanges, `\\paginate{One WORD.\n${CONTENTS}}`],
        ['\\paginate{One WO|RD.}', endnotesChanges, '\\paginate{One WORD.\n\\endnotes}'],
        ['\\paginate{One WO|RD.}', equation, '\\paginate{One WORD.\n\n\\equation{}}'],
        ['\\paginate{One WO|RD.}', figure, `\\paginate{One WORD.\n\n${FIGURE}}`],
        ['\\paginate{One WO|RD.}', table, `\\paginate{One WORD.\n\n${TABLE}\n\n\\blankline}`],
        ['\\paginate(text){|}', table, `\\paginate(text){\n${TABLE}\n\n\\blankline\n}`],
        // In formatted text or an indented line, before and after a comment.
        [
            '\\paginate{\r\n  One \\strong{WO|RD} \\}.\r\n-- }\r\n}',
            contentsChanges,
            `\\paginate{\r\n  One \\strong{WORD} \\}.\r\n-- }\r\n${CONTENTS}\r\n}`,
        ],
        [
            '\\paginate{\n  One \\strong{WO|RD}.\n  -- a note }\n  Two.\n\nThree.\n}',
            contentsChanges,
            `\\paginate{\n  One \\strong{WORD}.\n  -- a note }\n  Two.\n${CONTENTS}\n\nThree.\n}`,
        ],
        // Under a heading on the next line, which is a paragraph of its own.
        [
            '\\paginate{\\heading(a){WO|RD}\nTwo.}',
            table,
            `\\paginate{\\heading(a){WORD}\n\n${TABLE}\n\nTwo.}`,
        ],
        [
            '\\paginate{\\heading{A}WO|RD}',
            contentsChanges,
            `\\paginate{\\heading{A}WORD\n${CONTENTS}}`,
        ],
        // After a paragraph with settings of its own, in a box of several.
        [
            '\\paginate{\\block(align: center){\nWO|RD\n}\nTwo.}',
            table,
            `\\paginate{\\block(align: center){\nWORD\n}\n\n${TABLE}\n\nTwo.}`,
        ],
        [
            '\\paginate{\\quote{\\block(align: end){WO|RD}}}',
            contentsChanges,
            `\\paginate{\\quote{\\block(align: end){WORD}}\n${CONTENTS}}`,
        ],
        [
            '\\paginate{\\block(stroke: black){One.\n\nWO|RD\n\nThree.}}',
            equation,
            '\\paginate{\\block(stroke: black){One.\n\nWORD\n\n\\equation{}\n\nThree.}}',
        ],
    ];
    for (const [document, make, made] of cases) assert.equal(put(document, make), made);
});

test('a block stands in the innermost text that may hold it', () => {
    // In an item, a cell, a note and a frame; a table not in a cell, nor in a footnote.
    const cases: Case[] = [
        [
            '\\paginate{\\list{\\item{WO|RD}\\item{B}}}',
            figure,
            `\\paginate{\\list{\\item{WORD\n\n${FIGURE}}\\item{B}}}`,
        ],
        [
            '\\paginate{\\table{\\row{\\cell{WO|RD} | b}}}',
            equation,
            '\\paginate{\\table{\\row{\\cell{WORD\n\n\\equation{}} | b}}}',
        ],
        [
            '\\paginate{\\table{\\row{\\cell{WO|RD} | b}} More.\n\nTwo.}',
            table,
            `\\paginate{\\table{\\row{\\cell{WORD} | b}} More.\n\n${TABLE}\n\nTwo.}`,
        ],
        [
            '\\paginate{\\table{\\row{\\cell{\\quote{One.\n\nWO|RD}} | b}}}',
            table,
            `\\paginate{\\table{\\row{\\cell{\\quote{One.\n\nWORD}} | b}}\n\n${TABLE}\n\n\\blankline}`,
        ],
        [
            '\\paginate{One\\footnote{WO|RD} two.}',
            table,
            `\\paginate{One\\footnote{WORD} two.\n\n${TABLE}\n\n\\blankline}`,
        ],
        [
            '\\page(a){\\frame(b, x: 0in){WO|RD}}',
            contentsChanges,
            `\\page(a){\\frame(b, x: 0in){WORD\n${CONTENTS}}}`,
        ],
    ];
    for (const [document, make, made] of cases) assert.equal(put(document, make), made);
    for (const document of [
        '\\page(a){|\\frame(b){One}}',
        '\\document(size: a4)|\n\\paginate{One}',
    ])
        assert.throws(() => put(document, table), /Put the caret in text/);
});

test('two paragraphs stay two with a block on the blank line between them', () => {
    assert.equal(put('\\paginate{One.\n|\nTwo.}', table), `\\paginate{One.\n\n${TABLE}\n\nTwo.}`);
    assert.equal(put('\\paginate{One.\n|\nTwo.}', figure), `\\paginate{One.\n\n${FIGURE}\n\nTwo.}`);
});

test("a break stands in the caret's text where that is written on one line", () => {
    const page = (source: string, from: number, to: number) =>
        breakChanges(source, from, to, 'page').changes;
    assert.equal(
        put('\\frame(a, x: (1in + 2in)){One| two.}', page),
        '\\frame(a, x: (1in + 2in)){One\n\n\\break(page)\n\ntwo.}',
    );
    assert.equal(
        put('\\paginate{\\heading{A}\nOne| two.}', page),
        '\\paginate{\\heading{A}\nOne\n\n\\break(page)\n\ntwo.}',
    );
    for (const document of [
        '\\heading{A| b}',
        'A \\strong{b| c}\n\nd',
        'A\\footnote{b| c}',
        'A \\(b| c\\)',
    ])
        assert.throws(() => put(`\\paginate{${document}}`, page), /between paragraphs/);
});
