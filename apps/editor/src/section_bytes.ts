// A publication's complete sections as views of the bytes that carried them, and the delta that
// makes the next one from them (PUBLISHING "Update transport").
// What the representation holds (DEVELOPMENT "No artificial limits"): no artificial ceiling on a publication's size.
export const publicationLimit = Number.MAX_SAFE_INTEGER;
// Complete sections held as views of the bytes that carried them, in order: the payload's literal
// ranges and the base's units a delta copies, so a publication is not rebuilt as one buffer. A
// unit always lies within one view (a delta copies whole units; a literal range is contiguous).
export type SectionBytes = { length: number; parts: { at: number; bytes: Uint8Array }[] };
export const sectionBytes = (bytes: Uint8Array): SectionBytes => ({
    length: bytes.length,
    parts: bytes.length ? [{ at: 0, bytes }] : [],
});
// The index of the part holding offset `at`: the last whose start is at or before it.
function partAt(s: SectionBytes, at: number) {
    let lo = 0,
        hi = s.parts.length;
    while (hi - lo > 1) {
        const mid = (lo + hi) >> 1;
        if (s.parts[mid].at <= at) lo = mid;
        else hi = mid;
    }
    return lo;
}
// Bytes [start, end): a view when one part holds them, else a copy.
export function sectionSlice(s: SectionBytes, start: number, end: number): Uint8Array {
    if (start < 0 || end < start || end > s.length) throw Error('Native section range');
    const lo = partAt(s, start),
        part = s.parts[lo];
    if (start === end) return new Uint8Array(0);
    if (part && end <= part.at + part.bytes.length)
        return part.bytes.subarray(start - part.at, end - part.at);
    const out = new Uint8Array(end - start);
    for (let k = lo, at = start; at < end; ++k) {
        const p = s.parts[k],
            from = at - p.at,
            n = Math.min(p.bytes.length - from, end - at);
        out.set(p.bytes.subarray(from, from + n), at - start);
        at += n;
    }
    return out;
}
// A part that continues the last one's bytes in the same buffer extends it: the base's units a
// delta copies in order stay one part, so the parts count grows with the changed ranges.
function pushPart(parts: SectionBytes['parts'], at: number, bytes: Uint8Array) {
    const last = parts[parts.length - 1];
    if (
        last &&
        last.at + last.bytes.length === at &&
        last.bytes.buffer === bytes.buffer &&
        last.bytes.byteOffset + last.bytes.length === bytes.byteOffset
    )
        last.bytes = new Uint8Array(
            bytes.buffer,
            last.bytes.byteOffset,
            last.bytes.length + bytes.length,
        );
    else parts.push({ at, bytes });
}
// The base's bytes [from, from + size) at `at`, as views of the parts that hold them: a copied run
// spanning several of the base's parts is never joined (at 100 pages a keystroke's copied packet
// run, 55 MB over the parts earlier updates left, was copied whole).
function pushRange(
    parts: SectionBytes['parts'],
    at: number,
    s: SectionBytes,
    from: number,
    size: number,
) {
    let k = partAt(s, from);
    for (let done = 0; done < size; k++) {
        const p = s.parts[k],
            start = from + done - p.at,
            n = Math.min(p.bytes.length - start, size - done);
        pushPart(parts, at + done, p.bytes.subarray(start, start + n));
        done += n;
    }
}
// LITRYND1 (see host/sections.mjs): copy ranges of the installed base plus
// literal bytes. The result is accepted only through the complete digest check.
export function applySectionsDelta(
    base: { publication: string; sections: SectionBytes },
    delta: Uint8Array,
    length: number,
) {
    const view = new DataView(delta.buffer, delta.byteOffset, delta.byteLength),
        u64 = (at: number) => {
            if (at + 8 > delta.length) throw Error('Truncated native delta');
            const n = view.getBigUint64(at);
            if (n > BigInt(publicationLimit)) throw Error('Native delta limit');
            return Number(n);
        };
    if (
        delta.length < 32 ||
        new TextDecoder().decode(delta.subarray(0, 8)) !== 'LITRYND1' ||
        String(view.getBigUint64(8)) !== base.publication ||
        u64(16) !== length
    )
        throw Error('Invalid native delta base');
    // Copies in order: where each starts in the sections, where in the base, and its length.
    const count = u64(24),
        parts: SectionBytes['parts'] = [],
        copies: [number, number, number][] = [];
    let at = 32,
        written = 0,
        reused = 0;
    for (let i = 0; i < count; i++) {
        if (at >= delta.length) throw Error('Truncated native delta');
        const kind = delta[at++],
            size = u64(at);
        at += 8;
        if (size > length - written) throw Error('Native delta overflow');
        if (kind === 1) {
            const from = u64(at);
            at += 8;
            if (from > base.sections.length || size > base.sections.length - from)
                throw Error('Native delta base range');
            if (size) {
                pushRange(parts, written, base.sections, from, size);
                copies.push([written, from, size]);
            }
            reused += size;
        } else if (kind === 0) {
            if (size > delta.length - at) throw Error('Truncated native delta');
            if (size) pushPart(parts, written, delta.subarray(at, at + size));
            at += size;
        } else throw Error('Unknown native delta operation');
        written += size;
    }
    if (written !== length || at !== delta.length) throw Error('Incomplete native delta');
    // `moved`: some of the base's bytes now stand in a buffer of their own, so a view of the base's
    // units is no longer a view of these sections.
    const rebuilt = { length, parts },
        sections = compacted(rebuilt);
    return { sections, reused, copies, moved: sections !== rebuilt };
}
// Views keep their whole buffers alive. When the views get many, the sections are copied once into
// their own buffer. When the buffers held reach twice the sections, only the parts of buffers mostly
// unused (an earlier update's, holding a page or two still current) are copied, together, into one
// buffer: the complete transfer's buffer the rest are views of stays as it is.
function compacted(s: SectionBytes): SectionBytes {
    const used = new Map<ArrayBufferLike, number>();
    let held = 0;
    for (const p of s.parts) {
        const n = used.get(p.bytes.buffer);
        if (n === undefined) held += p.bytes.buffer.byteLength;
        used.set(p.bytes.buffer, (n ?? 0) + p.bytes.length);
    }
    if (s.parts.length > 4096) return sectionBytes(sectionSlice(s, 0, s.length).slice());
    if (held <= 2 * s.length + (1 << 20)) return s;
    const sparse = (p: SectionBytes['parts'][number]) =>
        2 * used.get(p.bytes.buffer)! < p.bytes.buffer.byteLength;
    const moved = new Uint8Array(s.parts.reduce((n, p) => n + (sparse(p) ? p.bytes.length : 0), 0)),
        parts: SectionBytes['parts'] = [];
    let at = 0;
    for (const p of s.parts)
        if (sparse(p)) {
            moved.set(p.bytes, at);
            pushPart(parts, p.at, moved.subarray(at, at + p.bytes.length));
            at += p.bytes.length;
        } else pushPart(parts, p.at, p.bytes);
    return { length: s.length, parts };
}
