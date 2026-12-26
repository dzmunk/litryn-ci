import { test } from 'node:test';
import assert from 'node:assert/strict';
import {
    deleteColumnChanges,
    deleteRowChanges,
    deleteTableChanges,
    headerRowChanges,
    insertColumnChanges,
    insertRowChanges,
} from './table_source.ts';
import { nextCell, tableAt } from './table_read.ts';

type Change = { from: number; to: number; insert: string };
const apply = (source: string, changes: readonly Change[]) =>
    [...changes]
        .sort((a, b) => b.from - a.from)
        .reduce((s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to), source);

const T = 'A.\n\n\\table(header-rows: 1){\n  \\row{Item | Cost}\n  \\row{Stone | 40}\n}\n\nB.';
const at = (word: string) => T.indexOf(word);

test('a table is read row by row, its cells and columns', () => {
    const table = tableAt(T, at('Stone'), at('Stone'))!;
    assert.equal(table.rows.length, 2);
    assert.equal(table.columns, 2);
    assert.equal(table.headerRows, 1);
    assert.deepEqual(
        table.rows[1]!.cells.map((c) => T.slice(c.textFrom, c.textTo)),
        ['Stone', '40'],
    );
    assert.equal(tableAt(T, at('B.'), at('B.')), null);
});

test('a row of empty cells goes below or above, the caret in its first cell', () => {
    const below = insertRowChanges(T, at('Stone'), at('Stone'), true);
    const out = apply(T, below.changes);
    assert.equal(
        out,
        'A.\n\n\\table(header-rows: 1){\n  \\row{Item | Cost}\n  \\row{Stone | 40}\n  \\row{\\cell{} | \\cell{}}\n}\n\nB.',
    );
    assert.equal(out.slice(below.caret - 6, below.caret + 1), '\\cell{}');
    // Above the header row: a header row too.
    const above = insertRowChanges(T, at('Item'), at('Item'), false);
    assert.equal(
        apply(T, above.changes),
        'A.\n\n\\table(header-rows: 2){\n  \\row{\\cell{} | \\cell{}}\n  \\row{Item | Cost}\n  \\row{Stone | 40}\n}\n\nB.',
    );
    const shown = apply(T, above.changes);
    assert.equal(shown.slice(above.caret - 6, above.caret + 1), '\\cell{}');
});

test('a column goes left or right in every row, a spanning cell growing', () => {
    const right = insertColumnChanges(T, at('Item'), at('Item'), true);
    const out = apply(T, right.changes);
    assert.equal(
        out,
        'A.\n\n\\table(header-rows: 1){\n  \\row{Item | \\cell{} | Cost}\n  \\row{Stone | \\cell{} | 40}\n}\n\nB.',
    );
    assert.equal(out.slice(right.caret! - 6, right.caret! + 1), '\\cell{}');
    const left = insertColumnChanges(T, at('Cost'), at('Cost'), false);
    assert.equal(
        apply(T, left.changes),
        'A.\n\n\\table(header-rows: 1){\n  \\row{Item | \\cell{} | Cost}\n  \\row{Stone | \\cell{} | 40}\n}\n\nB.',
    );
    const first = insertColumnChanges(T, at('Item'), at('Item'), false);
    assert.equal(
        apply(T, first.changes),
        'A.\n\n\\table(header-rows: 1){\n  \\row{\\cell{} | Item | Cost}\n  \\row{\\cell{} | Stone | 40}\n}\n\nB.',
    );
    const last = insertColumnChanges(T, at('Cost'), at('Cost'), true);
    assert.equal(
        apply(T, last.changes),
        'A.\n\n\\table(header-rows: 1){\n  \\row{Item | Cost | \\cell{}}\n  \\row{Stone | 40 | \\cell{}}\n}\n\nB.',
    );
    const spanned = '\\table{\n  \\row{\\cell(span: 2){Wide}}\n  \\row{a | b}\n}';
    const grown = insertColumnChanges(
        spanned,
        spanned.indexOf('a |'),
        spanned.indexOf('a |'),
        true,
    );
    assert.equal(
        apply(spanned, grown.changes),
        '\\table{\n  \\row{\\cell(span: 3){Wide}}\n  \\row{a | \\cell{} | b}\n}',
    );
});

