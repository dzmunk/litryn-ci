// Native \verb and \verbatim need no document setup. A selection inside one line
// becomes inline \verb; whole selected lines become a \verbatim on its own lines.
// The text is never escaped: a braced body is used when its braces balance, since
// inside one braces only nest; otherwise a literal group whose level is the smallest
// one whose closer cannot occur inside it. One CodeMirror transaction on the source queue.
// Explicit extension: the tests load this module in Node directly.
import { refusal } from '../messages/say.ts';

function closer(level: number) {
    return `]${'='.repeat(level)}]`;
}

// The first same-level closer must be the appended one.
function literalLevel(payload: string, tail: string) {
    for (let level = 0; ; ++level) {
        const close = closer(level);
        if ((payload + tail + close).indexOf(close) === payload.length + tail.length) return level;
    }
}

function balanced(text: string) {
    let depth = 0;
    for (const c of text) {
        if (c === '{') ++depth;
        else if (c === '}' && --depth < 0) return false;
    }
    return depth === 0;
}

export function codeChanges(source: string, from: number, to: number) {
    if (from < 0 || to < from || to > source.length) throw Error('Invalid source code selection.');
    if (from === to) throw refusal('edits.code-select');
    const text = source.slice(from, to);
    if (!/[\r\n]/.test(text)) {
        if (balanced(text)) return [{ from, to, insert: `\\verb{${text}}` }];
        const open = '='.repeat(literalLevel(text, ''));
        return [{ from, to, insert: `\\verb[${open}[${text}]${open}]` }];
    }
    const lineStart = source.lastIndexOf('\n', from - 1) + 1;
    let end = to;
    if (end > from && source[end - 1] === '\n') --end;
    if (end > from && source[end - 1] === '\r') --end;
    const lineEnd = /[\r\n]/.test(source[end] ?? '\n');
    if (from !== lineStart || !lineEnd) throw refusal('edits.listing-lines');
    const body = source.slice(from, end);
    const newline = /\r\n/.test(body) ? '\r\n' : '\n';
    if (balanced(body))
        return [{ from, to: end, insert: `\\verbatim{${newline}${body}${newline}}` }];
    const open = '='.repeat(literalLevel(body, newline));
    return [
        {
            from,
            to: end,
            insert: `\\verbatim[${open}[${newline}${body}${newline}]${open}]`,
        },
    ];
}
