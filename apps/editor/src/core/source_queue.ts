import { ChangeSet, Text } from '@codemirror/state';
export type ProjectionPatch = { from: number; to: number; inserted: number; visits: number };
/** The source's caret or selection, in UTF-16 units. */
type SourceRange = { anchor: number; head: number };
/** Where it stood just before an edit and just after it, in the text of each: what Undo and Redo
 * of the edit return to (EDITING "Undo and Redo"). */
export type Places = { before: SourceRange; after: SourceRange };
export function nativePatch(before: string, after: string, patch: ProjectionPatch): ChangeSet {
    if (
        ![patch.from, patch.to, patch.inserted].every((n) => Number.isSafeInteger(n) && n >= 0) ||
        patch.from > patch.to ||
        patch.to > before.length ||
        patch.from + patch.inserted > after.length
    )
        throw Error('Invalid projection patch');
    const set = ChangeSet.of(
        {
            from: patch.from,
            to: patch.to,
            insert: after.slice(patch.from, patch.from + patch.inserted),
        },
        before.length,
    );
    if (set.apply(Text.of(before.split('\n'))).toString() !== after)
        throw Error('Projection patch does not reproduce the session source');
    return set;
}
// This is one ordered local writer's presentation tail, never a source merge or
// semantic fallback. Only disjoint already-displayed intentions can move across
// the actual in-flight native acknowledgement. Overlap requires user recovery.
export function carrySourceTail(
    remote: ChangeSet,
    tail: readonly { set: ChangeSet; places?: Places; written?: number }[],
) {
    let visible = remote;
    const moved = ({ anchor, head }: SourceRange, by: ChangeSet) => ({
        anchor: by.mapPos(anchor),
        head: by.mapPos(head),
    });
    const mapped: { set: ChangeSet; places?: Places; written?: number }[] = [];
    for (const { set: local, places, written } of tail) {
        let overlap = false;
        local.iterChangedRanges((a, b) =>
            visible.iterChangedRanges((c, d) => {
                if (a <= d && c <= b) overlap = true;
            }),
        );
        if (overlap) throw Error('Queued source input overlaps the completed change.');
        const before = visible;
        visible = visible.map(local, true);
        mapped.push({
            set: local.map(before),
            ...(places && {
                places: {
                    before: moved(places.before, before),
                    after: moved(places.after, visible),
                },
            }),
            // The written call's start, in the text after the edit, stays with the call.
            ...(written !== undefined && { written: visible.mapPos(written, 1) }),
        });
    }
    return { visible, mapped };
}
