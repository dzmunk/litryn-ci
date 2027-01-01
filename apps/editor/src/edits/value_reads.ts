// The shared values a written value reads (LANGUAGE §5, PUBLISHING "Shared values"): the names a
// `\let` declares, found outside strings and numbers' units; and whether a typed value is an
// expression a field may be bound as.

/** A value as written that no fixed value replaces: a number with its unit, a string, a colour
 * or a record. A word may name a shared value, so it is asked about. */
const LITERAL =
    /^\s*(?:[-+]?\d+(?:\.\d+)?\s*[A-Za-z%]*|"(?:[^"\\]|\\.)*"|#[0-9A-Fa-f]+|\((?=[\s\S]*:)[\s\S]*)\s*$/;

/** Whether a value as written may compute: anything but a literal, whose given value is asked. */
export const expression = (written: string) => !LITERAL.test(written);

/** A name not inside a number's unit (`12pt`) or another name. */
const NAME = /(?<![A-Za-z0-9_.-])[A-Za-z_][A-Za-z0-9_-]*/g;

/** The declared values `written` reads: each name outside its strings that a `\let` declares. */
export function readsValues(written: string, ids: ReadonlySet<string>) {
    const code = written.replace(/"(?:[^"\\]|\\.)*"/g, ' ');
    return [...new Set((code.match(NAME) ?? []).filter((name) => ids.has(name)))];
}

/** Whether `typed` is an expression a field may be written as: names, numbers with units,
 * arithmetic and balanced parentheses, reading at least one of `ids`. */
export function bindsValues(typed: string, ids: ReadonlySet<string>) {
    if (!/^[A-Za-z0-9_.\-+*/% ()]+$/.test(typed)) return false;
    let depth = 0;
    for (const c of typed) if ((depth += c === '(' ? 1 : c === ')' ? -1 : 0) < 0) return false;
    return depth === 0 && readsValues(typed, ids).length > 0;
}
