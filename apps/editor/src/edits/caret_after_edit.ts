// Where the caret stands after an edit made elsewhere than at the caret's own keys (a heading, a
// list or a quote made of its paragraph, a structure inserted): the source offsets to try, best
// first, from the source before (`old`) and after (`text`) the edit.

/** Where the text that stood just before `at` now ends, found from `from` on. */
function endOf(before: string, text: string, from: number) {
    if (!before) return null;
    const found = text.indexOf(before, Math.max(0, from));
    return found < 0 ? null : found + before.length;
}

/** Where the text that stood just after `at` now starts, found from `from` on. */
function startOf(after: string, text: string, from: number) {
    if (!after) return null;
    const found = text.indexOf(after, Math.max(0, from));
    return found < 0 ? null : found;
}

/** A character that ends a run of the paragraph's own words: a line end, a brace or a command's
 * backslash. An edit that wraps the paragraph writes its new syntax at these. */
const EDGE = /[\n{}\\]/;

/** The paragraph's words just before `at`, back to an edge, at most 32 characters. */
function wordsBefore(source: string, at: number) {
    let i = at;
    while (i > 0 && at - i < 32 && !EDGE.test(source[i - 1]!)) --i;
    return source.slice(i, at);
}

/** The paragraph's words just after `at`, up to an edge, at most 32 characters. */
function wordsAfter(source: string, at: number) {
    let i = at;
    while (i < source.length && i - at < 32 && !EDGE.test(source[i]!)) ++i;
    return source.slice(at, i);
}

/** The places to try for the caret after an edit at `from`–`to`, best first, none repeated: the
 * edit's own `caret`; after what an edit put in at a caret and nowhere else; the caret itself when the edit changed nothing before it; after the
 * paragraph's words that stood before it, which an edit wrapping the paragraph in new syntax
 * keeps; before the words that stood after it; after the 16 characters that stood before the
 * caret (or the selection's start); and `mapped`, where Source maps it. Words are looked for from
 * where they stood, or from the first change if that is earlier, since all before it is kept. */
export function caretCandidates(
    old: string,
    text: string,
    from: number,
    to: number,
    caret: number | undefined,
    mapped: number | undefined,
): number[] {
    let same = 0;
    while (same < old.length && same < text.length && old[same] === text[same]) ++same;
    const near = (at: number) => old.slice(Math.max(0, at - 16), at);
    const before = wordsBefore(old, to);
    // Something put in at a caret, all else kept: the caret goes on after it, as after typing.
    const inserted =
        from === to &&
        same >= to &&
        text.length > old.length &&
        text.startsWith(old.slice(0, to)) &&
        text.endsWith(old.slice(to))
            ? text.length - (old.length - to)
            : null;
    const found = [
        caret,
        inserted,
        to < same ? to : null,
        endOf(before, text, Math.min(same, to - before.length)),
        startOf(wordsAfter(old, to), text, Math.min(same, to)),
        endOf(near(to), text, from - 16),
        endOf(near(from), text, from - 16),
        mapped,
    ];
    return [...new Set(found.filter((at): at is number => typeof at === 'number'))];
}