test('a row or a column is taken away; the only one is refused', () => {
    assert.equal(
        apply(T, deleteRowChanges(T, at('Stone'), at('Stone')).changes),
        'A.\n\n\\table(header-rows: 1){\n  \\row{Item | Cost}\n}\n\nB.',
    );
    // The header row taken away leaves no header row written.
    assert.equal(
        apply(T, deleteRowChanges(T, at('Item'), at('Item')).changes),
        'A.\n\n\\table{\n  \\row{Stone | 40}\n}\n\nB.',
    );
    assert.equal(
        apply(T, deleteColumnChanges(T, at('Item'), at('Item')).changes),
        'A.\n\n\\table(header-rows: 1){\n  \\row{Cost}\n  \\row{40}\n}\n\nB.',
    );
    assert.equal(
        apply(T, deleteColumnChanges(T, at('Cost'), at('Cost')).changes),
        'A.\n\n\\table(header-rows: 1){\n  \\row{Item}\n  \\row{Stone}\n}\n\nB.',
    );
    const one = '\\table{\n  \\row{Only}\n}';
    assert.throws(
        () => deleteRowChanges(one, one.indexOf('Only'), one.indexOf('Only')),
        /only row/,
    );
    assert.throws(
        () => deleteColumnChanges(one, one.indexOf('Only'), one.indexOf('Only')),
        /only column/,
    );
    const rowSpan = '\\table{\n  \\row{\\cell(row-span: 2){a} | b}\n  \\row{c}\n}';
    assert.throws(
        () => insertRowChanges(rowSpan, rowSpan.indexOf('b}'), rowSpan.indexOf('b}'), true),
        /spanning rows/,
    );
});

test('the header row is turned off and on, and the table taken away whole', () => {
    assert.equal(
        apply(T, headerRowChanges(T, at('Stone'), at('Stone')).changes),
        'A.\n\n\\table{\n  \\row{Item | Cost}\n  \\row{Stone | 40}\n}\n\nB.',
    );
    const plain = '\\table{\n  \\row{a}\n  \\row{bee}\n}';
    assert.equal(
        apply(plain, headerRowChanges(plain, plain.indexOf('bee'), plain.indexOf('bee')).changes),
        '\\table(header-rows: 1){\n  \\row{a}\n  \\row{bee}\n}',
    );
    const widths = '\\table(column-widths: [1in, 2in]){\n  \\row{a | b}\n}';
    assert.equal(
        apply(widths, headerRowChanges(widths, widths.indexOf('b}'), widths.indexOf('b}')).changes),
        '\\table(column-widths: [1in, 2in], header-rows: 1){\n  \\row{a | b}\n}',
    );
    assert.equal(apply(T, deleteTableChanges(T, at('40'), at('40')).changes), 'A.\n\n\nB.');
});

test('Tab goes from cell to cell across rows, a `\\cell` body and a bare cell alike', () => {
    const s = '\\table{\n  \\row{aa | \\cell(fill: red){bb}}\n  \\row{cc | dd}\n}';
    const next = nextCell(s, s.indexOf('aa'), s.indexOf('aa'), false)!;
    assert.equal(s.slice(next.from, next.to), 'bb');
    const wrapped = nextCell(s, s.indexOf('bb'), s.indexOf('bb'), false)!;
    assert.equal(s.slice(wrapped.from, wrapped.to), 'cc');
    assert.equal(nextCell(s, s.indexOf('dd'), s.indexOf('dd'), false), null);
    const back = nextCell(s, s.indexOf('cc'), s.indexOf('cc'), true)!;
    assert.equal(s.slice(back.from, back.to), 'bb');
});

/** Tables by their rows' cells, one of them WORD: what options read as a string, a group or a
 * literal group is text in a cell, and a bar that is escaped, in a command or in maths parts none. */
