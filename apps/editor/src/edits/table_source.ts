// The edits a word processor's table commands make on the table holding the caret
// (edits/table_read.ts reads it): a row or a column inserted or deleted, the first row made a
// header row or an ordinary one, the table deleted. Each is one edit of the table's exact bytes;
// what no edit can keep exact (a cell spanning rows, a table whose rows hold no cells) is refused
// with the reason.
import { refusal } from '../messages/say.ts';
import { cellAt, option, tableAt, type WrittenCell, type WrittenTable } from './table_read.ts';

type Change = { from: number; to: number; insert: string };

/** `at`, a place in the source before `changes`, where it stands after them. */
function mapped(changes: readonly Change[], at: number) {
    return changes
        .filter((c) => c.to <= at && c.from < at)
        .reduce((n, c) => n + c.insert.length - (c.to - c.from), at);
}

/** The caret's table, row and cell for an edit of rows or columns: one with a cell spanning rows
 * is refused, its rows' cells not being where their columns are. */
function editable(source: string, from: number, to: number) {
    const found = cellAt(source, from, to);
    if (found.table.rows.some((r) => r.cells.some((c) => c.rowSpan)))
        throw refusal('edits.table-row-span');
    return found;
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
    // A row put above the header rows is a header row too.
    if (!below && row < table.headerRows)
        changes.unshift(...headerChanges(source, table, table.headerRows + 1));
    return { changes, caret: mapped(changes, place) + inFirstEmpty(0, insert) };
}

/** A cell's `span:` written as `span` (1 unwritten). */
function spanChange(source: string, cell: WrittenCell, span: number): Change {
    if (cell.spanAt) {
        if (span > 1)
            return { from: cell.spanAt.from, to: cell.spanAt.to, insert: `span: ${span}` };
        // `span: 1` taken away, its comma with it; the parentheses too if nothing else is written.
        const open = source.lastIndexOf('(', cell.spanAt.from);
        const inner = source.slice(open + 1, cell.optionsClose);
        const rest = inner
            .split(',')
            .map((s) => s.trim())
            .filter((s) => s && !/^span\s*:/.test(s));
        return {
            from: open,
            to: cell.optionsClose + 1,
            insert: rest.length ? `(${rest.join(', ')})` : '',
        };
    }
    if (cell.command >= 0) {
        const name = cell.command + '\\cell'.length;
        if (cell.optionsClose >= 0)
            return { from: cell.optionsClose, to: cell.optionsClose, insert: `, span: ${span}` };
        return { from: name, to: name, insert: `(span: ${span})` };
    }
    const text = source.slice(cell.textFrom, cell.textTo);
    return { from: cell.textFrom, to: cell.textTo, insert: `\\cell(span: ${span}){${text}}` };
}

/** An empty column left or right of the caret's, in every row: a cell spanning the place grows
 * by one column. The caret in the caret's row's new cell. */
export function insertColumnChanges(source: string, from: number, to: number, right: boolean) {
    const { table, row: caretRow, cell: caretCell, column } = editable(source, from, to);
    const place = right ? column + table.rows[caretRow]!.cells[caretCell]!.span : column;
    const changes: Change[] = [];
    let anchor = -1,
        offset = 0;
    table.rows.forEach((row, r) => {
        let start = 0;
        for (const [i, cell] of row.cells.entries()) {
            const end = start + cell.span;
            const last = i === row.cells.length - 1;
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
                changes.push(spanChange(source, cell, cell.span + 1));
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
    if (row < table.headerRows)
        changes.unshift(...headerChanges(source, table, table.headerRows - 1));
    const next = table.rows[row + 1] ?? table.rows[row - 1]!;
    const caret = next.cells[0]!.textFrom;
    return { changes, caret: mapped(changes, caret) };
}

/** The caret's column taken away from every row: a cell spanning it narrows by one. The table's
 * only column is refused. */
export function deleteColumnChanges(source: string, from: number, to: number) {
    const { table, column } = editable(source, from, to);
    if (table.columns < 2) throw refusal('edits.table-last-column');
    const changes: Change[] = [];
    for (const row of table.rows) {
        let start = 0;
        for (const [i, cell] of row.cells.entries()) {
            const end = start + cell.span;
            if (column >= start && column < end) {
                if (cell.span > 1) changes.push(spanChange(source, cell, cell.span - 1));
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

/** `header-rows:` written as `count` (0 unwritten). */
function headerChanges(source: string, table: WrittenTable, count: number): Change[] {
    const written = option(source, table.optionsOpen, table.optionsClose, 'header-rows');
    if (written) {
        if (count > 0)
            return [{ from: written.from, to: written.to, insert: `header-rows: ${count}` }];
        const inner = source.slice(table.optionsOpen + 1, table.optionsClose);
        const rest = inner
            .split(',')
            .map((s) => s.trim())
            .filter((s) => s && !/^header-rows\s*:/.test(s));
        return [
            {
                from: table.optionsOpen,
                to: table.optionsClose + 1,
                insert: rest.length ? `(${rest.join(', ')})` : '',
            },
        ];
    }
    if (count <= 0) return [];
    if (table.optionsOpen >= 0)
        return [
            {
                from: table.optionsClose,
                to: table.optionsClose,
                insert: `${source.slice(table.optionsOpen + 1, table.optionsClose).trim() ? ', ' : ''}header-rows: ${count}`,
            },
        ];
    const name = table.from + '\\table'.length;
    return [{ from: name, to: name, insert: `(header-rows: ${count})` }];
}

/** The first row made a header row, repeated where the table breaks, or an ordinary row again. */
export function headerRowChanges(source: string, from: number, to: number) {
    const { table } = cellAt(source, from, to);
    const changes = headerChanges(source, table, table.headerRows > 0 ? 0 : 1);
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
