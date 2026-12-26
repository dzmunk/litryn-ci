// Page, column and frame breaks written at the caret in Source (LANGUAGE "\\break"): Insert ›
// Page Break (Ctrl+Enter), Column Break (Ctrl+Shift+Enter) and Frame Break.
import { refusal } from '../messages/say.ts';
import { atomSource, checkRange, holdersAt, paragraphIn } from './vocabulary_source.ts';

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
    const [holder] = holdersAt(source, from, ['footnote', 'endnote']);
    if (!holder) throw refusal('edits.break-in-text');
    const { start, end, inside } = paragraphIn(source, holder, from);
    if (inside) throw refusal('edits.break-in-text');
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const command = `\\break(${kind})`;
    let left = from;
    while (left > start && (source[left - 1] === ' ' || source[left - 1] === '\t')) --left;
    let right = to;
    while (right < end && /\s/.test(source[right]!)) ++right;
    if (left <= start) {
        // At the paragraph's start: the break before it, the caret where it was.
        const insert = command + eol + eol;
        return {
            changes: [{ from: start, to: start, insert }],
            caret: Math.max(from, start) + insert.length,
        };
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
