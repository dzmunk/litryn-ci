// A command taken away round its text, for Remove Link and Body Text: the text reads on as it did
// (LANGUAGE "Comments and escapes", "Literal text").
import type { Change } from './changes.ts';
import { nameEnd } from './vocabulary_source.ts';
import { commandsIn, past, type Written } from './written.ts';

const LINE_ENDS = /(\r\n|\r(?!\n)|\n)((?:[ \t]*(?:\r\n|\r|\n))+)/g;

/** The `()` a command written without options or a body right before `at` in the body of `parent`
 * takes where `next` would run on in its name. */
function ended(source: string, parent: Written | undefined, at: number, next: string) {
    const before = parent && commandsIn(source, parent).find((c) => c.to === at);
    return before && before.close < 0 && before.bodyFrom < 0 ? nameEnd(next) : '';
}

/** The text of `call` that stays: without the line end after a literal group's opening brackets,
 * which is theirs, and with it the one before the closing, and without the spaces and line ends that
 * would come after a line's end or before one, `starts` and `ends`. */
function textOf(source: string, call: Written, starts: boolean, ends: boolean) {
    let from = call.bodyFrom,
        to = call.bodyTo;
    const cut = (first: RegExp, last: RegExp) => {
        from += first.exec(source.slice(from, to))![0].length;
        to -= last.exec(source.slice(from, to))![0].length;
    };
    if (call.group && /[\r\n]/.test(source[from]!)) cut(/^(?:\r\n|\r|\n)/, /(?:\r\n|\r|\n)?$/);
    cut(starts ? /^\s*/ : /^/, ends ? /\s*$/ : /$/);
    return { from, to };
}

/** What makes the bytes `from`–`to` of a literal group read the same as prose: its backslashes and
 * braces escaped, and a blank line, which parts no paragraph there, taken away. */
function escaped(source: string, from: number, to: number) {
    const text = source.slice(from, to);
    const changes: Change[] = [...text.matchAll(/[\\{}]/g)].map(({ index }) => ({
        from: from + index,
        to: from + index,
        insert: '\\',
    }));
    for (const m of text.matchAll(LINE_ENDS)) {
        const at = from + m.index + m[1]!.length;
        changes.push({ from: at, to: at + m[2]!.length, insert: '' });
    }
    return changes;
}

/** The changes that take `call`, written in the body of `parent`, away and leave its text: exact text
 * is escaped, and so is a bar in a row's own cell and a `--` that would open a comment. `starts`
 * and `ends`: line ends are put in before it and after it. */
export function unwrapChanges(
    source: string,
    call: Written,
    parent: Written | undefined,
    { starts = false, ends = false } = {},
): Change[] {
    const first = starts || /(?:^|[\r\n])[ \t]*$/.test(source.slice(0, call.from)),
        last = ends || /^[ \t]*(?:[\r\n]|$)/.test(source.slice(call.to));
    const { from, to } = textOf(source, call, first, last);
    const text = source.slice(from, to),
        rest = ends ? '\n' : source.slice(call.to, call.to + 2);
    const inner = call.group ? escaped(source, from, to) : [];
    const escape = (at: number) => inner.push({ from: at, to: at, insert: '\\' });
    if (parent?.name === 'row')
        for (let i = from; i < to; i = call.group ? i + 1 : past(source, i))
            if (source[i] === '|') escape(i);
    for (const m of text.matchAll(/(^|[\r\n])[ \t]*--(?=[ \t\r\n]|$)/g)) {
        const end = m.index + m[0].length;
        if (m[1] ? !call.group : !first) continue;
        if (end < text.length || /^(?:[ \t\r\n]|$)/.test(rest)) escape(from + end - 2);
    }
    const opened = starts ? '' : ended(source, parent, call.from, (text + rest).slice(0, 2));
    return [
        { from: call.from, to: from, insert: opened },
        ...inner.sort((a, b) => a.from - b.from),
        { from: to, to: call.to, insert: call.group ? '' : ended(source, call, to, rest) },
    ];
}
