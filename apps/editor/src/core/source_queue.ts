import { ChangeSet, type ChangeSpec, Text } from '@codemirror/state';
export type ProjectionPatch = { from: number; to: number; inserted: number; visits: number };
/** The source's caret or selection, in UTF-16 units. */
type SourceRange = { anchor: number; head: number };
/** Where it stood just before an edit and just after it, in the text of each: what Undo and Redo
 * of the edit return to (EDITING "Undo and Redo"). */
export type Places = { before: SourceRange; after: SourceRange };

/** What a command changed of `was`, the text from `from` between the first and the last place it
 * wrote at, by line where there are as many as before, so that a caret or a selection on a line it
 * left alone, or beside what it changed on one, stays in its text: a name written where it is
 * declared and at each use. */
function byLine(from: number, was: string, now: string): ChangeSpec[] {
    const before = was.split('\n'),
        after = now.split('\n');
    if (before.length !== after.length) return [{ from, to: from + was.length, insert: now }];
    const changes: ChangeSpec[] = [];
    let at = from;
    before.forEach((line, i) => {
        const next = after[i]!,
            least = Math.min(line.length, next.length);
        let head = 0,
            tail = 0;
        while (head < least && line[head] === next[head]) head++;
        while (tail < least - head && line.at(-1 - tail) === next.at(-1 - tail)) tail++;
        if (line !== next)
            changes.push({
                from: at + head,
                to: at + line.length - tail,
                insert: next.slice(head, next.length - tail),
            });
        at += line.length + 1;
    });
    return changes;
}

/** What a command changed of the text `before`, which makes it `after`. */
export function nativePatch(before: Text, after: Text, patch: ProjectionPatch): ChangeSet {
    if (
        ![patch.from, patch.to, patch.inserted].every((n) => Number.isSafeInteger(n) && n >= 0) ||
        patch.from > patch.to ||
        patch.to > before.length ||
        patch.from + patch.inserted > after.length
    )
        throw Error('Invalid projection patch');
    const set = ChangeSet.of(
        byLine(
            patch.from,
            before.sliceString(patch.from, patch.to),
            after.sliceString(patch.from, patch.from + patch.inserted),
        ),
        before.length,
    );
    if (!set.apply(before).eq(after))
        throw Error('Projection patch does not reproduce the session source');
    return set;
}
