// The edits a word processor's table commands make on the table holding the caret
// (edits/table_read.ts reads it): a row or a column inserted or deleted, with the numbers of repeated
// rows and the columns' widths, the first row made a header row or an ordinary one, the table
// deleted. Each is one edit of the table's exact bytes; what no edit can keep exact (a cell spanning
// rows, a table whose rows hold no cells, widths other tables may use) is refused with the reason.
import { refusal } from '../messages/say.ts';
import { mapped, type Change } from './changes.ts';
import { cellAt, option, tableAt, type WrittenTable } from './table_read.ts';
import { entries, type Entry, type Written } from './written.ts';

/** The caret's table, row and cell for an edit of rows or columns. One whose cells do not tell their
 * columns, or whose repeated rows are not told, is refused: a cell spans rows, a `\cell` stands
 * beside other text, or a number is given by a name. */
function editable(source: string, from: number, to: number) {
    const found = cellAt(source, from, to);
    const written = found.table.rows.flatMap((r) => r.cells);
    if (written.some((c) => c.mixed)) throw refusal('edits.table-cell-beside');
    const cells = written.flatMap((c) => c.call ?? []);
    if (cells.some((c) => option(source, c, 'row-span'))) throw refusal('edits.table-row-span');
    const numbers = [
        option(source, found.table, 'header-rows'),
        option(source, found.table, 'footer-rows'),
        ...cells.map((c) => option(source, c, 'span')),
    ];
    const named = numbers.find((n) => n && !/^\d+$/.test(n.text));
    if (named) throw refusal('edits.table-number', { written: source.slice(named.from, named.to) });
    return found;
}

/** The `k`th of a list's items or a command's options taken away with the comma that parts it from
 * the next, or from the one before where no comment stands between them (a list may end in one). */
function without(source: string, all: readonly Entry[], k: number): Change {
    const { from, to } = all[k]!;
    const next = all[k + 1],
        before = all[k - 1];
    if (next) return { from, to: next.from, insert: '' };
    const parted = before && /^\s*,\s*$/.test(source.slice(before.to, from));
    return { from: parted ? before.to : from, to, insert: '' };
}

/** The option `name` of `call` written as `value`, or taken away where that is ''. */
function optionChange(source: string, call: Written, name: string, value: string): Change[] {
    const { open, close } = call;
    const all = entries(source, open, close);
    const k = all.findIndex((o) => o.name === name);
    if (k >= 0 && value) return [{ from: all[k]!.value, to: all[k]!.to, insert: value }];
    if (k >= 0 && all.length > 1) return [without(source, all, k)];
    if (k >= 0) return [{ from: open, to: close + 1, insert: '' }];
    if (!value) return [];
    const written = `${name}: ${value}`,
        last = all.at(-1),
        end = call.from + 1 + call.name.length;
    if (last) return [{ from: last.to, to: last.to, insert: `, ${written}` }];
    if (open >= 0) return [{ from: open + 1, to: open + 1, insert: written }];
    return [{ from: end, to: end, insert: `(${written})` }];
}

/** The items of the table's `column-widths:`, a width for each column in order, none where it is
 * not written; `list` is false where one stands alone. Given by a name, which other tables may
 * use, it is refused. */
function widths(source: string, table: WrittenTable) {
    const written = option(source, table, 'column-widths');
    if (!written) return { list: true, items: [] };
    const { text, value: from, to } = written;
    if (/^[A-Za-z\\]/.test(text)) throw refusal('edits.table-widths', { name: text });
    return text.startsWith('[')
        ? { list: true, items: entries(source, from, to - 1) }
        : { list: false, items: [{ ...written, from }] };
}

/** The width of a column put in beside `column`: as wide as that one. */
function widthInserted(source: string, table: WrittenTable, column: number): Change[] {
    const { list, items } = widths(source, table);
    const beside = items[column];
    if (!beside) return [];
    const { from, to } = beside;
    const width = `, ${source.slice(from, to)}`;
    if (list) return [{ from: to, to, insert: width }];
    return [
        { from, to: from, insert: '[' },
        { from: to, to, insert: `${width}]` },
    ];
}