const TEXTS = [
    [
        ['3"', 'WORD', '6"', 'Oak'],
        ['4"', 'B', '8"', 'Ash'],
    ],
    [
        ['A (', 'WORD )', 'C'],
        ['one (', 'two )', 'three'],
    ],
    [
        ['A (', 'WORD )', 'C'],
        ['one', 'two', 'three'],
    ],
    [
        ['A "', 'WORD "', 'C'],
        ['one', 'two', 'three'],
    ],
    [
        ['a [[', 'WORD', 'b ]] c'],
        ['a \\| b', '\\\\', '\\{ \\}'],
    ],
    [
        ['\\strong{a | "b}', 'WORD', '\\link("c|d)"){(e | f}'],
        ['\\verb[=[ | ]] ]=]', '\\verb{a | {(}}', '\\(|x|\\)'],
    ],
    [
        ['H_{2 | 3}', '\\color(red) {WORD | "}', '\\cell(fill: red){a | b)}'],
        ['a -- b', 'c', '\\image("a|b.png", alt: [[|)]])'],
    ],
];

test('every cell of a table keeps its own text when a column or a row changes beside it', () => {
    for (const cells of TEXTS) {
        const written = (rows: string[][]) =>
            `\\paginate{\\table{${rows.map((row) => `\\row{${row.join(' | ')}}`).join('')}}}`;
        const source = written(cells),
            word = source.indexOf('WORD'),
            column = cells[0]!.findIndex((cell) => cell.includes('WORD'));
        const table = tableAt(source, word, word)!;
        assert.deepEqual(
            table.rows.map((row) => row.cells.map((c) => source.slice(c.from, c.to).trim())),
            cells,
        );
        assert.equal(
            apply(source, deleteColumnChanges(source, word, word).changes),
            written(cells.map((row) => row.toSpliced(column, 1))),
        );
        for (const right of [false, true])
            assert.equal(
                apply(source, insertColumnChanges(source, word, word, right).changes),
                written(cells.map((row) => row.toSpliced(column + (right ? 1 : 0), 0, '\\cell{}'))),
            );
        const empty = cells[0]!.map(() => '\\cell{}');
        assert.equal(
            apply(source, insertRowChanges(source, word, word, true).changes).replace('\n', ''),
            written(cells.toSpliced(1, 0, empty)),
        );
        assert.equal(
            apply(source, deleteRowChanges(source, word, word).changes),
            written(cells.toSpliced(0, 1)),
        );
        const next = nextCell(source, word, word, false)!,
            back = nextCell(source, word, word, true)!;
        assert.equal(cells[0]![column + 1]!.includes(source.slice(next.from, next.to)), true);
        assert.equal(source.slice(back.from, back.to), cells[0]![column - 1]);
    }
});

test('a comment in a table holds no row and no cell; a bar in a spanning cell parts none', () => {
    const s = `\\paginate{
\\table{ -- \\row{not | a | row}
  \\row{a
    -- one | two "
    | WORD | c}
  \\row{\\cell(span: 2, fill: red){6" | (} | z}
}}`;
    const at = s.indexOf('WORD');
    assert.equal(
        apply(s, deleteColumnChanges(s, at, at).changes),
        s.replace('WORD | ', '').replace('(span: 2, fill: red)', '(fill: red)'),
    );
});

test('a comment stands beside a `\\cell`, which is one with its span all the same', () => {
    const wide = ['\\cell(span: 2){Two}', '\n-- why\n\\cell(span: 2){Two}\n  -- so\n'];
    for (const cell of wide) {
        const s = `\\table(column-widths: [1fr, 2fr, 3fr]){\\row{${cell} | WORD}\\row{A | B | C}}`;
        assert.equal(
            edited(s, 'WORD', deleteColumnChanges),
            `\\table(column-widths: [1fr, 2fr]){\\row{${cell}}\\row{A | B}}`,
        );
        assert.equal(
            edited(s, 'WORD', column(true)),
            `\\table(column-widths: [1fr, 2fr, 3fr, 3fr]){\\row{${cell} | WORD | \\cell{}}\\row{A | B | C | \\cell{}}}`,
        );
        assert.equal(
            edited(s, 'B |', deleteColumnChanges),
            s.replace('1fr, 2fr', '1fr').replace('(span: 2)', '').replace('B | ', ''),
        );
        assert.equal(
            edited(s, 'B |', column(false)),
            s.replace('2fr', '2fr, 2fr').replace('span: 2', 'span: 3').replace('B', '\\cell{} | B'),
        );
    }
    // Tab selects a cell's text without the comments round it.
    const noted = '\\table{\\row{WORD | \n-- first\n text \n-- last\n}}';
    const next = nextCell(noted, noted.indexOf('WORD'), noted.indexOf('WORD'), false)!;
    assert.equal(noted.slice(next.from, next.to), 'text');
});

