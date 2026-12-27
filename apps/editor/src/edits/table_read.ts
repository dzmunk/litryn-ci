// The table holding the caret, read from the source as written (LANGUAGE "\table, \row, \cell"):
// its rows and cells, the caret's cell, and the next or previous cell found for Tab. The edits
// of a word processor's table commands (edits/table_source.ts) read it.
import { refusal } from '../messages/say.ts';
import {
    around,
    commandAt,
    commandsIn,
    commentAt,
    entries,
    past,
    type Written,
} from './written.ts';

interface WrittenCell {
    /** The cell's bytes between its separators, the spaces and comments round it included. */
    from: number;
    to: number;
    /** Its text as typed over: a bare cell's without those round it, a `\cell{…}`'s body. */
    textFrom: number;
    textTo: number;
    /** The columns it spans (`span:`), 1 unless written. */
    span: number;
    /** Its `\cell`, or null for a bare cell. */
    call: Written | null;
    /** A `\cell` stands beside other text in it, which the language refuses. */
    mixed: boolean;
}

interface WrittenRow extends Written {
    cells: WrittenCell[];
}

export interface WrittenTable extends Written {
    rows: WrittenRow[];
    /** `header-rows:` and `footer-rows:` as written, 0 when they are not. */
    headerRows: number;
    footerRows: number;
    columns: number;
}

/** The option `name` of `call`: its value as written and where it stands; null when it is not
 * written. */
export function option(source: string, call: Written, name: string) {
    const found = entries(source, call.open, call.close).find((entry) => entry.name === name);
    return found ? { ...found, text: source.slice(found.value, found.to) } : null;
}

const count = (source: string, call: Written, name: string) =>
    Number(option(source, call, name)?.text) || 0;

/** The cell between the separators at `from` and `to`: its text, or one `\cell`, with only spaces
 * and comments round it. */
function cellOf(source: string, from: number, to: number): WrittenCell {
    let textFrom = to,
        textTo = to,
        call: Written | null = null;
    for (let i = from, end = from; i < to; i = end) {
        const space = /\s/.test(source[i]!);
        end = space ? i + 1 : past(source, i);
        if (space || commentAt(source, i, false)) continue;
        textFrom = Math.min(textFrom, i);
        textTo = end;
        const inner = commandAt(source, i);
        if (inner?.name === 'cell') call = inner;
    }
    while (textTo > textFrom && /\s/.test(source[textTo - 1]!)) --textTo;
    const mixed = !!call && (call.from !== textFrom || call.to !== textTo);
    if (!call || mixed || call.bodyFrom < 0)
        return { from, to, textFrom, textTo, span: 1, call: null, mixed };
    const span = count(source, call, 'span') || 1;
    return { from, to, textFrom: call.bodyFrom, textTo: call.bodyTo, span, call, mixed };
}

/** The cells of a row, parted by the `|`s written directly in its body: one in a command, in
 * braces, in maths or in a comment, and an escaped `\|`, is text, and all of a literal group is one
 * cell's. */
function cellsOf(source: string, row: Written) {
    if (row.group) {
        const { bodyFrom: from, bodyTo: to } = row;
        return [{ from, to, textFrom: from, textTo: to, span: 1, call: null, mixed: false }];
    }
    const cells: WrittenCell[] = [];
    let start = row.bodyFrom;
    for (let i = start; i < row.bodyTo; i = past(source, i))
        if (source[i] === '|') {
            cells.push(cellOf(source, start, i));
            start = i + 1;
        }
    cells.push(cellOf(source, start, row.bodyTo));
    return cells;
}

/** The innermost `\table` whose body holds `from`–`to`, read whole; null when none does. */
export function tableAt(source: string, from: number, to: number): WrittenTable | null {
    const call = around(source, from, to).findLast((c) => c.name === 'table');
    if (!call) return null;
    const rows = commandsIn(source, call)
        .filter((c) => c.name === 'row' && c.bodyFrom >= 0)
        .map((c) => ({ ...c, cells: cellsOf(source, c) }));
    if (!rows.length) return null;
    return {
        ...call,
        rows,
        headerRows: count(source, call, 'header-rows'),
        footerRows: count(source, call, 'footer-rows'),
        columns: Math.max(...rows.map((row) => row.cells.reduce((n, c) => n + c.span, 0))),
    };
}

/** The table, row and cell the caret stands in; refused when it stands in none. */
export function cellAt(source: string, from: number, to: number) {
    const table = tableAt(source, from, to);
    if (!table) throw refusal('edits.table-caret');
    const row = table.rows.findIndex((r) => from >= r.bodyFrom && to <= r.bodyTo);
    if (row < 0) throw refusal('edits.table-caret');
    const cells = table.rows[row]!.cells;
    const cell = cells.findIndex((c) => from >= c.from && from <= c.to);
    if (cell < 0) throw refusal('edits.table-caret');
    const column = cells.slice(0, cell).reduce((n, c) => n + c.span, 0);
    return { table, row, cell, column };
}

/** The text of the cell after the caret's (`back`: before it), in reading order across rows, as
 * Tab selects it; null when the caret's is the last (first). */
export function nextCell(source: string, from: number, to: number, back: boolean) {
    const { table, row, cell } = cellAt(source, from, to);
    const order = table.rows.flatMap((r) => r.cells);
    const at = order.indexOf(table.rows[row]!.cells[cell]!) + (back ? -1 : 1);
    const next = order[at];
    return next ? { from: next.textFrom, to: next.textTo } : null;
}
