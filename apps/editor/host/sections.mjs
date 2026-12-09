import { Buffer } from 'buffer';
// LITRYNU2: native body + snapshot + packet sections and their reuse directory; no HTML
// parsing at the host. Views borrow the one bounded response buffer.
// What the representation holds (ROADMAP D11): no artificial ceiling on a publication's size.
export const sectionLimit = Number.MAX_SAFE_INTEGER;
const HEADER = 48;
// A publication's sections as the ordered byte ranges that carry them: the header, each unit's
// own bytes and the directory. A unit the worker referenced keeps the earlier publication's
// bytes, so resolving a response copies nothing (a complete copy cost 13 ms a keystroke at 50
// pages). Read through slice; buffer() joins it once, for a complete transfer or the page.
export class SectionView {
    constructor(parts, length) {
        this.parts = parts;
        this.length = length;
        this.joined = null;
    }
    static of(bytes) {
        return bytes instanceof SectionView
            ? bytes
            : new SectionView([{ at: 0, bytes }], bytes.length);
    }
    // The part holding offset at: the last whose start is at or before it.
    part(at) {
        let lo = 0,
            hi = this.parts.length - 1;
        while (lo < hi) {
            const mid = (lo + hi + 1) >> 1;
            if (this.parts[mid].at <= at) lo = mid;
            else hi = mid - 1;
        }
        return lo;
    }
    slice(start, end) {
        if (start < 0 || end > this.length || start > end)
            throw Error('Invalid native sections range');
        if (this.joined) return this.joined.subarray(start, end);
        let i = this.part(start);
        const first = this.parts[i];
        if (end - first.at <= first.bytes.length)
            return first.bytes.subarray(start - first.at, end - first.at);
        const out = Buffer.allocUnsafe(end - start);
        for (let w = 0; w < out.length; i++) {
            const p = this.parts[i],
                from = start + w - p.at,
                n = Math.min(p.bytes.length - from, out.length - w);
            p.bytes.copy(out, w, from, from + n);
            w += n;
        }
        return out;
    }
    buffer() {
        if (!this.joined)
            this.joined =
                this.parts.length === 1
                    ? this.parts[0].bytes
                    : Buffer.concat(
                          this.parts.map((p) => p.bytes),
                          this.length,
                      );
        return this.joined;
    }
}
// The header's lengths and the directory, checked as sections() checks them, read from a view
// without joining it.
function sectionHead(view) {
    if (view.length < HEADER || view.length > sectionLimit) throw Error('Invalid native sections');
    const head = view.slice(0, HEADER);
    if (!head.subarray(0, 8).equals(Buffer.from('LITRYNU2')))
        throw Error('Invalid native sections');
    const [body, snapshot, packet, complete, directory] = [8, 16, 24, 32, 40].map((at) => {
        const n = head.readBigUInt64BE(at);
        if (n > BigInt(sectionLimit)) throw Error('Native section limit');
        return Number(n);
    });
    if (
        !body ||
        !snapshot ||
        !packet ||
        directory % 16 ||
        body > view.length - HEADER ||
        snapshot > view.length - HEADER - body ||
        directory > view.length - HEADER - body - snapshot ||
        packet !== view.length - HEADER - body - snapshot - directory ||
        complete < body + snapshot + packet ||
        complete > sectionLimit - HEADER
    )
        throw Error('Contradictory native sections');
    return {
        head,
        body,
        snapshot,
        packet,
        complete,
        directory: view.slice(view.length - directory, view.length),
    };
}
export function sections(bytes) {
    if (
        !Buffer.isBuffer(bytes) ||
        bytes.length < HEADER ||
        bytes.length > sectionLimit ||
        !bytes.subarray(0, 8).equals(Buffer.from('LITRYNU2'))
    )
        throw Error('Invalid native sections');
    const lengths = [8, 16, 24, 32, 40].map((at) => {
        const n = bytes.readBigUInt64BE(at);
        if (n > BigInt(sectionLimit)) throw Error('Native section limit');
        return Number(n);
    });
    const [body, snapshot, packet, complete, directory] = lengths;
    if (
        !body ||
        !snapshot ||
        !packet ||
        directory % 16 ||
        body > bytes.length - HEADER ||
        snapshot > bytes.length - HEADER - body ||
        directory > bytes.length - HEADER - body - snapshot ||
        packet !== bytes.length - HEADER - body - snapshot - directory ||
        complete < body + snapshot + packet ||
        complete > sectionLimit - HEADER
    )
        throw Error('Contradictory native sections');
    return {
        body: bytes.subarray(HEADER, HEADER + body),
        snapshot: bytes.subarray(HEADER + body, HEADER + body + snapshot),
        packet: bytes.subarray(HEADER + body + snapshot, bytes.length - directory),
        directory: bytes.subarray(bytes.length - directory),
        complete,
    };
}
export function shell(html) {
    const body = html.indexOf('<header>'),
        snapshot = html.indexOf('<script type="application/json" id="snapshot">', body),
        end = html.indexOf('</script><script>', snapshot);
    if (body < 0 || snapshot < body || end < snapshot) throw Error('Missing native shell');
    return {
        prefix: Buffer.from(html.slice(0, body)),
        between: Buffer.from('<script type="application/json" id="snapshot">'),
        suffix: Buffer.from(html.slice(end)),
    };
}
export function verifySections(bytes, template) {
    const part = sectionHead(SectionView.of(bytes));
    const restoredPacket = Math.ceil(part.packet / 3) * 4 - 2;
    if (
        part.body +
            part.snapshot +
            restoredPacket +
            template.prefix.length +
            template.between.length +
            template.suffix.length !==
        part.complete
    )
        throw Error('Native sections complete size mismatch');
    return part;
}
export function fullPublication(bytes, template) {
    verifySections(bytes, template);
    const part = sections(SectionView.of(bytes).buffer()),
        snapshot = part.snapshot.toString('utf8');
    if (!snapshot.includes('"packet":null')) throw Error('Native packet section missing');
    const restored = Buffer.from(
        snapshot.replace('"packet":null', '"packet":"' + part.packet.toString('base64') + '"'),
    );
    const pieces = [template.prefix, part.body, template.between, restored, template.suffix];
    if (pieces.reduce((n, b) => n + b.length, 0) !== part.complete)
        throw Error('Native sections shell mismatch');
    return Buffer.concat(pieces, part.complete).toString('utf8');
}