test('a `\\cell` beside other text does not tell its columns, so no column goes or comes', () => {
    for (const cell of ['one \\cell(span: 2){Two}', '\\cell{Two} two', '\\cell{One}\\cell{Two}'])
        for (const edit of [deleteColumnChanges, column(true), row(true), deleteRowChanges])
            assert.throws(
                () => edited(`\\table{\\row{${cell} | c}\\row{WORD | b | d}}`, 'WORD', edit),
                /other text beside its/,
            );
});

test('a row whose body is a literal group is one cell, bars and all', () => {
    const s = '\\table(column-widths: [1fr]){\\row[=[A | WORD | C]=]\\row(fill: red)[[D | E]]}';
    assert.equal(tableAt(s, s.indexOf('WORD'), s.indexOf('WORD'))!.columns, 1);
    assert.throws(() => edited(s, 'WORD', deleteColumnChanges), /only column/);
    assert.equal(
        edited(s, 'WORD', column(true)),
        '\\table(column-widths: [1fr, 1fr]){\\row{\\cell[=[A | WORD | C]=] | \\cell{}}\\row(fill: red){\\cell[[D | E]] | \\cell{}}}',
    );
    assert.equal(
        edited(s, 'WORD', column(false)),
        '\\table(column-widths: [1fr, 1fr]){\\row{\\cell{} | \\cell[=[A | WORD | C]=]}\\row(fill: red){\\cell{} | \\cell[[D | E]]}}',
    );
    for (const right of [false, true]) {
        const i = s.indexOf('WORD');
        const { changes, caret } = insertColumnChanges(s, i, i, right);
        const out = apply(s, changes);
        assert.equal(out.slice(caret! - 6, caret! + 1), '\\cell{}');
        assert.equal(out.indexOf('\\cell{}') < out.indexOf('WORD'), !right);
        assert.equal(caret! < out.indexOf('WORD'), !right);
    }
});

/** `source` with `edit` made at `word`, the changes as text. */
function edited(
    source: string,
    word: string,
    edit: (source: string, from: number, to: number) => { changes: Change[] },
) {
    const i = source.indexOf(word);
    assert.notEqual(i, -1);
    return apply(source, edit(source, i, i).changes);
}
const row = (below: boolean) => (s: string, from: number, to: number) =>
    insertRowChanges(s, from, to, below);
const column = (right: boolean) => (s: string, from: number, to: number) =>
    insertColumnChanges(s, from, to, right);

