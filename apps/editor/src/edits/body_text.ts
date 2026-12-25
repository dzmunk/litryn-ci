// Body Text (Word's Normal): the heading or quote holding the caret made ordinary paragraphs,
// its text kept as written, in one edit.
import { refusal } from '../messages/say.ts';
import { enclosingHeader } from './heading_source.ts';

/** The end of the body opened at `open` (`{`), escapes and nesting kept; -1 if none. */
function bodyClose(source: string, open: number) {
    let depth = 0;
    for (let i = open; i < source.length; ++i) {
        const c = source[i];
        if (c === '\\') ++i;
        else if (c === '{') ++depth;
        else if (c === '}' && --depth === 0) return i;
    }
    return -1;
}

/** The innermost `\heading` or `\quote` whose body holds `from`–`to` written as its body alone,
 * the caret kept among the same words. A heading or quote named by an id (its first option, as
 * `\heading(intro, level: 2)`) is refused: references may use the name. */
export function bodyTextChanges(source: string, from: number, to: number) {
    const at = enclosingHeader(source, from, ['heading', 'quote']);
    const header = /\\(?:heading|quote)(?:\(([^(){}\r\n]*)\))?\{/y;
    header.lastIndex = Math.max(at, 0);
    const found = at < 0 ? null : header.exec(source);
    if (!found) throw refusal('edits.body-text-none');
    const open = at + found[0].length - 1;
    const close = bodyClose(source, open);
    if (close < 0 || to > close) throw refusal('edits.body-text-none');
    const first = (found[1] ?? '').split(',')[0]!.trim();
    if (first && !first.includes(':')) throw refusal('edits.body-text-id', { id: first });
    return {
        changes: [{ from: at, to: close + 1, insert: source.slice(open + 1, close) }],
        caret: from - (open + 1 - at),
    };
}