// Producer-owned schema prefix identifies the diagnostic view only. It grants no
// source/edit authority and does not parse or retain the packet or semantic data.
export function snapshotVersion(html, update) {
    let prefix;
    if (update) {
        const view = SectionView.of(update),
            part = sectionHead(view);
        prefix = view
            .slice(HEADER + part.body, HEADER + part.body + Math.min(13, part.snapshot))
            .toString('ascii');
    } else {
        const marker = '<script type="application/json" id="snapshot">';
        const at = html.indexOf(marker, html.indexOf('<header>'));
        if (at < 0) throw Error('Missing native snapshot');
        prefix = html.slice(at + marker.length, at + marker.length + 13);
    }
    if (prefix === '{"version":2,') return 2;
    if (prefix === '{"version":3,') return 3;
    if (prefix === '{"version":4,') return 4;
    throw Error('Unsupported native snapshot');
}
// The directory partitions body, snapshot and packet into units; see evaluated_html.c.
const PAINT = 1,
    PACKET = 2,
    SNAPSHOT = 3;
export function sectionUnits(bytes) {
    const view = SectionView.of(bytes),
        part = sectionHead(view),
        list = [];
    let at = HEADER;
    for (let i = 0; i < part.directory.length; i += 16) {
        const kind = Number(part.directory.readBigUInt64BE(i)),
            length = Number(part.directory.readBigUInt64BE(i + 8));
        if (kind > SNAPSHOT || length > view.length - at) throw Error('Invalid native directory');
        list.push({ kind, start: at, end: at + length });
        at += length;
    }
    if (at !== view.length - part.directory.length) throw Error('Incomplete native directory');
    return list;
}
// The artifact digest: SHA-256 of the header, directory and every unit's SHA-256, so an
// unchanged unit is hashed once and its digest travels with it. The browser recomputes
// this from what it holds; see publication.ts.
export function sectionRootInput(bytes, digests) {
    const part = sectionHead(SectionView.of(bytes));
    return Buffer.concat([part.head, part.directory, ...digests]);
}
// A part that continues the last one's bytes in the same buffer extends it: units referenced
// in order from one earlier buffer stay one part, so the parts count grows with the changed
// ranges, not with the units. Extended parts count their length and get their view at the end
// (partsDone), rather than a view per unit.
function pushPart(parts, at, bytes) {
    const last = parts[parts.length - 1];
    if (
        last &&
        last.at + last.length === at &&
        last.bytes.buffer === bytes.buffer &&
        last.bytes.byteOffset + last.length === bytes.byteOffset
    )
        last.length += bytes.length;
    else parts.push({ at, bytes, length: bytes.length });
}
function partsDone(parts) {
    for (const p of parts)
        if (p.length !== p.bytes.length)
            p.bytes = Buffer.from(p.bytes.buffer, p.bytes.byteOffset, p.length);
    return parts;
}
// LITRYNR1 from the worker (see editor_response.h): the identical complete sections, each
// referenced unit the last sections' bytes for it. `hash` makes units carry their digests.
// Returns the sections as a view (SectionView), its units (each with its own bytes) and the
// referenced byte count.
export function resolveSections(bytes, previous, hash) {
    let view,
        units,
        references = null;
    if (bytes.subarray(0, 8).equals(Buffer.from('LITRYNR1'))) {
        if (!previous) throw Error('Native sections reference without a base');
        if (bytes.length < HEADER) throw Error('Invalid native sections reference');
        const directoryLength = Number(bytes.readBigUInt64BE(40)),
            contentEnd = bytes.length - directoryLength;
        if (directoryLength % 16 || directoryLength > bytes.length - HEADER)
            throw Error('Invalid native sections reference');
        const lengths = [8, 16, 24].map((at) => Number(bytes.readBigUInt64BE(at))),
            total = HEADER + lengths[0] + lengths[1] + lengths[2] + directoryLength;
        if (total > sectionLimit) throw Error('Native section limit');
        const head = Buffer.allocUnsafe(HEADER);
        head.write('LITRYNU2');
        bytes.copy(head, 8, 8, HEADER);
        const directory = Buffer.from(bytes.subarray(contentEnd));
        const parts = [{ at: 0, bytes: head, length: HEADER }];
        units = [];
        references = [];
        let read = HEADER,
            write = HEADER;
        for (let i = 0; i < directoryLength; i += 16) {
            // 48 bits of reference and 16 of kind, then a u64 length; read as 32-bit words.
            const high = directory.readUInt32BE(i),
                reference = high * 65536 + (directory.readUInt32BE(i + 4) >>> 16),
                kind = directory.readUInt16BE(i + 6),
                length =
                    directory.readUInt32BE(i + 8) * 4294967296 + directory.readUInt32BE(i + 12);
            if (length > total - directoryLength - write)
                throw Error('Invalid native sections reference');
            let unit, source;
            if (reference) {
                source = previous.units[reference - 1];
                if (!source || source.end - source.start !== length)
                    throw Error('Invalid native sections reference');
                // Only the newest units need their source (a delta from the sections they came
                // from): an older link would keep every earlier publication's units reachable.
                source.source = undefined;
                unit = source.bytes;
                references.push(source);
            } else {
                if (length > contentEnd - read) throw Error('Invalid native sections reference');
                unit = bytes.subarray(read, read + length);
                read += length;
                references.push(null);
            }
            if (reference) (directory.writeUInt32BE(0, i), directory.writeUInt16BE(0, i + 4));
            if (kind > SNAPSHOT) throw Error('Invalid native directory');
            if (length) pushPart(parts, write, unit);
            // `referenced`: copied from the last sections, not received again; `source` that unit,
            // and `index` this one's place, so a delta from those sections finds it directly.
            units.push({
                kind,
                start: write,
                end: write + length,
                bytes: unit,
                referenced: !!reference,
                source,
                index: units.length,
            });
            write += length;
        }
        if (read !== contentEnd || write !== total - directoryLength)
            throw Error('Invalid native sections reference');
        pushPart(parts, write, directory);
        view = new SectionView(partsDone(parts), total);
        // The joined header must read as complete sections; the units partition them, checked
        // above unit by unit.
        sectionHead(view);
        // A unit keeps the whole buffer that carried it alive, so units referenced across many
        // publications can hold many earlier responses: when the buffers held reach twice the
        // sections (or the parts get many), the sections are joined once into their own buffer
        // and every unit reads from it, as the browser's sections do (publication.ts).
        const buffers = new Set();
        let held = 0;
        for (const p of parts)
            if (!buffers.has(p.bytes.buffer)) {
                buffers.add(p.bytes.buffer);
                held += p.bytes.buffer.byteLength;
            }
        if (held > 2 * total + (1 << 20) || parts.length > 4096) {
            const joined = view.buffer();
            view = SectionView.of(joined);
            for (const unit of units) unit.bytes = joined.subarray(unit.start, unit.end);
        }
    } else {
        view = SectionView.of(bytes);
        units = sectionUnits(view).map((unit, index) => ({
            ...unit,
            bytes: bytes.subarray(unit.start, unit.end),
            index,
        }));
    }
    if (hash) {
        // Most units of a large publication are empty (about 18 a page): they share one digest.
        const empty = hash(Buffer.alloc(0));
        units.forEach((unit, i) => {
            const source = references?.[i];
            unit.digest = source?.digest ?? (unit.end > unit.start ? hash(unit.bytes) : empty);
            // A referenced unit keeps the delta key its source was given (unitKey).
            if (source?.key) unit.key = source.key;
        });
    }
    const reused = references?.reduce((n, r) => n + (r ? r.end - r.start : 0), 0) ?? 0;
    return { view, units, reused };
}
// LITRYND1: an update relative to a base artifact the browser already installed.
// Page paint, packet page units and snapshot units are the reuse units: their bytes are
// position-relative, so unchanged content keeps identical bytes across publications.
// Ops either copy a base byte range or carry literal bytes; the browser concatenates
// them and must reproduce the complete artifact digest.
// Header: magic, base publication, complete length, op count; each op is a u8
// kind (0 literal, 1 copy) with a u64 length, plus a u64 base offset for copies.
const deltaMagic = Buffer.from('LITRYND1');
// A unit's identity for the delta: its kind and digest (else its bytes), made once per unit and
// kept by the units that reference it, so a keystroke keys only the units that arrived.
const unitKey = (unit, bytes) =>
    (unit.key ??=
        unit.kind +
        ':' +
        (unit.digest
            ? unit.digest.toString('latin1')
            : bytes.slice(unit.start, unit.end).toString('latin1')));