test("a column's width comes and goes with it", () => {
    const body = '{\\row{WORD | extra}\\row{one | two}}';
    const of = (widths: string) => `\\paginate{\\table(${widths}, header-rows: 1)${body}}`;
    const widths = (text: string) => /\((.*), header-rows/s.exec(text)![1];
    const list = of('column-widths: [1fr, 2fr]');
    assert.equal(
        edited(list, 'WORD', column(true)),
        '\\paginate{\\table(column-widths: [1fr, 1fr, 2fr], header-rows: 1){\\row{WORD | \\cell{} | extra}\\row{one | \\cell{} | two}}}',
    );
    assert.equal(widths(edited(list, 'extra', column(false))), 'column-widths: [1fr, 2fr, 2fr]');
    assert.equal(widths(edited(list, 'extra', column(true))), 'column-widths: [1fr, 2fr, 2fr]');
    assert.equal(widths(edited(list, 'WORD', deleteColumnChanges)), 'column-widths: [2fr]');
    assert.equal(widths(edited(list, 'extra', deleteColumnChanges)), 'column-widths: [1fr]');
    // Each comment keeps to its width.
    const noted = of('column-widths: [w * 2, -- the first\n  (3cm + 1mm), -- the second\n]');
    assert.equal(
        widths(edited(noted, 'WORD', column(true))),
        'column-widths: [w * 2, w * 2, -- the first\n  (3cm + 1mm), -- the second\n]',
    );
    assert.equal(
        widths(edited(noted, 'WORD', deleteColumnChanges)),
        'column-widths: [(3cm + 1mm), -- the second\n]',
    );
    assert.equal(
        widths(edited(noted, 'extra', deleteColumnChanges)),
        'column-widths: [w * 2, -- the first\n  , -- the second\n]',
    );
    // The width of a table of one column.
    assert.equal(
        edited('\\table(column-widths: 3cm){\\row{WORD}}', 'WORD', column(false)),
        '\\table(column-widths: [3cm, 3cm]){\\row{\\cell{} | WORD}}',
    );
    // A list by name may be other tables' too; rows do not touch it.
    for (const name of ['widths', 'house.widths', '\\widths(2)']) {
        const named = of(`column-widths: ${name}`);
        for (const edit of [column(true), column(false), deleteColumnChanges])
            assert.throws(
                () => edited(named, 'WORD', edit),
                (e: Error) => e.message.includes(`column widths from ${name},`),
            );
        assert.equal(widths(edited(named, 'one', deleteRowChanges)), `column-widths: ${name}`);
    }
});

test('the numbers of repeated rows follow the rows put in and taken away', () => {
    const T5 =
        '\\table(footer-rows: 1, header-rows: 2){\n\\row{H1}\n\\row{H2}\n\\row{B1}\n\\row{B2}\n\\row{F1}\n}';
    const options = (text: string) => /^\\table(.*)\{$/m.exec(text)![1];
    const cases: [string, Parameters<typeof edited>[2], string][] = [
        ['H1', row(false), '(footer-rows: 1, header-rows: 3)'],
        ['H1', row(true), '(footer-rows: 1, header-rows: 3)'],
        ['H2', row(false), '(footer-rows: 1, header-rows: 3)'],
        ['H2', row(true), '(footer-rows: 1, header-rows: 2)'],
        ['B1', row(false), '(footer-rows: 1, header-rows: 2)'],
        ['B2', row(true), '(footer-rows: 1, header-rows: 2)'],
        ['F1', row(false), '(footer-rows: 1, header-rows: 2)'],
        ['F1', row(true), '(footer-rows: 2, header-rows: 2)'],
        ['H1', deleteRowChanges, '(footer-rows: 1, header-rows: 1)'],
        ['B1', deleteRowChanges, '(footer-rows: 1, header-rows: 2)'],
        ['F1', deleteRowChanges, '(header-rows: 2)'],
        ['B1', headerRowChanges, '(footer-rows: 1)'],
    ];
    for (const [word, edit, expected] of cases)
        assert.equal(options(edited(T5, word, edit)), expected, `${word} ${expected}`);
    for (const written of ['header-rows: n', 'footer-rows: 1 + n'])
        assert.throws(
            () => edited(`\\table(${written}){\\row{WORD}\n\\row{b}}`, 'WORD', row(true)),
            (e: Error) => e.message.includes(written),
        );
});

test('an option of a cell comes and goes and the others stay as they are written', () => {
    const T2 =
        '\\table{\\row{\\cell(fill: \\tint(black, amount: 10%), span: 2, style: "a, b"){WORD}}\\row{c | d}}';
    assert.equal(
        edited(T2, 'd}', deleteColumnChanges),
        '\\table{\\row{\\cell(fill: \\tint(black, amount: 10%), style: "a, b"){WORD}}\\row{c}}',
    );
    assert.equal(
        edited(T2, 'c | d', column(true)),
        T2.replace('span: 2', 'span: 3').replace('c | d', 'c | \\cell{} | d'),
    );
    assert.equal(
        edited('\\table{\\row{\\cell(span: 2){WORD}}\\row{c | d}}', 'c | d', deleteColumnChanges),
        '\\table{\\row{\\cell{WORD}}\\row{d}}',
    );
    assert.throws(
        () => edited(T2.replace('span: 2', 'span: n'), 'c | d', deleteColumnChanges),
        /span: n/,
    );
});
