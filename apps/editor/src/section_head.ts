// A publication's sections header and page table, read and checked against the sections
// (PUBLISHING "Update transport").
import { publicationLimit, sectionSlice, type SectionBytes } from './section_bytes.ts';

// A publication's page table: each page's state word (bit 0 exact, else pending; bit 1 its
// generated read-only fields pending) and mark digest, and the generation it completes (0: none).
export type PageTable = { base: number; states: Uint8Array; marks: Uint8Array };
// The sections' header: the body, snapshot and packet lengths, the complete length and the
// directory's, each checked against the sections; the page table stands between the packet and
// the directory, its 16-byte head (page count, base generation) and 40 bytes a page.
export function sectionLengths(bytes: SectionBytes) {
    if (bytes.length < 48 || bytes.length > publicationLimit)
        throw Error('Invalid native sections');
    const header = sectionSlice(bytes, 0, 48);
    if (new TextDecoder().decode(header.subarray(0, 8)) !== 'LITRYNU3')
        throw Error('Invalid native sections');
    const view = new DataView(header.buffer, header.byteOffset, header.byteLength);
    const [body, snapshot, packet, completeBytes, directory] = [8, 16, 24, 32, 40].map((at) => {
        const n = view.getBigUint64(at);
        if (n > BigInt(publicationLimit)) throw Error('Native section limit');
        return Number(n);
    });
    const table = bytes.length - 48 - body - snapshot - packet - directory;
    if (
        !body ||
        !snapshot ||
        !packet ||
        directory % 16 ||
        body > bytes.length - 48 ||
        snapshot > bytes.length - 48 - body ||
        packet > bytes.length - 48 - body - snapshot ||
        directory > bytes.length - 48 - body - snapshot - packet ||
        table < 16 ||
        (table - 16) % 40 ||
        completeBytes < body + snapshot + packet ||
        completeBytes > publicationLimit - 48
    )
        throw Error('Contradictory native sections');
    const tableAt = 48 + body + snapshot + packet;
    return {
        body,
        snapshot,
        packet,
        completeBytes,
        directory,
        pages: pageTable(sectionSlice(bytes, tableAt, tableAt + table)),
    };
}
// The page table read and checked: its count matches its length, and a state word with a bit
// other than the three it defines, with only bit 1, or with bit 2 beside another, refuses.
function pageTable(table: Uint8Array): PageTable {
    const view = new DataView(table.buffer, table.byteOffset, table.byteLength),
        count = (table.length - 16) / 40;
    if (view.getUint32(0) || view.getUint32(4) !== count || view.getUint32(8))
        throw Error('Contradictory native page table');
    const states = new Uint8Array(count),
        marks = new Uint8Array(count * 32);
    for (let i = 0; i < count; i++) {
        const at = 16 + i * 40,
            word = view.getUint32(at + 4);
        if (view.getUint32(at) || (word > 3 && word !== 4) || word === 2)
            throw Error('Invalid native page state');
        states[i] = word;
        marks.set(table.subarray(at + 8, at + 40), i * 32);
    }
    return { base: view.getUint32(12), states, marks };
}