// A base's units by key, kept while the base is: a browser's installed base serves many deltas.
const knownUnits = new WeakMap();
function known(from, base, packet) {
    let byPacket = knownUnits.get(from);
    if (!byPacket) knownUnits.set(from, (byPacket = new Map()));
    let map = byPacket.get(packet);
    if (!map) {
        map = new Map();
        from.forEach((unit, i) => {
            if (unit.kind && unit.end > unit.start && (packet || unit.kind !== PACKET)) {
                const k = unitKey(unit, base);
                if (!map.has(k)) map.set(k, i);
            }
        });
        byPacket.set(packet, map);
    }
    return map;
}
// Units with digests compare by digest, so nothing here touches unchanged bytes. Units copied in
// order from consecutive base units are one copy: the operations grow with the changed ranges,
// not with the units (one per unit cost the host 51 ms and 750 KB a keystroke at 550 pages).
export function sectionsDelta(
    base,
    basePublication,
    current,
    { packet = true, baseUnits, currentUnits } = {},
) {
    base = SectionView.of(base);
    current = SectionView.of(current);
    const from = baseUnits ?? sectionUnits(base),
        to = currentUnits ?? sectionUnits(current),
        ops = [];
    // Units the worker referenced from the base itself are that base unit: no key is needed then,
    // and when every referenced one is, a unit that arrived is taken as new without a lookup.
    // Units that arrived are still looked up when many bytes did (an edit that moves pages):
    // the worker refers to what it can prove, and other units may equal one of the base's.
    let arrived = 0;
    for (const u of to) if (u.kind && !u.source) arrived += u.end - u.start;
    const aligned =
        arrived < 1 << 20 &&
        to.some((u) => u.source) &&
        to.every((u) => !u.source || from[u.source.index] === u.source);
    let byKey = null;
    let at = 0,
        copied = 0,
        last = -1; // The base unit copied last.
    const literal = (end) => {
        if (end > at) ops.push([0, current.slice(at, end)]);
    };
    for (const unit of to) {
        if (!unit.kind || unit.end === unit.start) continue;
        let i;
        if (aligned) {
            if (!unit.source || (!packet && unit.kind === PACKET)) continue;
            i = unit.source.index;
        } else {
            const k = unitKey(unit, current);
            i = (byKey ??= known(from, base, packet)).get(k);
            if (i === undefined) continue;
            // Equal units: the one after the last copied keeps the copy going.
            let next = last + 1;
            while (next < from.length && from[next].end === from[next].start) next++;
            if (next !== i && next < from.length && from[next].kind === unit.kind) {
                if (unitKey(from[next], base) === k) i = next;
            }
        }
        const old = from[i],
            length = unit.end - unit.start,
            op = ops[ops.length - 1];
        if (op && op[0] === 1 && at === unit.start && op[1] + op[2] === old.start) op[2] += length;
        else {
            literal(unit.start);
            ops.push([1, old.start, length]);
        }
        copied += length;
        at = unit.end;
        last = i;
    }
    // The directory changes only where units did: runs of entries equal to the base's in the same
    // place are copied (at 550 pages it is 487 KB, most of a keystroke's delta); with another
    // number of entries, the common prefix and suffix.
    const was = sectionHead(base).directory,
        now = sectionHead(current).directory,
        dirStart = current.length - now.length,
        baseDir = base.length - was.length,
        runs = [];
    if (was.length === now.length) {
        for (let e = 0; e < now.length; ) {
            let f = e;
            while (
                f < now.length &&
                now.readUInt32BE(f) === was.readUInt32BE(f) &&
                now.readUInt32BE(f + 4) === was.readUInt32BE(f + 4) &&
                now.readUInt32BE(f + 8) === was.readUInt32BE(f + 8) &&
                now.readUInt32BE(f + 12) === was.readUInt32BE(f + 12)
            )
                f += 16;
            if (f - e >= 256) runs.push([e, baseDir + e, f - e]);
            e = f + 16;
        }
    } else {
        let prefix = 0,
            suffix = 0;
        const most = Math.min(was.length, now.length);
        while (prefix < most && was[prefix] === now[prefix]) prefix++;
        prefix -= prefix % 16;
        while (
            suffix < most - prefix &&
            was[was.length - 1 - suffix] === now[now.length - 1 - suffix]
        )
            suffix++;
        suffix -= suffix % 16;
        if (prefix >= 256) runs.push([0, baseDir, prefix]);
        if (suffix >= 256) runs.push([now.length - suffix, base.length - suffix, suffix]);
    }
    if (at <= dirStart)
        for (const [offset, from, length] of runs) {
            literal(dirStart + offset);
            ops.push([1, from, length]);
            copied += length;
            at = dirStart + offset + length;
        }
    literal(current.length);
    const size = ops.reduce((n, op) => n + 9 + (op[0] ? 8 : op[1].length), 32);
    const out = Buffer.alloc(size);
    deltaMagic.copy(out);
    out.writeBigUInt64BE(BigInt(basePublication), 8);
    out.writeBigUInt64BE(BigInt(current.length), 16);
    out.writeBigUInt64BE(BigInt(ops.length), 24);
    let w = 32;
    for (const op of ops) {
        out[w++] = op[0];
        if (op[0]) {
            out.writeBigUInt64BE(BigInt(op[2]), w);
            out.writeBigUInt64BE(BigInt(op[1]), w + 8);
            w += 16;
        } else {
            out.writeBigUInt64BE(BigInt(op[1].length), w);
            op[1].copy(out, w + 8);
            w += 8 + op[1].length;
        }
    }
    return { bytes: out, copied };
}
