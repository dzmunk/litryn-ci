// The bytes of a text the session holds, with changes made to its text (EDITOR_APP "Application
// and files"): what no change touched keeps its bytes, a byte order mark, line endings and bytes
// that are no text; a line break inserted takes the document's own, as the session writes it. It
// needs nothing beyond the language: the hosts' tests load it as it is (core/kept_source.ts adds
// the edits as Source makes them).
import type { Snapshot } from '../protocol';

type Held = Pick<Snapshot, 'projection' | 'atoms' | 'eol' | 'bom'>;

/** A change to the held text: the units `from` to `to` of its projection replaced by `insert`. */
export interface KeptChange {
    readonly from: number;
    readonly to: number;
    readonly insert: string;
}

const LINE_ENDING: Record<string, string> = { LF: '\n', CRLF: '\r\n', CR: '\r' };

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

/** The held text's `bytes` with `changes` made, in order and apart, at units of its projection. */
export function keptBytes(
    held: Held,
    bytes: Uint8Array,
    changes: Iterable<KeptChange>,
): Uint8Array<ArrayBuffer> {
    const at = positions(held, bytes),
        encoder = new TextEncoder(),
        parts: Uint8Array[] = [];
    let last = 0;
    for (const { from, to, insert } of changes) {
        const start = at(from),
            text = insert.replaceAll('\n', LINE_ENDING[held.eol] ?? '\n');
        parts.push(bytes.subarray(last, start), encoder.encode(text));
        last = at(to);
    }
    if (at(held.projection.length) !== bytes.length)
        throw Error('The source held and its text differ in length.');
    parts.push(bytes.subarray(last));
    return joined(parts);
}
