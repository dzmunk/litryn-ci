// A publication's sections header and page table, read and checked against the sections
// (PUBLISHING "Update transport").
import { publicationLimit, sectionSlice, type SectionBytes } from './section_bytes.ts';

// A publication's page table: each page's state word (bit 0 exact, else pending; bit 1 its
// generated read-only fields pending; bit 2 pending with no last paint).
export type PageTable = { states: Uint8Array };
// The sections' header: the body, snapshot and packet lengths, the complete length and the
// directory's, each checked against the sections; the page table stands between the packet and
// the directory, its 16-byte head (page count, run count) and 16 bytes a run of pages.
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
        (table - 16) % 16 ||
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
// The page table read and checked: runs of pages in one state, each of at least one page and
// none repeating the state before it, covering its page count exactly; a state word with a bit
// other than the three it defines, with only bit 1, or with bit 2 beside another, refuses.
function pageTable(table: Uint8Array): PageTable {
    const view = new DataView(table.buffer, table.byteOffset, table.byteLength),
        count = view.getBigUint64(0);
    if (
        view.getBigUint64(8) !== BigInt((table.length - 16) / 16) ||
        count > BigInt(publicationLimit)
    )
        throw Error('Contradictory native page table');
    const states = new Uint8Array(Number(count));
    let at = 0,
        last = -1;
    for (let i = 16; i < table.length; i += 16) {
        const n = view.getBigUint64(i),
            high = view.getUint32(i + 8),
            word = view.getUint32(i + 12);
        if (!n || n > BigInt(states.length - at) || word === last)
            throw Error('Contradictory native page table');
        if (high || (word > 3 && word !== 4) || word === 2)
            throw Error('Invalid native page state');
        states.fill(word, at, (at += Number(n)));
        last = word;
    }
    if (at !== states.length) throw Error('Contradictory native page table');
    return { states };
}
