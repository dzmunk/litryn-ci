// The table holding the caret, read from the source as written (LANGUAGE "\table, \row, \cell"):
// its rows and cells, the caret's cell, and the next or previous cell found for Tab. The edits
// of a word processor's table commands (edits/table_source.ts) read it.
import { refusal } from '../messages/say.ts';

export interface WrittenCell {
    /** The cell's bytes between its separators, spaces included. */
    from: number;
    to: number;
    /** Its text as typed over: a bare cell's trimmed, a `\cell{…}`'s body. */
    textFrom: number;
    textTo: number;
    /** The columns it spans (`span:`), 1 unless written. */
    span: number;
    /** Where `span: N` is written in its options, when it is. */
    spanAt: { from: number; to: number } | null;
    /** The `\cell(…)` options' closing parenthesis, or -1 for a bare cell or one without options. */
    optionsClose: number;
    /** Its `\cell` command's start, or -1 for a bare cell. */
    command: number;
    /** It writes `row-span:`, which no row or column edit here keeps exact. */
    rowSpan: boolean;
}

interface WrittenRow {
    /** The call from its backslash to its closing brace. */
    from: number;
    to: number;
    bodyFrom: number;
    bodyTo: number;
    cells: WrittenCell[];
}

export interface WrittenTable {
    from: number;
    to: number;
    /** The options' parentheses, or -1 when none are written. */
    optionsOpen: number;
    optionsClose: number;
    rows: WrittenRow[];
    /** `header-rows:` as written, 0 when it is not. */
    headerRows: number;
    columns: number;
}

/** Where the bytes from `at` (a quote, a `[[` literal, a brace) end, or `at` itself. */
function skipQuoted(source: string, at: number) {
    if (source[at] === '"') {
        for (let i = at + 1; i < source.length; ++i) {
            if (source[i] === '\\') ++i;
            else if (source[i] === '"') return i;
        }
        return source.length;
    }
    if (source.startsWith('[[', at)) {
        const end = source.indexOf(']]', at + 2);
        return end < 0 ? source.length : end + 1;
    }
    return at;
}

/** The end of the group opened at `open` (`(` or `{`), escapes, quotes and literals kept; -1 if
 * none. */
function close(source: string, open: number) {
    const opener = source[open]!;
    const closer = opener === '(' ? ')' : '}';
    let depth = 0;
    for (let i = open; i < source.length; ++i) {
        const c = source[i];
        if (c === '\\') ++i;
        else if (c === '"' || source.startsWith('[[', i)) i = skipQuoted(source, i);
        else if (c === opener) ++depth;
        else if (c === closer && --depth === 0) return i;
    }
    return -1;
}

/** A call of `name` at `at`: its options' parentheses (or -1) and its body's braces; null when
 * the bytes there are no such call. */
function callAt(source: string, at: number, name: string) {
    const head = new RegExp(`\\\\${name}(?![A-Za-z0-9-])\\s*`, 'y');
    head.lastIndex = at;
    if (!head.exec(source)) return null;
    let i = head.lastIndex;
    let optionsOpen = -1,
        optionsClose = -1;
    if (source[i] === '(') {
        optionsOpen = i;
        optionsClose = close(source, i);
        if (optionsClose < 0) return null;
        i = optionsClose + 1;
        while (source[i] === ' ' || source[i] === '\t') ++i;
    }
    if (source[i] !== '{') return null;
    const bodyClose = close(source, i);
    if (bodyClose < 0) return null;
    return { optionsOpen, optionsClose, bodyOpen: i, bodyClose };
}

/** An option `name: value` in the options `open`–`close`: its value as written and where the
 * whole `name: value` stands; null when it is not written. */
export function option(source: string, open: number, close: number, name: string) {
    if (open < 0) return null;
    const inner = source.slice(open + 1, close);
    const found = new RegExp(`(^|,)\\s*(${name}\\s*:\\s*([^,]*?))\\s*(?=,|$)`).exec(inner);
    if (!found) return null;
    const from = open + 1 + found.index + found[0].indexOf(found[2]!);
    return { value: found[3]!.trim(), from, to: from + found[2]!.length };
}

/** The cells of a row's body `from`–`to`, split at its top-level `|`s. */
function cellsOf(source: string, from: number, to: number): WrittenCell[] {
    const cells: WrittenCell[] = [];
    let start = from,
        depth = 0;
    const finish = (end: number) => {
        let a = start,
            b = end;
        while (a < b && /\s/.test(source[a]!)) ++a;
        while (b > a && /\s/.test(source[b - 1]!)) --b;
        const call = a < b ? callAt(source, a, 'cell') : null;
        if (call && call.bodyClose === b - 1) {
            const span = option(source, call.optionsOpen, call.optionsClose, 'span');
            cells.push({
                from: start,
                to: end,
                textFrom: call.bodyOpen + 1,
                textTo: call.bodyClose,
                span: span ? Number(span.value) || 1 : 1,
                spanAt: span ? { from: span.from, to: span.to } : null,
                optionsClose: call.optionsClose,
                command: a,
                rowSpan: !!option(source, call.optionsOpen, call.optionsClose, 'row-span'),
            });
        } else
            cells.push({
                from: start,
                to: end,
                textFrom: a,
                textTo: b,
                span: 1,
                spanAt: null,
                optionsClose: -1,
                command: -1,
                rowSpan: false,
            });
        start = end + 1;
    };
    for (let i = from; i < to; ++i) {
        const c = source[i];
        if (c === '\\') ++i;
        else if (c === '"' || source.startsWith('[[', i)) i = skipQuoted(source, i);
        else if (c === '{' || c === '(') ++depth;
        else if (c === '}' || c === ')') --depth;
        else if (c === '|' && depth === 0) finish(i);
    }
    finish(to);
    return cells;
}

/** The innermost `\table` whose body holds `from`–`to`, read whole; null when none does. */
export function tableAt(source: string, from: number, to: number): WrittenTable | null {
    let found: WrittenTable | null = null;
    for (const m of source.matchAll(/\\table(?![A-Za-z0-9-])/g)) {
        const at = m.index;
        if (at > from) break;
        if (at > 0 && source[at - 1] === '\\') continue;
        const call = callAt(source, at, 'table');
        if (!call || from <= call.bodyOpen || to > call.bodyClose) continue;
        const rows: WrittenRow[] = [];
        for (const r of source
            .slice(call.bodyOpen, call.bodyClose)
            .matchAll(/\\row(?![A-Za-z0-9-])/g)) {
            const rowAt = call.bodyOpen + r.index;
            if (rows.length && rowAt < rows.at(-1)!.to) continue;
            const row = callAt(source, rowAt, 'row');
            if (!row) continue;
            rows.push({
                from: rowAt,
                to: row.bodyClose + 1,
                bodyFrom: row.bodyOpen + 1,
                bodyTo: row.bodyClose,
                cells: cellsOf(source, row.bodyOpen + 1, row.bodyClose),
            });
        }
        if (!rows.length) continue;
        const header = option(source, call.optionsOpen, call.optionsClose, 'header-rows');
        found = {
            from: at,
            to: call.bodyClose + 1,
            optionsOpen: call.optionsOpen,
            optionsClose: call.optionsClose,
            rows,
            headerRows: header ? Number(header.value) || 0 : 0,
            columns: Math.max(...rows.map((row) => row.cells.reduce((n, c) => n + c.span, 0))),
        };
    }
    return found;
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
