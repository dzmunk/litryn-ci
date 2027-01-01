// The document's exact bytes as this page shows them (EDITOR_APP "Application and files"), for a
// Save the session cannot answer: those of the source the text shown was made from, with the
// edits made to it since. The edits as Source makes them are one change of that source here; its
// bytes are core/kept_bytes.ts's.
import { ChangeSet, Text } from '@codemirror/state';
import { base64Bytes } from '../edits/base64';
import type { Snapshot } from '../protocol';
import { type KeptChange, keptBytes } from './kept_bytes';

/** What the page holds of a document. */
interface HeldSource {
    /** The snapshot the text shown was made from. */
    readonly current: Pick<Snapshot, 'source' | 'projection' | 'atoms' | 'eol' | 'bom'>;
    /** The edits made since, in order. */
    readonly edits: readonly ChangeSet[];
    /** The text shown. */
    readonly text: string;
}

/** A line's end and the character shown for bytes that are no text: what their bytes are, the text
 * does not tell. */
const MARK = /[\n\ufffd]/;
const marks = (text: string) => text.replace(/[^\n\ufffd]+/g, '');

/** What makes `after` of `before` where no edit lists it, between the first line that differs and
 * the last: the text between its marks where they are `kept`, being those of before; else all of
 * it. */
function unlisted(before: string, after: string, kept: boolean) {
    const was = before.split(/(?<=\n)/),
        now = after.split(/(?<=\n)/),
        least = Math.min(was.length, now.length);
    let head = 0,
        tail = 0;
    while (head < least && was[head] === now[head]) head++;
    while (tail < least - head && was.at(-1 - tail) === now.at(-1 - tail)) tail++;
    const old = was.slice(head, was.length - tail).join(''),
        made = now.slice(head, now.length - tail).join(''),
        inserts = kept ? made.split(MARK) : [made];
    let at = was.slice(0, head).join('').length;
    const changes = (kept ? old.split(MARK) : [old]).map((part, i): KeptChange => {
        const from = at;
        at += part.length + 1;
        return { from, to: from + part.length, insert: inserts[i]! };
    });
    return ChangeSet.of(changes, before.length);
}

/** The bytes of the text shown, every one the session gave and no edit touched as it is; `exact`
 * unless the edits do not lead to that text and its marks between them had to be written anew. */
export function keptSource({ current, edits, text }: HeldSource) {
    const doc = Text.of(current.projection.split('\n'));
    let made = ChangeSet.empty(doc.length);
    for (const edit of edits) made = made.compose(edit);
    const reached = made.apply(doc).toString(),
        exact = marks(reached) === marks(text);
    if (reached !== text) made = made.compose(unlisted(reached, text, exact));
    const changes: KeptChange[] = [];
    made.iterChanges((from, to, _from, _to, inserted) =>
        changes.push({ from, to, insert: inserted.toString() }),
    );
    return { data: keptBytes(current, base64Bytes(current.source), changes), exact };
}
