import { Buffer } from 'buffer';
// LITRYNU3: native body + snapshot + packet sections, the page table and their reuse directory; no HTML
// parsing at the host. Views borrow the one bounded response buffer.
// What the representation holds (DEVELOPMENT "No artificial limits"): no artificial ceiling on a publication's size.
export const sectionLimit = Number.MAX_SAFE_INTEGER;
const HEADER = 48;
// A wire directory entry's kind for a run of the last sections' units.
const RUN = 0xffff;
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
// The header's lengths, checked against the sections' length: the page table is what remains
// between the packet and the directory, its 16-byte head and 16 bytes a run of pages.
function sectionLengths(head, length) {
    if (!head.subarray(0, 8).equals(Buffer.from('LITRYNU3')))
        throw Error('Invalid native sections');
    const [body, snapshot, packet, complete, directory] = [8, 16, 24, 32, 40].map((at) => {
        const n = head.readBigUInt64BE(at);
        if (n > BigInt(sectionLimit)) throw Error('Native section limit');
        return Number(n);
    });
    const pages = length - HEADER - body - snapshot - packet - directory;
    if (
        !body ||
        !snapshot ||
        !packet ||
        directory % 16 ||
        body > length - HEADER ||
        snapshot > length - HEADER - body ||
        packet > length - HEADER - body - snapshot ||
        directory > length - HEADER - body - snapshot - packet ||
        pages < 16 ||
        (pages - 16) % 16 ||
        complete < body + snapshot + packet ||
        complete > sectionLimit - HEADER
    )
        throw Error('Contradictory native sections');
    return { body, snapshot, packet, pages, complete, directory };
}
// The header's lengths and the directory, checked as sections() checks them, read from a view
// without joining it.
function sectionHead(view) {
    if (view.length < HEADER || view.length > sectionLimit) throw Error('Invalid native sections');
    const head = view.slice(0, HEADER),
        lengths = sectionLengths(head, view.length),
        table = HEADER + lengths.body + lengths.snapshot + lengths.packet;
    pageRuns(view.slice(table, table + lengths.pages));
    return {
        head,
        ...lengths,
        directory: view.slice(view.length - lengths.directory, view.length),
    };
}
// The page table (evaluated_html.c), checked: its page count, then runs of pages in one state, each
// a page count of at least one and a state word; the runs cover the count exactly and no run
// repeats the state of the one before it. Its count and runs ([pages, word] pairs).
export function pageRuns(table) {
    if (table.length < 16 || (table.length - 16) % 16) throw Error('Invalid native page table');
    const count = table.readBigUInt64BE(0);
    if (BigInt(table.length) !== 16n + table.readBigUInt64BE(8) * 16n || count > sectionLimit)
        throw Error('Contradictory native page table');
    const runs = [];
    let at = 0n,
        last = -1n;
    for (let i = 16; i < table.length; i += 16) {
        const n = table.readBigUInt64BE(i),
            word = table.readBigUInt64BE(i + 8);
        if (!n || n > count - at || word === last || word > 255n)
            throw Error('Contradictory native page table');
        runs.push([Number(n), Number(word)]);
        at += n;
        last = word;
    }
    if (at !== count) throw Error('Contradictory native page table');
    return { count: Number(count), runs };
}
// Each page's state, one byte a page (tests and tools; the page reads them in section_head.ts).
export function pageStates(table) {
    const { count, runs } = pageRuns(table),
        states = new Uint8Array(count);
    let at = 0;
    for (const [n, word] of runs) states.fill(word, at, (at += n));
    return states;
}
export function sections(bytes) {
    if (!Buffer.isBuffer(bytes) || bytes.length < HEADER || bytes.length > sectionLimit)
        throw Error('Invalid native sections');
    const part = sectionHead(SectionView.of(bytes)),
        packetAt = HEADER + part.body + part.snapshot,
        tableAt = packetAt + part.packet;
    return {
        body: bytes.subarray(HEADER, HEADER + part.body),
        snapshot: bytes.subarray(HEADER + part.body, packetAt),
        packet: bytes.subarray(packetAt, tableAt),
        pageTable: bytes.subarray(tableAt, tableAt + part.pages),
        directory: bytes.subarray(bytes.length - part.directory.length),
        complete: part.complete,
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
/** The editor's frame before a publication is installed in it (OUTPUT "Browser and live
 * lifecycle"): the publication shell's scripts and styles with no page, which every editor frame
 * loads and its installer then paints, marked for the reader. */
export function frameShell(template) {
    return Buffer.concat([template.prefix, template.between, Buffer.from('{}'), template.suffix])
        .toString('utf8')
        .replace(
            '<html lang="en">',
            '<html lang="en" data-litryn-editor="true" data-litryn-shell="true">',
        );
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
    if (prefix === '{"version":6,') return 6;
    throw Error('Unsupported native snapshot');
}
// The directory partitions body, snapshot, packet and page table into units; see
// evaluated_html.c. The page table is the last unit, the only one of its kind.
const PAINT = 1,
    PACKET = 2,
    SNAPSHOT = 3,
    PAGES = 4,
    LINE = 5;
export function sectionUnits(bytes) {
    const view = SectionView.of(bytes),
        part = sectionHead(view),
        list = [];
    let at = HEADER;
    for (let i = 0; i < part.directory.length; i += 16) {
        const kind = Number(part.directory.readBigUInt64BE(i)),
            length = Number(part.directory.readBigUInt64BE(i + 8));
        if (kind > LINE || length > view.length - at) throw Error('Invalid native directory');
        list.push({ kind, start: at, end: at + length });
        at += length;
    }
    if (at !== view.length - part.directory.length) throw Error('Incomplete native directory');
    pageTableLast(
        list.map((u) => u.kind),
        list.at(-1)?.end - list.at(-1)?.start,
        part.pages,
    );
    return list;
}
// The page table is the last unit, the only one of its kind, and covers the table exactly.
function pageTableLast(kinds, last, pages) {
    if (kinds.at(-1) !== PAGES || last !== pages || kinds.indexOf(PAGES) !== kinds.length - 1)
        throw Error('Invalid native page table unit');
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
// A publication's sections as the host holds them: their view, and their units as columns (kind,
// start, digest), with the runs of units equal to the units of the sections they were resolved
// against (`against`), so that work per keystroke follows the runs and the units that arrived,
// not the publication's units. `units` lists them as objects, made once when asked (a delta whose
// base is not `against`, and tests).
export class ResolvedSections {
    constructor(view, kinds, starts, digests, runs, against, reused) {
        this.view = view;
        this.count = kinds.length;
        this.kinds = kinds;
        // Unit k is [starts[k], starts[k + 1]).
        this.starts = starts;
        // Each unit's SHA-256, 32 bytes a unit in order, when they were asked for.
        this.digests = digests;
        // [first unit here, count, first unit in `against`] in unit order.
        this.runs = runs;
        this.against = against;
        this.reused = reused;
        this.listed = null;
    }
    // The units as objects: `referenced` when copied from `against`, `index` the place in it.
    get units() {
        if (this.listed) return this.listed;
        const list = new Array(this.count),
            joined = this.view.joined;
        for (let k = 0; k < this.count; k++) {
            const start = this.starts[k],
                end = this.starts[k + 1];
            list[k] = {
                kind: this.kinds[k],
                start,
                end,
                bytes: joined ? joined.subarray(start, end) : this.view.slice(start, end),
                index: k,
                referenced: false,
            };
            if (this.digests) list[k].digest = this.digests.subarray(k * 32, k * 32 + 32);
        }
        for (const [at, n, from] of this.runs)
            for (let k = at; k < at + n; k++) {
                list[k].referenced = true;
                list[k].from = from + k - at;
            }
        return (this.listed = list);
    }
    // The directory, as the complete sections hold it.
    get directory() {
        return sectionHead(this.view).directory;
    }
    // The input of the artifact digest (sectionRootInput).
    rootInput() {
        const view = this.view,
            directory = this.directory;
        return Buffer.concat([view.slice(0, HEADER), directory, this.digests]);
    }
}
// The view's parts within [start, end), pushed in order (pushPart).
function pushRange(parts, write, view, start, end) {
    if (view.joined) return pushPart(parts, write, view.joined.subarray(start, end));
    for (let i = view.part(start); start < end; i++) {
        const p = view.parts[i],
            to = Math.min(end, p.at + p.bytes.length);
        pushPart(parts, write, p.bytes.subarray(start - p.at, to - p.at));
        write += to - start;
        start = to;
    }
}
const EMPTY = Buffer.alloc(0);
// LITRYNR1 from the worker (see editor_response.h): the identical complete sections, each run of
// referenced units the last sections' bytes for them. `hash` makes units carry their digests.
// Returns the sections (ResolvedSections), their view and the referenced byte count. A run is
// copied whole: its bytes as the last sections' parts, its directory entries and its digests as
// one copy each.
export function resolveSections(bytes, previous, hash) {
    if (!bytes.subarray(0, 8).equals(Buffer.from('LITRYNR1'))) {
        const view = SectionView.of(bytes),
            list = sectionUnits(view),
            kinds = new Uint8Array(list.length),
            starts = new Float64Array(list.length + 1);
        let digests = null;
        if (hash) {
            digests = Buffer.allocUnsafe(list.length * 32);
            // Most units of a large publication are empty (about 18 a page): they share one digest.
            const empty = hash(EMPTY);
            list.forEach((unit, k) =>
                (unit.end > unit.start ? hash(bytes.subarray(unit.start, unit.end)) : empty).copy(
                    digests,
                    k * 32,
                ),
            );
        }
        list.forEach((unit, k) => {
            kinds[k] = unit.kind;
            starts[k] = unit.start;
        });
        starts[list.length] = list.length ? list[list.length - 1].end : HEADER;
        return new ResolvedSections(view, kinds, starts, digests, [], null, 0);
    }
    if (!previous) throw Error('Native sections reference without a base');
    if (bytes.length < HEADER) throw Error('Invalid native sections reference');
    if (hash && !previous.digests) throw Error('Native sections reference without digests');
    const wireLength = Number(bytes.readBigUInt64BE(40)),
        contentEnd = bytes.length - wireLength;
    if (wireLength % 16 || wireLength > bytes.length - HEADER)
        throw Error('Invalid native sections reference');
    const wire = bytes.subarray(contentEnd);
    // Each entry a literal unit, or a run of consecutive units of the last sections (kind RUN,
    // its first unit's index + 1 and its unit count): the complete directory's units.
    let count = 0;
    for (let i = 0; i < wireLength; i += 16) {
        const reference = wire.readUInt32BE(i) * 65536 + (wire.readUInt32BE(i + 4) >>> 16);
        if (wire.readUInt16BE(i + 6) !== RUN) {
            if (reference) throw Error('Invalid native sections reference');
            ++count;
            continue;
        }
        const n = wire.readBigUInt64BE(i + 8);
        if (!reference || !n || n > BigInt(previous.count - reference + 1))
            throw Error('Invalid native sections reference');
        count += Number(n);
    }
    const directoryLength = count * 16;
    // The units' total, with the page table, is known once they are resolved: until then each is
    // bounded by the limit.
    const bound = sectionLimit - directoryLength;
    const head = Buffer.allocUnsafe(HEADER);
    head.write('LITRYNU3');
    bytes.copy(head, 8, 8, HEADER);
    head.writeBigUInt64BE(BigInt(directoryLength), 40);
    const directory = Buffer.alloc(directoryLength),
        was = previous.directory,
        parts = [{ at: 0, bytes: head, length: HEADER }],
        kinds = new Uint8Array(count),
        starts = new Float64Array(count + 1),
        digests = hash ? Buffer.allocUnsafe(count * 32) : null,
        empty = hash?.(EMPTY),
        runs = [];
    let read = HEADER,
        write = HEADER,
        k = 0,
        reused = 0;
    for (let i = 0; i < wireLength; i += 16) {
        const kind = wire.readUInt16BE(i + 6);
        if (kind !== RUN) {
            const length = wire.readUInt32BE(i + 8) * 4294967296 + wire.readUInt32BE(i + 12);
            if (kind > LINE) throw Error('Invalid native directory');
            if (length > bound - write || length > contentEnd - read)
                throw Error('Invalid native sections reference');
            const unit = bytes.subarray(read, read + length);
            read += length;
            wire.copy(directory, k * 16, i, i + 16);
            if (length) pushPart(parts, write, unit);
            if (digests) (length ? hash(unit) : empty).copy(digests, k * 32);
            kinds[k] = kind;
            starts[k++] = write;
            write += length;
            continue;
        }
        const first = wire.readUInt32BE(i) * 65536 + (wire.readUInt32BE(i + 4) >>> 16) - 1,
            n = Number(wire.readBigUInt64BE(i + 8)),
            from = previous.starts[first],
            length = previous.starts[first + n] - from;
        if (length > bound - write) throw Error('Invalid native sections reference');
        if (length) pushRange(parts, write, previous.view, from, from + length);
        was.copy(directory, k * 16, first * 16, (first + n) * 16);
        if (digests) previous.digests.copy(digests, k * 32, first * 32, (first + n) * 32);
        kinds.set(previous.kinds.subarray(first, first + n), k);
        for (let j = 0; j < n; j++) starts[k + j] = previous.starts[first + j] - from + write;
        runs.push([k, n, first]);
        k += n;
        write += length;
        reused += length;
    }
    starts[count] = write;
    const total = write + directoryLength;
    if (read !== contentEnd) throw Error('Invalid native sections reference');
    pushPart(parts, write, directory);
    let view = new SectionView(partsDone(parts), total);
    // The joined header must read as complete sections; the units partition them, checked above
    // unit by unit, the page table last.
    pageTableLast(kinds, write - starts[count - 1], sectionHead(view).pages);
    // A part keeps the whole buffer that carried it alive, so units referenced across many
    // publications can hold many earlier responses: when the buffers held reach twice the
    // sections (or the parts get many), the sections are joined once into their own buffer, as
    // the browser's sections are (publication.ts).
    const buffers = new Set();
    let held = 0;
    for (const p of parts)
        if (!buffers.has(p.bytes.buffer)) {
            buffers.add(p.bytes.buffer);
            held += p.bytes.buffer.byteLength;
        }
    if (held > 2 * total + (1 << 20) || parts.length > 4096) view = SectionView.of(view.buffer());
    // Only the newest sections need the ones they were resolved against (a delta from them): an
    // older link would keep every earlier publication reachable.
    previous.against = null;
    return new ResolvedSections(view, kinds, starts, digests, runs, previous, reused);
}
// LITRYND1: an update relative to a base artifact the browser already installed.
// Page paint and its lines, packet page units and snapshot units are the reuse units: their bytes are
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
// Sections resolved against the base (ResolvedSections `against`) copy its runs: each run's bytes
// are one copy, and so are its directory entries, joined across units between runs whose entries
// are the base's in their places, when there are at least 16 of them (fewer travel literally, as
// an operation costs about an entry). Otherwise units with digests compare
// by digest, so nothing here touches unchanged bytes, and units copied in order from consecutive
// base units are one copy: the operations grow with the changed ranges, not with the units (one
// per unit cost the host 51 ms and 750 KB a keystroke at 550 pages).
export function sectionsDelta(
    base,
    basePublication,
    current,
    { packet = true, baseSections, currentSections } = {},
) {
    base = SectionView.of(base);
    current = SectionView.of(current);
    const ops = [],
        was = sectionHead(base).directory,
        now = sectionHead(current).directory,
        dirStart = current.length - now.length,
        baseDir = base.length - was.length;
    let at = 0,
        copied = 0;
    const literal = (end) => {
        if (end > at) ops.push([0, current.slice(at, end)]);
    };
    // A copy of [start, end) of the current sections from `from` in the base, joined to the last
    // copy when both continue it.
    const copy = (start, end, from) => {
        const op = ops[ops.length - 1];
        if (op && op[0] === 1 && at === start && op[1] + op[2] === from) op[2] += end - start;
        else {
            literal(start);
            ops.push([1, from, end - start]);
        }
        copied += end - start;
        at = end;
    };
    // The worker refers to what it can prove; when many bytes arrived (an edit that moves pages)
    // the units that arrived may still equal some of the base's, and are looked up by digest.
    const runs =
        packet &&
        baseSections &&
        currentSections?.against === baseSections &&
        currentSections.runs.length &&
        current.length - now.length - HEADER - currentSections.reused < 1 << 20
            ? currentSections.runs
            : null;
    if (runs) {
        for (const [first, n, from] of runs) {
            const start = currentSections.starts[first],
                end = currentSections.starts[first + n];
            if (end > start) copy(start, end, baseSections.starts[from]);
        }
        // Runs whose units between them have the base's entries in their places (a unit changed in
        // place keeps its kind and length) copy their entries as one range.
        let entries = null;
        const entryCopy = () => {
            if (entries && entries[1] - entries[0] >= 16)
                copy(
                    dirStart + entries[0] * 16,
                    dirStart + entries[1] * 16,
                    baseDir + entries[2] * 16,
                );
        };
        for (const [first, n, from] of runs) {
            const gap = entries ? first - entries[1] : -1;
            if (
                entries &&
                from - (entries[2] + entries[1] - entries[0]) === gap &&
                (!gap ||
                    now.compare(was, (from - gap) * 16, from * 16, entries[1] * 16, first * 16) ===
                        0)
            )
                entries[1] = first + n;
            else {
                entryCopy();
                entries = [first, first + n, from];
            }
        }
        entryCopy();
        literal(current.length);
    } else {
        const from = baseSections?.units ?? sectionUnits(base),
            to = currentSections?.units ?? sectionUnits(current),
            byKey = known(from, base, packet);
        let last = -1; // The base unit copied last.
        for (const unit of to) {
            if (!unit.kind || unit.end === unit.start) continue;
            const k = unitKey(unit, current);
            let i = byKey.get(k);
            if (i === undefined) continue;
            // Equal units: the one after the last copied keeps the copy going.
            let next = last + 1;
            while (next < from.length && from[next].end === from[next].start) next++;
            if (next !== i && next < from.length && from[next].kind === unit.kind) {
                if (unitKey(from[next], base) === k) i = next;
            }
            copy(unit.start, unit.end, from[i].start);
            last = i;
        }
        // The directory changes only where units did: runs of entries equal to the base's in the
        // same place are copied (at 550 pages it is 487 KB, most of a keystroke's delta); with
        // another number of entries, the common prefix and suffix.
        const same = [];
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
                if (f - e >= 256) same.push([e, baseDir + e, f - e]);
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
            if (prefix >= 256) same.push([0, baseDir, prefix]);
            if (suffix >= 256) same.push([now.length - suffix, base.length - suffix, suffix]);
        }
        if (at <= dirStart)
            for (const [offset, from, length] of same)
                copy(dirStart + offset, dirStart + offset + length, from);
        literal(current.length);
    }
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
