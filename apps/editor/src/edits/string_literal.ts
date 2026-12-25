// A string as a document writes it (LANGUAGE §12): in quotes, `"` and `\` escaped, a control
// character by its name or its code point.
const NAMED: Readonly<Record<string, string>> = { '\n': '\\n', '\t': '\\t' };

/** `text` as the document writes it. */
export const quoted = (text: string) =>
    `"${[...text]
        .map((c) =>
            c === '"' || c === '\\'
                ? `\\${c}`
                : c < ' ' || c === '\x7f'
                  ? (NAMED[c] ?? `\\u{${c.codePointAt(0)!.toString(16)}}`)
                  : c,
        )
        .join('')}"`;

/** The text of one string as written; null for any other value. */
export function unquoted(written: string): string | null {
    if (!/^"(?:[^"\\]|\\(?:["\\nt]|u\{0*[0-9a-f]{1,6}\}))*"$/i.test(written)) return null;
    try {
        return written
            .slice(1, -1)
            .replace(/\\(?:u\{([0-9a-f]+)\}|(.))/gi, (_, code: string | undefined, c: string) =>
                code ? String.fromCodePoint(parseInt(code, 16)) : ({ n: '\n', t: '\t' }[c] ?? c),
            );
    } catch {
        return null; // No character has that code point.
    }
}
