// Page, column and frame breaks written at the caret in Source (LANGUAGE "\\break"): Insert ›
// Page Break (Ctrl+Enter), Column Break (Ctrl+Shift+Enter) and Frame Break.
import { refusal } from '../messages/say.ts';
import { atomSource, checkRange, paragraphBounds } from './vocabulary_source.ts';

/** The bodies a paragraph of text stands in, where a break may go. */
const BREAK_HOLDERS = new Set(['paginate', 'story', 'page', 'block', 'quote', 'item', 'cell']);

/** Whether the character at `at` is escaped by an odd run of backslashes before it. */
function escaped(source: string, at: number) {
    let n = 0;
    while (at - n - 1 >= 0 && source[at - n - 1] === '\\') ++n;
    return n % 2 === 1;
}

/** The name of the command whose body opens at the brace `at`, its options skipped: `block` for
 * `\\block(s){`; '' when none. */
function commandBefore(source: string, at: number) {
    let i = at;
    if (source[i - 1] === ')') {
        let depth = 0;
        for (--i; i >= 0; --i) {
            if (source[i] === ')') ++depth;
            else if (source[i] === '(' && !--depth) break;
        }
    }
    const name = /\\([A-Za-z][A-Za-z0-9-]*)$/.exec(source.slice(Math.max(0, i - 64), i));
    return name ? name[1]! : '';
}

/** The paragraph around a caret where a break may go: it starts after a text's opening brace on
 * its first line, `\\paginate(a){Text`, and ends at that text's closing brace on its last line. Any
 * other brace open before the caret is a command's around it, which refuses. */
function breakBounds(source: string, from: number, to: number) {
    let { start, end } = paragraphBounds(source, from);
    let depth = 0;
    for (let i = from - 1; i >= start; --i) {
        const c = source[i];
        if (escaped(source, i)) continue;
        if (c === '}') ++depth;
        else if (c === '{' && depth) --depth;
        else if (c === '{') {
            if (!BREAK_HOLDERS.has(commandBefore(source, i))) throw refusal('edits.break-in-text');
            start = i + 1;
            break;
        }
    }
    depth = 0;
    for (let i = to; i < end; ++i) {
        if (source[i] === '\\') ++i;
        else if (source[i] === '{') ++depth;
        else if (source[i] === '}' && !depth--) {
            end = i;
            break;
        }
    }
    return { start, end };
}

/** `\\break(kind)` at the caret (LANGUAGE "\\break"): the paragraph splits there and its rest
 * starts in the next column, frame or page, as Word's page break does. At a paragraph's start the
 * break goes before it; at its end the next paragraph starts there, or an empty one where none
 * follows. Not inside a command's braces in the paragraph: a break stands between paragraphs.
 * Returns the change and the caret, at the start of the text after the break. */
export function breakChanges(
    source: string,
    from: number,
    to: number,
    kind: 'page' | 'column' | 'frame',
) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.break-caret');
    const { start, end } = breakBounds(source, from, to);
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const command = `\\break(${kind})`;
    let left = from;
    while (left > start && (source[left - 1] === ' ' || source[left - 1] === '\t')) --left;
    let right = to;
    while (right < end && /\s/.test(source[right]!)) ++right;
    if (left === start) {
        // At the paragraph's start: the break before it, the caret where it was.
        const insert = command + eol + eol;
        return { changes: [{ from: start, to: start, insert }], caret: from + insert.length };
    }
    if (right === end) {
        // At its end: the next paragraph starts there, or an empty one written for the caret.
        const following = source.slice(end).match(/^\s*/)![0].length;
        const next = source[end + following];
        if (next === undefined || next === '}') {
            const insert = eol + eol + command + eol + eol;
            return {
                changes: [
                    { from: left, to: end, insert: insert + atomSource('blankline', source, end) },
                ],
                caret: left + insert.length,
            };
        }
        const insert = eol + eol + command;
        return {
            changes: [{ from: left, to: end, insert }],
            caret: end + following + insert.length - (end - left),
        };
    }
    const insert = eol + eol + command + eol + eol;
    return { changes: [{ from: left, to: right, insert }], caret: left + insert.length };
}
