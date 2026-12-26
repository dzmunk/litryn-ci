// Insert › Title (LANGUAGE "\title, \author"): the text's title, written where its text opens.
import { refusal } from '../messages/say.ts';
import { checkRange } from './vocabulary_source.ts';

/** Where the body of the text owner round `at` opens: a `\\paginate`'s, a `\\story`'s or a
 * `\\frame`'s own text, the innermost; -1 outside every one. Its options may hold braces, which
 * pair inside their parentheses. */
function textStart(source: string, at: number) {
    let depth = 0;
    for (let i = at - 1; i >= 0; --i) {
        const c = source[i];
        if ((c !== '{' && c !== '}') || source[i - 1] === '\\') continue;
        if (c === '}') {
            ++depth;
            continue;
        }
        if (depth) {
            --depth;
            continue;
        }
        let k = i;
        if (source[k - 1] === ')') {
            let parens = 0;
            for (--k; k >= 0; --k) {
                if (source[k] === ')') ++parens;
                else if (source[k] === '(' && --parens === 0) break;
            }
        }
        if (/\\(?:paginate|story|frame)$/.test(source.slice(Math.max(0, k - 10), k))) return i + 1;
    }
    return -1;
}

/** `\\title{}` at the start of the text the caret is in, its own paragraph, the caret in it
 * (LANGUAGE "\\title, \\author"). */
export function titleChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    const start = textStart(source, from);
    if (start < 0) throw refusal('edits.title-outside');
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const at = source.startsWith(eol, start) ? start + eol.length : start;
    const insert = `\\title{}${eol}${eol}`;
    return { changes: [{ from: at, to: at, insert }], caret: at + '\\title{'.length };
}
