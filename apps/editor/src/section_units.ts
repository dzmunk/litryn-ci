// A publication's verified units as columns, and their decoding (PUBLISHING "Update transport").
// A unit a delta copied whole from a unit of the verified base is that unit: its digest, key and
// decoded form are the base's, copied by run, so only the units that arrived are hashed, decoded
// or allocated.
import {
    publicationLimit,
    sectionBytes,
    sectionSlice,
    type SectionBytes,
} from './section_bytes.ts';
import { sectionLengths, type PageTable } from './section_head.ts';
import { sha256 } from './sha256.ts';

// A directory entry's length, its second u64, read as two words: thousands of entries a publication
// are read, and a BigInt each cost more than the rest of their reading. A length past the safe
// integers loses nothing here: the directory's sum is checked against the sections' length.
const unitLength = (view: DataView, entry: number) =>
    view.getUint32(entry + 8) * 4294967296 + view.getUint32(entry + 12);
// SHA-256 of no bytes: most units of a large publication are empty.
const emptyDigest = new Uint8Array(
    'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855'
        .match(/../g)!
        .map((x) => parseInt(x, 16)),
);
// A unit's key: its digest as a string of 32 characters, '' for an empty unit.
const keyOf = (digest: Uint8Array) =>
    String.fromCharCode.apply(null, digest as unknown as number[]);
// Units below smallUnit are hashed here at once, up to syncBytes a publication; WebCrypto's
// per-call round trip (about half a millisecond) cost a 550-page keystroke 560 ms over its
// thousand small units that arrived. Past syncBytes (a cold load, where nearly every unit
// arrives) WebCrypto's threads are faster than this one.
const smallUnit = 65536,
    syncBytes = 4 << 20;
// Where a unit's bytes stand: the body, the snapshot, the packet or the page table.
const BODY = 0,
    SNAPSHOT = 1,
    PACKET = 2,
    PAGES = 3;