const EMPTY = '\\cell{}';
const eolOf = (source: string) => (source.includes('\r\n') ? '\r\n' : '\n');
/** The spaces a row's line starts with. */
function indentOf(source: string, at: number) {
    const start = source.lastIndexOf('\n', at - 1) + 1;
    return /^[ \t]*/.exec(source.slice(start, at))![0];
}
/** Inside the first empty cell of `text` written at `at`. */
const inFirstEmpty = (at: number, text: string) => at + text.indexOf(EMPTY) + EMPTY.length - 1;
const skipSpaces = (source: string, at: number) => {
    while (at < source.length && /[ \t]/.test(source[at]!)) ++at;
    return at;
};
const backSpaces = (source: string, at: number) => {
    while (at > 0 && /[ \t]/.test(source[at - 1]!)) --at;
    return at;
};

/** A row of empty cells above or below the caret's, as many columns as the table has; the caret
 * in its first cell. */
export function insertRowChanges(source: string, from: number, to: number, below: boolean) {
    const { table, row } = editable(source, from, to);
    const at = table.rows[row]!;
    const eol = eolOf(source);
    const indent = indentOf(source, at.from);
    const written = `\\row{${Array(table.columns).fill(EMPTY).join(' | ')}}`;
    const insert = below ? eol + indent + written : written + eol + indent;
    const place = below ? at.to : at.from;
    const changes: Change[] = [{ from: place, to: place, insert }];
    // One put above or among the header rows is a header row too, and one among or below the
    // footer rows a footer row.
    const { headerRows, footerRows } = table;
    const index = below ? row + 1 : row;
    if (index < headerRows)
        changes.unshift(...optionChange(source, table, 'header-rows', `${headerRows + 1}`));
    else if (index > table.rows.length - footerRows)
        changes.unshift(...optionChange(source, table, 'footer-rows', `${footerRows + 1}`));
    return { changes, caret: mapped(changes, place) + inFirstEmpty(0, insert) };
}

/** An empty cell put before or after the one of a row whose body is a literal group: that one becomes
 * a `\cell` of the same group, whose bars are its text still. */
function besideLiteral(row: Written, after: boolean): Change[] {
    const from = row.close < 0 ? row.from + 1 + row.name.length : row.close + 1;
    return [
        { from, to: from, insert: after ? '{\\cell' : `{${EMPTY} | \\cell` },
        { from: row.to, to: row.to, insert: after ? ` | ${EMPTY}}` : '}' },
    ];
}

/** A number of rows or columns as its option has it: '' for `unwritten` of them. */
const counted = (count: number, unwritten = 0) => (count > unwritten ? `${count}` : '');

/** An empty column left or right of the caret's, in every row: a cell spanning the place grows
 * by one column. The caret in the caret's row's new cell. */
export function insertColumnChanges(source: string, from: number, to: number, right: boolean) {
    const { table, row: caretRow, cell: caretCell, column } = editable(source, from, to);
    const place = right ? column + table.rows[caretRow]!.cells[caretCell]!.span : column;
    const changes = widthInserted(source, table, right ? place - 1 : place);
    let anchor = -1,
        offset = 0;
    table.rows.forEach((row, r) => {
        let start = 0;
        for (const [i, cell] of row.cells.entries()) {
            const end = start + cell.span;
            const last = i === row.cells.length - 1;
            if (row.group && place <= end) {
                const beside = besideLiteral(row, place > 0);
                changes.push(...beside);
                const { from: at, insert } = beside[place]!;
                if (r === caretRow) [anchor, offset] = [at, inFirstEmpty(0, insert)];
                return;
            }
            if (place === start || (last && place === end)) {
                const after = place === end && place !== start;
                const at = after
                    ? cell.to
                    : start === 0
                      ? skipSpaces(source, cell.from)
                      : cell.from;
                const insert = after ? ` | ${EMPTY}` : start === 0 ? `${EMPTY} | ` : ` ${EMPTY} |`;
                changes.push({ from: at, to: at, insert });
                if (r === caretRow) [anchor, offset] = [at, inFirstEmpty(0, insert)];
                return;
            }
            if (place > start && place < end) {
                changes.push(...optionChange(source, cell.call!, 'span', `${cell.span + 1}`));
                if (r === caretRow) [anchor, offset] = [cell.textFrom, 0];
                return;
            }
            start = end;
        }
    });
    changes.sort((a, b) => a.from - b.from);
    return { changes, caret: anchor < 0 ? undefined : mapped(changes, anchor) + offset };
}

