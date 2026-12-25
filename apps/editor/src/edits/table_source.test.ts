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