// The page table's unit kind (PUBLISHING "Update transport").
const PAGE_TABLE = 4;
// A body unit as its key (its digest), text and kind: a page's paint is its units (a lead, each
// line and the rest after it), so the page reader takes an unchanged page by its units' keys
// without reading or joining its text.
type BodyUnit = { key: string; text: string; kind: number };
type SnapshotPart = { text: string; unit: boolean };
type PacketUnit = { key: string; bytes: Uint8Array };
// A publication's units in directory order: each unit's start and kind, its SHA-256 (32 bytes a
// unit, in the order the artifact digest hashes them), its key, and once decoded its section and
// decoded form. The next publication's units copied from these take theirs by run.
export type SectionUnits = {
    count: number;
    starts: Float64Array; // Unit k is [starts[k], starts[k + 1]).
    kinds: Uint8Array;
    digests: Uint8Array;
    keys: string[];
    regions?: Uint8Array;
    decoded?: (BodyUnit | SnapshotPart | PacketUnit | undefined)[];
};
// The units of sections just verified: `from` names, for a unit a delta copied whole from its
// base's unit, that unit (else -1); `arrivedUnits` and `arrived` count the units that did not, and
// their bytes.
type VerifiedUnits = SectionUnits & {
    from: Int32Array;
    arrived: number;
    arrivedUnits: number;
};
// The index of the base's nonempty unit starting at `at`, or -1.
function unitAt(units: SectionUnits, at: number) {
    let lo = 0,
        hi = units.count;
    while (lo < hi) {
        const mid = (lo + hi) >> 1;
        if (units.starts[mid + 1] <= at) lo = mid + 1;
        else hi = mid;
    }
    return lo < units.count && units.starts[lo] === at ? lo : -1;
}
// The base unit a unit is: wholly inside a copy, at the same distance into it, with the same kind
// and length. The base unit after the last one matched is tried first; an empty unit shares its
// start with the next one, so it is matched only in step. Copies are [at, from, size], in order.
function copiedUnit(
    base: SectionUnits,
    copies: [number, number, number][],
    cursor: { copy: number; next: number },
    at: number,
    length: number,
    kind: number,
) {
    while (
        cursor.copy < copies.length &&
        copies[cursor.copy][0] + copies[cursor.copy][2] < at + (length ? 1 : 0)
    )
        cursor.copy++;
    const c = copies[cursor.copy];
    if (!c || c[0] > at || at + length > c[0] + c[2]) return -1;
    const was = c[1] + (at - c[0]);
    if (sameUnit(base, cursor.next, was, length, kind)) return cursor.next;
    const found = length ? unitAt(base, was) : -1;
    return sameUnit(base, found, was, length, kind) ? found : -1;
}
// Whether the base's unit i starts at `was` with this length and kind.
function sameUnit(base: SectionUnits, i: number, was: number, length: number, kind: number) {
    return (
        i >= 0 &&
        i < base.count &&
        base.starts[i] === was &&
        base.starts[i + 1] - was === length &&
        base.kinds[i] === kind
    );
}
// The header and the directory's entries, checked against the sections' length.
function directoryOf(bytes: SectionBytes) {
    if (bytes.length < 48) throw Error('Invalid native sections');
    const header = sectionSlice(bytes, 0, 48),
        directory = Number(
            new DataView(header.buffer, header.byteOffset, header.byteLength).getBigUint64(40),
        );
    if (directory % 16 || directory > bytes.length - 48) throw Error('Invalid native sections');
    const end = bytes.length - directory,
        entries = sectionSlice(bytes, end, bytes.length);
    return { header, directory, end, entries };
}
// The artifact digest is SHA-256 of the header, directory and each unit's SHA-256
// (host/sections.mjs). Returns its input and the units; `copies` and `base` name the delta's copies
// and the verified base they copy from.
export async function verifiedUnits(
    bytes: SectionBytes,
    copies?: [number, number, number][],
    base?: SectionUnits,
) {
    const { header, directory, end, entries } = directoryOf(bytes),
        count = directory / 16,
        view = new DataView(entries.buffer, entries.byteOffset, entries.byteLength),
        root = new Uint8Array(48 + directory + count * 32),
        units: VerifiedUnits = {
            count,
            starts: new Float64Array(count + 1),
            kinds: new Uint8Array(count),
            digests: root.subarray(48 + directory),
            keys: new Array<string>(count),
            from: new Int32Array(count),
            arrived: 0,
            arrivedUnits: 0,
        };
    root.set(header);
    root.set(entries, 48);
    const { starts, kinds, from } = units,
        cursor = { copy: 0, next: -1 },
        hashing = { pending: [] as Promise<void>[], synchronous: 0 };
    let at = 48;
    for (let k = 0; k < count; k++) {
        const length = unitLength(view, k * 16),
            kind = entries[k * 16 + 7];
        if (length > end - at) throw Error('Invalid native directory');
        starts[k] = at;
        kinds[k] = kind;
        const b = base && copies ? copiedUnit(base, copies, cursor, at, length, kind) : -1;
        from[k] = cursor.next = b;
        if (b >= 0) cursor.next++;
        else arrivedUnit(units, k, bytes, at, length, hashing);
        at += length;
    }
    starts[count] = at;
    if (at !== end) throw Error('Incomplete native directory');
    if (base) copiedDigests(units, base);
    await Promise.all(hashing.pending);
    return { root, units };
}
// The copied units' digests and keys: a run of units copied from consecutive units of the base
// is one copy of their digests.
function copiedDigests(units: VerifiedUnits, base: SectionUnits) {
    const { count, from, keys, digests } = units;
    for (let k = 0; k < count; ) {
        const b = from[k];
        if (b < 0) {
            k++;
            continue;
        }
        let n = 1;
        while (k + n < count && from[k + n] === b + n) n++;
        digests.set(base.digests.subarray(b * 32, (b + n) * 32), k * 32);
        for (let i = 0; i < n; i++) keys[k + i] = base.keys[b + i];
        k += n;
    }
}
// A unit that arrived: its digest and key, hashed here or by WebCrypto (see smallUnit).
function arrivedUnit(
    units: VerifiedUnits,
    k: number,
    bytes: SectionBytes,
    at: number,
    length: number,
    hashing: { pending: Promise<void>[]; synchronous: number },
) {
    const slot = k * 32;
    if (!length) {
        units.digests.set(emptyDigest, slot);
        units.keys[k] = '';
        return;
    }
    const unit = sectionSlice(bytes, at, at + length);
    units.arrived += length;
    units.arrivedUnits++;
    const take = (digest: Uint8Array) => {
        units.digests.set(digest, slot);
        units.keys[k] = keyOf(digest);
    };
    if (unit.length < smallUnit && hashing.synchronous + unit.length <= syncBytes) {
        hashing.synchronous += unit.length;
        take(sha256(unit));
    } else
        hashing.pending.push(
            crypto.subtle
                .digest('SHA-256', unit as BufferSource)
                .then((value) => take(new Uint8Array(value))),
        );
}
export type PublicationSections = {
    version: 1;
    pages: PageTable;
    // The body as one text; with digests it is joined from bodyUnits only when read.
    body: string;
    bodyUnits?: BodyUnit[];
    // The snapshot as one text when its units carry no digests, else as its directory's units in
    // order (`unit`: a producer unit, one whole JSON value with its separating comma).
    snapshot?: string;
    snapshotParts?: SnapshotPart[];
    packetLength: number;
    packet?: Uint8Array; // The packed packet in one view, when the units have no digests.
    completeBytes: number;
    sections: SectionBytes; // The complete verified sections: the next update's base.
    units?: SectionUnits; // Their units, decoded: the next update's base takes them by run.
    // Packed packet units, with digest keys the reader uses to keep decoded pages.
    packetUnits?: PacketUnit[];
};
// Decodes verified sections. With their units, each unit is decoded on its own; a unit copied from
// the base (`base`, its units decoded) is the base's decoded unit itself, so a keystroke decodes
// and allocates only for the units that arrived. A packet unit is a view of the sections, so it is
// taken from the base only while the base's views are the sections' own (`views`: the delta that
// made them moved none of their bytes). When most of the sections arrived (no delta, or a megabyte
// or more), the units that arrived equal to a base unit take its text by key.
export function decodePublicationSections(
    input: Uint8Array | SectionBytes,
    units?: VerifiedUnits,
    base?: SectionUnits,
    views = true,
): PublicationSections {
    const bytes = input instanceof Uint8Array ? sectionBytes(input) : input,
        { body, snapshot, packet, completeBytes, directory, pages } = sectionLengths(bytes);
    if (units && units.count * 16 !== directory) throw Error('Contradictory native sections');
    const result: PublicationSections = {
        version: 1,
        pages,
        body: '',
        packetLength: packet,
        completeBytes,
        sections: bytes,
    };
    const decoder = new TextDecoder('utf-8', { fatal: true }),
        packetAt = 48 + body + snapshot;
    if (!units) {
        result.body = decoder.decode(sectionSlice(bytes, 48, 48 + body));
        result.snapshot = decoder.decode(sectionSlice(bytes, 48 + body, packetAt));
        result.packet = sectionSlice(bytes, packetAt, packetAt + packet);
        return result;
    }
    const bodyUnits: BodyUnit[] = [],
        snapshotParts: SnapshotPart[] = [],
        packetUnits: PacketUnit[] = [];
    decodeUnits(bytes, units, base, views, 48 + body, packetAt, (region, unit) => {
        if (region === BODY) bodyUnits.push(unit as BodyUnit);
        else if (region === PACKET) packetUnits.push(unit as PacketUnit);
        else snapshotParts.push(unit as SnapshotPart);
    });
    Object.assign(result, { snapshotParts, packetUnits, units, bodyUnits });
    let bodyText = '';
    // Not a spread or copy target: reading it joins the units.
    Object.defineProperty(result, 'body', {
        get: () => (bodyText ||= bodyUnits.map((u) => u.text).join('')),
        enumerable: false,
    });
    return result;
}
// Each unit's section and decoded form, in order, given to `each` and kept in `units`. Whole units
// in the same directory: a unit never splits a UTF-8 sequence, since its boundaries are the
// producer's own element and JSON value boundaries.
function decodeUnits(
    bytes: SectionBytes,
    units: VerifiedUnits,
    base: SectionUnits | undefined,
    views: boolean,
    snapshotAt: number,
    packetAt: number,
    each: (region: number, unit: BodyUnit | SnapshotPart | PacketUnit) => void,
) {
    const { count, starts, kinds, keys, from } = units,
        decoder = new TextDecoder('utf-8', { fatal: true }),
        regions = (units.regions = new Uint8Array(count)),
        decoded: NonNullable<SectionUnits['decoded']> = (units.decoded = new Array(count)),
        wide =
            !!base?.decoded &&
            (units.arrived >= 1 << 20 || units.arrived === starts[count] - starts[0]);
    let byKey: Map<string, number> | undefined;
    for (let k = 0; k < count; k++) {
        const at = starts[k],
            length = starts[k + 1] - at;
        // An empty unit shares its start with the next one: its kind says whose it is. Every
        // packet unit, an empty one too (a publication without components has an empty
        // components unit), is the reader's: it takes the units as the packet lays them out.
        // The page table, read with the header, is the last unit.
        if (kinds[k] === PAGE_TABLE) {
            if (k !== count - 1) throw Error('Invalid native page table unit');
            regions[k] = PAGES;
            continue;
        }
        const region = (length ? at >= packetAt : kinds[k] === 2)
            ? PACKET
            : at < snapshotAt
              ? BODY
              : SNAPSHOT;
        regions[k] = region;
        let b = from[k];
        if (b < 0 && wide && length && region !== PACKET) {
            byKey ??= keyIndex(base!);
            b = byKey.get(keys[k]) ?? -1;
        }
        const was =
            b >= 0 &&
            base!.regions?.[b] === region &&
            base!.kinds[b] === kinds[k] &&
            (region !== PACKET || views)
                ? base!.decoded![b]
                : undefined;
        const unit = (decoded[k] =
            was ?? decodedUnit(bytes, decoder, region, at, length, keys[k], kinds[k]));
        if (unit) each(region, unit);
    }
}
// A unit decoded from its bytes: a packet unit's view, or a body or snapshot unit's text (none for
// an empty snapshot unit).
function decodedUnit(
    bytes: SectionBytes,
    decoder: TextDecoder,
    region: number,
    at: number,
    length: number,
    key: string,
    kind: number,
) {
    if (region === PACKET) return { key, bytes: sectionSlice(bytes, at, at + length) };
    if (region === SNAPSHOT && !length) return undefined;
    const text = decoder.decode(sectionSlice(bytes, at, at + length));
    return region === BODY ? { key, text, kind } : { text, unit: kind === 3 };
}
// Each key's first unit.
function keyIndex(units: SectionUnits) {
    const index = new Map<string, number>();
    for (let i = 0; i < units.count; i++)
        if (units.keys[i] && !index.has(units.keys[i])) index.set(units.keys[i], i);
    return index;
}
