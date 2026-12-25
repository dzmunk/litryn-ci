// The link a caret or selection stands in (`\link(target){body}`), read from the source as
// written, and the edits that change its target or take the link away keeping its text.
import { refusal } from '../messages/say';
import { linkChanges } from './vocabulary_source';

interface WrittenLink {
    /** The call, from its backslash to its body's closing brace. */
    from: number;
    to: number;
    /** Its body's text between the braces (or the `[[…]]` literal's). */
    bodyFrom: number;
    bodyTo: number;
    /** The target as it reads: an address unquoted, or an id. */
    target: string;
}

/** The end of the option list opened at `open` (`(`), quotes and nesting kept; -1 if none. */
function closeParen(source: string, open: number) {
    let depth = 0;
    for (let i = open; i < source.length; ++i) {
        const c = source[i];
        if (c === '"') {
            for (++i; i < source.length && source[i] !== '"'; ++i) if (source[i] === '\\') ++i;
        } else if (c === '(') ++depth;
        else if (c === ')' && --depth === 0) return i;
    }
    return -1;
}

/** The end of the body opened at `open` (`{`), escapes and nesting kept; -1 if none. */
function closeBrace(source: string, open: number) {
    let depth = 0;
    for (let i = open; i < source.length; ++i) {
        const c = source[i];
        if (c === '\\') ++i;
        else if (c === '{') ++depth;
        else if (c === '}' && --depth === 0) return i;
    }
    return -1;
}

/** The innermost `\link` whose body holds `from`–`to`, or null. */
export function linkAt(source: string, from: number, to: number): WrittenLink | null {
    let found: WrittenLink | null = null;
    for (const m of source.matchAll(/\\link\(/g)) {
        const start = m.index;
        if (start > from) break;
        const close = closeParen(source, start + 5);
        if (close < 0) continue;
        let bodyFrom: number, bodyTo: number, end: number;
        if (source.startsWith('[[', close + 1)) {
            bodyFrom = close + 3;
            bodyTo = source.indexOf(']]', bodyFrom);
            if (bodyTo < 0) continue;
            end = bodyTo + 2;
        } else if (source[close + 1] === '{') {
            bodyFrom = close + 2;
            bodyTo = closeBrace(source, close + 1);
            if (bodyTo < 0) continue;
            end = bodyTo + 1;
        } else continue;
        if (from < bodyFrom || to > bodyTo) continue;
        const spelled = source.slice(start + 6, close).trim();
        const target = spelled.startsWith('"')
            ? spelled.slice(1, -1).replace(/\\(["\\])/g, '$1')
            : spelled;
        found = { from: start, to: end, bodyFrom, bodyTo, target };
    }
    return found;
}

const needLink = (source: string, from: number, to: number) => {
    const link = linkAt(source, from, to);
    if (!link) throw refusal('edits.link-none');
    return link;
};

/** The link taken away, its text kept as it was written. */
export function unlinkChanges(source: string, from: number, to: number) {
    const link = needLink(source, from, to);
    const body = source.slice(link.bodyFrom, link.bodyTo);
    const literal = source.startsWith('[[', link.bodyFrom - 2);
    return [{ from: link.from, to: link.to, insert: literal ? `[[${body}]]` : body }];
}

/** The link's target changed to `target`, its text kept. */
export function relinkChanges(source: string, from: number, to: number, target: string) {
    const link = needLink(source, from, to);
    const literal = source.startsWith('[[', link.bodyFrom - 2);
    const body = source.slice(link.bodyFrom - (literal ? 2 : 1), link.to);
    // The target spelled as Link writes it (an id bare, an address quoted).
    const call = linkChanges('', 0, 0, target)[0]!.insert;
    return [
        { from: link.from, to: link.to, insert: call.slice(0, closeParen(call, 5) + 1) + body },
    ];
}