/** The caret's row taken away with its line; the table's only row is refused (Delete Table
 * takes the table). The caret goes to the row that takes its place. */
export function deleteRowChanges(source: string, from: number, to: number) {
    const { table, row } = editable(source, from, to);
    if (table.rows.length < 2) throw refusal('edits.table-last-row');
    const at = table.rows[row]!;
    const lineStart = source.lastIndexOf('\n', at.from - 1) + 1;
    const ownLine = source.slice(lineStart, at.from).trim() === '';
    let end = at.to;
    if (ownLine && source[end] === '\r') ++end;
    if (ownLine && source[end] === '\n') ++end;
    const changes: Change[] = [{ from: ownLine ? lineStart : at.from, to: end, insert: '' }];
    const { headerRows, footerRows } = table;
    if (row < headerRows)
        changes.unshift(...optionChange(source, table, 'header-rows', counted(headerRows - 1)));
    else if (row >= table.rows.length - footerRows)
        changes.unshift(...optionChange(source, table, 'footer-rows', counted(footerRows - 1)));
    const next = table.rows[row + 1] ?? table.rows[row - 1]!;
    const caret = next.cells[0]!.textFrom;
    return { changes, caret: mapped(changes, caret) };
}

/** The caret's column taken away from every row: a cell spanning it narrows by one. The table's
 * only column is refused. */
export function deleteColumnChanges(source: string, from: number, to: number) {
    const { table, column } = editable(source, from, to);
    if (table.columns < 2) throw refusal('edits.table-last-column');
    const { items } = widths(source, table);
    const changes: Change[] = items[column] ? [without(source, items, column)] : [];
    for (const row of table.rows) {
        let start = 0;
        for (const [i, cell] of row.cells.entries()) {
            const end = start + cell.span;
            if (column >= start && column < end) {
                if (cell.span > 1)
                    changes.push(
                        ...optionChange(source, cell.call!, 'span', counted(cell.span - 1, 1)),
                    );
                else if (row.cells.length < 2) throw refusal('edits.table-last-column');
                else if (i < row.cells.length - 1)
                    // The cell and the separator after it, up to the next cell's text.
                    changes.push({
                        from: skipSpaces(source, cell.from),
                        to: skipSpaces(source, row.cells[i + 1]!.from),
                        insert: '',
                    });
                // The last: the separator before it with it.
                else
                    changes.push({
                        from: backSpaces(source, row.cells[i - 1]!.to),
                        to: cell.to,
                        insert: '',
                    });
                break;
            }
            start = end;
        }
    }
    changes.sort((a, b) => a.from - b.from);
    return { changes, caret: undefined };
}

/** The first row made a header row, repeated where the table breaks, or an ordinary row again. */
export function headerRowChanges(source: string, from: number, to: number) {
    const { table } = cellAt(source, from, to);
    const header = option(source, table, 'header-rows');
    const changes = optionChange(
        source,
        table,
        'header-rows',
        header && header.text !== '0' ? '' : '1',
    );
    return { changes, caret: mapped(changes, from) };
}

/** The caret's table taken away with its line. */
export function deleteTableChanges(source: string, from: number, to: number) {
    const table = tableAt(source, from, to);
    if (!table) throw refusal('edits.table-caret');
    let end = table.to;
    if (source[end] === '\r') ++end;
    if (source[end] === '\n') ++end;
    return { changes: [{ from: table.from, to: end, insert: '' }], caret: table.from };
}
