// What Find matches in the source text: the same literal query, case and whole-word options as
// the source pane's find bar, each match as a UTF-16 range. The page shows the matches its text
// holds; one in a command's name or an option is in no text and maps to no place there.
import { Text } from '@codemirror/state';
import { SearchQuery } from '@codemirror/search';

/** Find's query: the text, its options and what Replace writes. */
export interface FindQuery {
    search: string;
    caseSensitive: boolean;
    wholeWord: boolean;
    replace: string;
}

/** The matches of `query` in `source`, in order: at most `limit`, `limited` when more exist. */
export function findMatches(source: string, query: FindQuery, limit: number) {
    const matches: { from: number; to: number }[] = [];
    const search = new SearchQuery({ ...query, literal: true });
    if (!search.search || !search.valid) return { matches, limited: false };
    const cursor = search.getCursor(Text.of(source.split('\n')));
    for (let item = cursor.next(); !item.done; item = cursor.next()) {
        if (matches.length === limit) return { matches, limited: true };
        matches.push({ from: item.value.from, to: item.value.to });
    }
    return { matches, limited: false };
}

/** `matches` replaced as `query` says, those `source` still holds, and the caret after the last of
 * them in the text that makes; null when it holds none any more. */
export function replacements(
    source: string,
    matches: readonly { from: number; to: number }[],
    query: FindQuery,
) {
    const changes = matches
        .filter((m) => findMatches(source.slice(m.from, m.to), query, 1).matches.length)
        .map((m) => ({ from: m.from, to: m.to, insert: query.replace }));
    const last = changes.at(-1);
    if (!last) return null;
    const moved = changes.slice(0, -1).reduce((n, c) => n + c.insert.length - (c.to - c.from), 0);
    return { changes, caret: last.from + moved + query.replace.length };
}
