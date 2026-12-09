import { ChangeSet, Text } from '@codemirror/state';
export type ProjectionPatch = { from: number; to: number; inserted: number; visits: number };
export function nativePatch(before: string, after: string, patch: ProjectionPatch): ChangeSet {
    if (
        ![patch.from, patch.to, patch.inserted].every((n) => Number.isSafeInteger(n) && n >= 0) ||
        patch.from > patch.to ||
        patch.to > before.length ||
        patch.from + patch.inserted > after.length
    )
        throw Error('Invalid native projection patch');
    const set = ChangeSet.of(
        {
            from: patch.from,
            to: patch.to,
            insert: after.slice(patch.from, patch.from + patch.inserted),
        },
        before.length,
    );
    if (set.apply(Text.of(before.split('\n'))).toString() !== after)
        throw Error('Native projection patch does not reproduce acknowledged source');
    return set;
}
// This is one ordered local writer's presentation tail, never a source merge or
// semantic fallback. Only disjoint already-displayed intentions can move across
// the actual in-flight native acknowledgement. Overlap requires user recovery.
export function carrySourceTail(remote: ChangeSet, tail: readonly ChangeSet[]) {
    let visible = remote;
    const mapped: ChangeSet[] = [];
    for (const local of tail) {
        let overlap = false;
        local.iterChangedRanges((a, b) =>
            visible.iterChangedRanges((c, d) => {
                if (a <= d && c <= b) overlap = true;
            }),
        );
        if (overlap)
            throw Error(
                'Pending source input overlaps the completed native change. Draft retained for recovery.',
            );
        mapped.push(local.map(visible));
        visible = visible.map(local, true);
    }
    return { visible, mapped };
}
