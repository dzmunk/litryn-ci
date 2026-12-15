// The document's exact bytes as this page holds them (EDITOR_APP "Application and files"): the
// source the session last acknowledged with the edits it has not, for a Save the session cannot
// answer. What no edit touched keeps its bytes: a byte order mark, line endings and bytes that are
// no text; a line break typed takes the document's own, as the session writes it.
import { ChangeSet, Text } from '@codemirror/state';
import { base64Bytes } from '../edits/base64';
import type { Snapshot } from '../protocol';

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

const LINE_ENDING: Record<string, string> = { LF: '\n', CRLF: '\r\n', CR: '\r' };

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

/** The byte at a unit of the projection, for units that never go back: each atom is one unit of
 * its own bytes, each line ending one of one or two. */
function positions({ projection, atoms, bom }: Held, bytes: Uint8Array) {
    let unit = 0,
        byte = bom ? 3 : 0,
        atom = 0;
    return (to: number) => {
        while (unit < to) {
            const code = projection.charCodeAt(unit);
            if (atoms[atom] === unit) {
                byte = atoms[atom + 1] + atoms[atom + 2];
                atom += 3;
            } else if (code === 10) byte += bytes[byte] === 13 && bytes[byte + 1] === 10 ? 2 : 1;
            else if (code >= 0xd800 && code < 0xdc00) {
                byte += 4;
                unit++;
            } else byte += code < 0x80 ? 1 : code < 0x800 ? 2 : 3;
            unit++;
        }
        return byte;
    };
}

/** `parts` end to end. An edit may bring a lone CR before a lone LF, two line endings that would
 * read as one: a CR between them keeps them two. */
function joined(parts: readonly Uint8Array[]) {
    const pieces: Uint8Array[] = [],
        between = Uint8Array.of(13);
    for (const part of parts) {
        if (!part.length) continue;
        if (pieces.at(-1)?.at(-1) === 13 && part[0] === 10) pieces.push(between);
        pieces.push(part);
    }
    const whole = new Uint8Array(pieces.reduce((sum, piece) => sum + piece.length, 0));
    let length = 0;
    for (const piece of pieces) {
        whole.set(piece, length);
        length += piece.length;
    }
    return whole;
}

/** The bytes of the text shown, every one the session holds and no edit touched as it is. */
export function keptSource(held: HeldSource): Uint8Array<ArrayBuffer> {
    const { current } = held,
        bytes = base64Bytes(current.source),
        at = positions(current, bytes),
        encoder = new TextEncoder(),
        parts: Uint8Array[] = [];
    let last = 0;
    unacknowledged(held).iterChanges((from, to, _from, _to, inserted) => {
        const start = at(from),
            text = inserted.toString().replaceAll('\n', LINE_ENDING[current.eol] ?? '\n');
        parts.push(bytes.subarray(last, start), encoder.encode(text));
        last = at(to);
    });
    if (at(current.projection.length) !== bytes.length)
        throw Error('The source held and its text differ in length.');
    parts.push(bytes.subarray(last));
    return joined(parts);
}
