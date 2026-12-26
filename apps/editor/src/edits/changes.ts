// The changes of one edit of the source as a list: where a place stands after them, and the line
// ends that part what they write from the text beside it.

export interface Change {
    from: number;
    to: number;
    insert: string;
}

/** `at`, a place in the source before `changes`, where it stands after them; what is put in right
 * there comes after it. */
export const mapped = (changes: readonly Change[], at: number) =>
    changes
        .filter((c) => c.to <= at && c.from < at)
        .reduce((n, c) => n + c.insert.length - (c.to - c.from), at);

/** The line ends missing before and after what is written in place of `from`–`to` in `body`, so that
 * `apart` of them part it from the text on each side: none where the body has no text there. */
export function parted(
    source: string,
    body: { from: number; to: number },
    from: number,
    to: number,
    apart = 2,
) {
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const above = source.slice(body.from, from),
        below = source.slice(to, body.to);
    const missing = (text: string, spaces: string) =>
        text.trim() && eol.repeat(Math.max(0, apart + 1 - spaces.split(/\r\n|\r|\n/).length));
    return {
        before: missing(above, above.slice(above.trimEnd().length)),
        after: missing(below, below.slice(0, below.length - below.trimStart().length)),
    };
}
