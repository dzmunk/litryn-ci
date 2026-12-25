// Intersect a delta's copies of section bytes and directory entries. A base
// entry can supply the length and kind only when both copies agree on it.
export type UnitDirectory = {
    count: number;
    starts: Float64Array; // Unit k is [starts[k], starts[k + 1]).
    kinds: Uint8Array;
};
type Copy = [number, number, number];
type Cursor = { copy: number; next: number; directory: number };

// A directory entry's length, its second u64, read as two words: thousands of entries a publication
// are read, and a BigInt each cost more than the rest of their reading. A length past the safe
// integers loses nothing here: the directory's sum is checked against the sections' length.
const unitLength = (view: DataView, entry: number) =>
    view.getUint32(entry + 8) * 4294967296 + view.getUint32(entry + 12);
// The index of the base's nonempty unit starting at `at`, or -1.
function unitAt(units: UnitDirectory, at: number) {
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
    base: UnitDirectory,
    copies: Copy[],
    cursor: Cursor,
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
function sameUnit(base: UnitDirectory, i: number, was: number, length: number, kind: number) {
    return (
        i >= 0 &&
        i < base.count &&
        base.starts[i] === was &&
        base.starts[i + 1] - was === length &&
        base.kinds[i] === kind
    );
}
// The header and the directory's entries, checked against the sections' length.

// The first unit already matched. For a longer run we need consecutive
// directory entries from that same base position and all their payload bytes.
// Empty units at the copy's end are included, just as in copiedUnit.
function coveredUnits(
    base: UnitDirectory,
    copies: Copy[],
    cursor: Cursor,
    first: number,
    entry: number,
    remaining: number,
) {
    while (cursor.directory < copies.length) {
        const [start, , size] = copies[cursor.directory];
        if (start + size > entry) break;
        cursor.directory++;
    }
    const dir = copies[cursor.directory];
    if (
        !dir ||
        dir[0] > entry ||
        dir[1] + (entry - dir[0]) !== base.starts[base.count] + first * 16
    )
        return 1;
    const available = Math.floor((dir[0] + dir[2] - entry) / 16);
    let hi = Math.min(available, remaining, base.count - first);
    if (hi < 2) return 1;
    const [, from, size] = copies[cursor.copy];
    const end = from + size;
    if (base.starts[first + hi] <= end) return hi;
    let lo = 1;
    while (lo < hi) {
        const mid = Math.ceil((lo + hi) / 2);
        if (base.starts[first + mid] <= end) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

// Entries outside the intersection are checked individually. The digest root
// always includes the incoming directory and one digest for every entry.
export function readDirectory(
    units: UnitDirectory & { from: Int32Array },
    entries: Uint8Array,
    end: number,
    copies: Copy[] | undefined,
    base: UnitDirectory | undefined,
    arrived: (index: number, at: number, length: number) => void,
) {
    const { starts, kinds, count, from } = units;
    const view = new DataView(entries.buffer, entries.byteOffset, entries.byteLength);
    const cursor: Cursor = { copy: 0, next: -1, directory: 0 };
    let at = 48,
        shared = 0;
    for (let k = 0; k < count; ) {
        const length = unitLength(view, k * 16),
            kind = entries[k * 16 + 7];
        if (length > end - at) throw Error('Invalid native directory');
        const b = base && copies ? copiedUnit(base, copies, cursor, at, length, kind) : -1;
        if (b >= 0 && base && copies) {
            const n = coveredUnits(base, copies, cursor, b, end + k * 16, count - k);
            if (n > 1) {
                const before = base.starts[b];
                const size = base.starts[b + n] - before;
                if (size > end - at) throw Error('Invalid native directory');
                kinds.set(base.kinds.subarray(b, b + n), k);
                for (let i = 0; i < n; ++i) {
                    starts[k + i] = at + (base.starts[b + i] - before);
                    from[k + i] = b + i;
                }
                shared += n - 1;
                at += size;
                k += n;
                cursor.next = b + n;
                continue;
            }
        }
        starts[k] = at;
        kinds[k] = kind;
        from[k] = b;
        cursor.next = b < 0 ? -1 : b + 1;
        if (b < 0) arrived(k, at, length);
        at += length;
        k++;
    }
    starts[count] = at;
    if (at !== end) throw Error('Incomplete native directory');
    return shared;
}
