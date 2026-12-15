// The document's exact bytes as this page holds them (EDITOR_APP "Application and files"): the
// source the session last acknowledged with the edits it has not, for a Save the session cannot
// answer. The edits as Source makes them are one change of that source here; its bytes are
// core/kept_bytes.ts's.
import { ChangeSet, Text } from '@codemirror/state';
import { base64Bytes } from '../edits/base64';
import type { Snapshot } from '../protocol';
import { type KeptChange, keptBytes } from './kept_bytes';

type Held = Pick<Snapshot, 'source' | 'projection' | 'atoms' | 'eol' | 'bom'>;

/** What the page holds of a document. */
interface HeldSource {
    /** The session's last snapshot. */
    readonly current: Held;
    /** The snapshot the text shown was made from, when that is an earlier one. */
    readonly shown?: Held | null;
    /** The edits not acknowledged, in order, the first on the text of `shown`. */
    readonly edits: readonly ChangeSet[];
    /** The text shown. */
    readonly text: string;
}

/** The one change that makes `after` of `before`. */
function difference(before: string, after: string) {
    const shorter = Math.min(before.length, after.length);
    let from = 0,
        end = 0;
    while (from < shorter && before[from] === after[from]) from++;
    while (end < shorter - from && before.at(-1 - end) === after.at(-1 - end)) end++;
    return ChangeSet.of(
        { from, to: before.length - end, insert: after.slice(from, after.length - end) },
        before.length,
    );
}

/** All that makes the text shown of the session's last one. */
function unacknowledged({ current, shown, edits, text }: HeldSource) {
    const base = shown ?? current,
        doc = Text.of(base.projection.split('\n'));
    let made = ChangeSet.empty(doc.length);
    for (const edit of edits) made = made.compose(edit);
    const reached = made.apply(doc).toString();
    if (reached !== text) made = made.compose(difference(reached, text));
    // Where the session's last change and the person's met, both are kept.
    return base === current
        ? made
        : made.map(difference(base.projection, current.projection), false);
}

/** The bytes of the text shown, every one the session holds and no edit touched as it is. */
export function keptSource(held: HeldSource): Uint8Array<ArrayBuffer> {
    const changes: KeptChange[] = [];
    unacknowledged(held).iterChanges((from, to, _from, _to, inserted) =>
        changes.push({ from, to, insert: inserted.toString() }),
    );
    return keptBytes(held.current, base64Bytes(held.current.source), changes);
}
