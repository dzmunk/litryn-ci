// Where a group written in the source ends.

/** The end of the group opening at `at` (`(`, `[` or `{`), past its closer; strings and escapes
 * are skipped. -1 when it does not close. */
export function groupEnd(text: string, at: number): number {
    const closers: string[] = [];
    let quoted = false;
    for (let i = at; i < text.length; ++i) {
        const c = text[i]!;
        if (c === '\\') {
            ++i;
            continue;
        }
        if (quoted) {
            if (c === '"') quoted = false;
            continue;
        }
        if (c === '"' && closers.at(-1) !== '}') quoted = true;
        else if (c === '(') closers.push(')');
        else if (c === '[') closers.push(']');
        else if (c === '{') closers.push('}');
        else if (c === closers.at(-1)) {
            closers.pop();
            if (!closers.length) return i + 1;
        }
    }
    return -1;
}
