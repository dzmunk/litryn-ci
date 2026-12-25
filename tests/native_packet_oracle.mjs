// Independent packet decoder for transport comparisons, never production code: the text is
// canonical base64 of exactly the declared bytes.
import assert from 'node:assert/strict';
export function packetOracle(native) {
    assert.equal(native.packetEncoding, 'base64-v1');
    assert(
        Number.isSafeInteger(native.packetLength) &&
            native.packetLength > 0 &&
            native.packetLength <= 96000000,
    );
    const out = Buffer.from(native.packet, 'base64');
    assert.equal(out.toString('base64'), native.packet);
    assert.equal(out.length, native.packetLength);
    return out[3] === 19 ? Buffer.from(flatPacket(out)) : out;
}
// Independent reconstruction of the flat v16 records from line units (packet v19), never
// generated from the producer: every field is rebound here by its documented rule
// (OUTPUT). A pure function of a Uint8Array, so browser tests can also evaluate it in
// the page.
export function flatPacket(wire) {
    const fail = (message) => {
        throw Error(message);
    };
    if (wire[3] !== 19) fail('Not a packet v19');
    const view = new DataView(wire.buffer, wire.byteOffset, wire.byteLength),
        u64 = (at) => view.getBigUint64(at, true),
        u32 = (at) => view.getUint32(at, true),
        number = (at) => Number(u64(at));
    if (number(8) !== wire.length) fail('Packet length');
    const pages = number(64),
        lines = number(72),
        components = number(88),
        regions = number(96),
        contributors = number(104),
        framed = number(128) === 1,
        flat = number(136),
        out = new Uint8Array(flat),
        put = new DataView(out.buffer),
        write = (at, n) => put.setBigUint64(at, BigInt.asUintN(64, BigInt(n)), true),
        none = 0xffffffffffffffffn,
        mask = (n) => BigInt.asUintN(64, n);
    const bent = number(144),
        cells = number(120);
    out.set([76, 78, 73, 16, 76, 69, 0, 0]);
    write(8, flat);
    out.set(wire.subarray(16, 136), 16);
    const componentsAt = 152;
    out.set(
        wire.subarray(componentsAt, componentsAt + components * 16),
        136 + pages * 64 + (framed ? lines * 56 : 0),
    );
    const entrySize = (framed ? 40 : 0) + 68;
    // A page's bindings, reading order then cluster, target, group, component and logical: the
    // previous page's plus its head's signed differences, none below zero or past 2^64.
    let pageBindings = [0n, 0n, 0n, 0n, 0n, 0n],
        at = componentsAt + components * 16,
        pageAt = 136,
        boxAt = pageAt + pages * 64,
        regionAt = boxAt + (framed ? lines * 56 : 0) + components * 16,
        contributorAt = regionAt + regions * 104,
        cellAt = contributorAt + contributors * 8,
        // A turned cell's bend follows all the cells: axes as sent, place and anchor plus the
        // extent's left and top.
        bendAt = cellAt + cells * 96,
        bends = 0,
        line = 0,
        contributorBase = 0;
    for (let page = 0; page < pages; page++) {
        const count = u32(at + 64),
            pageRuns = u32(at + 68),
            head = 120 + pageRuns * 52 + count * entrySize;
        pageBindings = pageBindings.map((was, k) => {
            const now = was + BigInt.asIntN(64, u64(at + 72 + k * 8));
            if (now < 0n || now > none) fail('Page bindings');
            return now;
        });
        out.set(wire.subarray(at, at + 64), pageAt);
        pageAt += 64;
        let unit = at + head,
            entry = at + 120 + pageRuns * 52;
        for (let run = 0; run < pageRuns; run++) {
            // A run's bindings: the page's plus its own, its reading order's a signed difference.
            const order = pageBindings[0] + BigInt.asIntN(64, u64(at + 120 + run * 48)),
                binding = (k) => (k ? pageBindings[k] + u64(at + 120 + run * 48 + k * 8) : order),
                runLines = u32(at + 120 + pageRuns * 48 + run * 4);
            if (order < 0n || order > none) fail('Run order');
            for (let i = 0; i < runLines; i++, line++, entry += entrySize) {
                let e = entry;
                if (framed) {
                    out.set(wire.subarray(e, e + 32), boxAt);
                    write(boxAt + 32, page);
                    write(boxAt + 40, binding(0) + BigInt(u32(e + 32)));
                    write(boxAt + 48, u32(e + 36));
                    boxAt += 56;
                    e += 40;
                }
                // The extent's left and top plus a record's offsets, its right and bottom less them;
                // the line's bases are its run's plus its own offsets.
                const extent = [0, 1, 2, 3].map((k) => u64(e + k * 8)),
                    [cluster, target, group, component, logical] = [0, 1, 2, 3, 4].map(
                        (k) => binding(k + 1) + BigInt(u32(e + 32 + k * 4)),
                    ),
                    lineRegions = u32(e + 52),
                    lineContributors = u32(e + 56),
                    lineCells = u32(e + 60),
                    lineBends = u32(e + 64),
                    bounds = (p, o) => {
                        write(o, mask(extent[0] + u64(p)));
                        write(o + 8, mask(extent[1] + u64(p + 8)));
                        write(o + 16, mask(extent[2] - u64(p + 16)));
                        write(o + 24, mask(extent[3] - u64(p + 24)));
                    };
                let contributor = unit + lineRegions * 52,
                    taken = 0;
                for (let r = 0; r < lineRegions; r++, unit += 52) {
                    const packed = u32(unit + 48),
                        state = packed >>> 16,
                        first = u32(unit + 36),
                        n = u32(unit + 40);
                    if (first !== taken) fail('Contributors out of order');
                    bounds(unit, regionAt);
                    write(regionAt + 32, page);
                    write(regionAt + 40, line);
                    write(
                        regionAt + 48,
                        u32(unit + 32) === 0xffffffff ? none : cluster + BigInt(u32(unit + 32)),
                    );
                    write(regionAt + 56, contributorBase + first);
                    write(regionAt + 64, n);
                    write(regionAt + 72, packed & 255);
                    write(regionAt + 80, (packed >>> 8) & 255);
                    write(regionAt + 88, state);
                    write(regionAt + 96, state === 1 ? target + BigInt(u32(unit + 44)) : 0);
                    regionAt += 104;
                    taken += n;
                }
                if (taken !== lineContributors) fail('Line contributors');
                for (let k = 0; k < lineContributors; k++, contributor += 4) {
                    write(contributorAt, component + BigInt(u32(contributor)));
                    contributorAt += 8;
                }
                unit = contributor;
                for (let c = 0; c < lineCells; c++, unit += 56) {
                    write(cellAt, target + BigInt(u32(unit)));
                    write(cellAt + 8, page);
                    write(cellAt + 16, line);
                    write(
                        cellAt + 24,
                        u32(unit + 4) === 0xffffffff ? none : cluster + BigInt(u32(unit + 4)),
                    );
                    write(cellAt + 32, logical + BigInt(u32(unit + 8)));
                    write(cellAt + 40, u32(unit + 12));
                    bounds(unit + 24, cellAt + 48);
                    write(cellAt + 80, u32(unit + 20));
                    write(cellAt + 88, group + BigInt(u32(unit + 16)));
                    cellAt += 96;
                }
                for (let b = 0; b < lineBends; b++, unit += 64, bendAt += 64) {
                    out.set(wire.subarray(unit, unit + 32), bendAt);
                    for (let k = 0; k < 4; k++)
                        write(bendAt + 32 + k * 8, mask(extent[k % 2] + u64(unit + 32 + k * 8)));
                }
                bends += lineBends;
                contributorBase += lineContributors;
            }
        }
        at = unit;
    }
    if (at !== wire.length || line !== lines || bends !== bent) fail('Packet tail');
    return out;
}
export function base64Packet(bytes) {
    return {
        packetEncoding: 'base64-v1',
        packetLength: bytes.length,
        packet: Buffer.from(bytes).toString('base64'),
    };
}
// Independent rebinding of snapshot 6 units to the version 3 form, by the documented rules: each
// story's bindings and the edit targets are units of entries ending with null, every binding
// less the previous one and every target's start less the previous target's end, and its
// contexts units of contexts, a basis in its own unit written as -(1 + its place there).
export function flatSnapshot(data) {
    if (data?.version !== 6) return data;
    const sum = (base, relative) => String(BigInt(base) + BigInt(relative));
    const entries = (units) => {
        assert.equal(units.at(-1), null);
        return units.slice(0, -1).flat();
    };
    let end = 0;
    const edits = entries(data.native.edits).map(([start, length, ...rest]) => {
        const at = end + start;
        end = at + length;
        return [at, length, ...rest];
    });
    const out = {
        ...data,
        version: 3,
        native: { ...data.native, edits },
        source: data.sourceChunks.slice(0, -1).join(''),
    };
    delete out.sourceChunks;
    out.stories = data.stories.map((story) => {
        // Contexts in units, a basis in its own unit as -(1 + its place there).
        const contexts = [];
        assert.equal(story.contexts.at(-1), null);
        for (const unit of story.contexts.slice(0, -1)) {
            const first = contexts.length;
            for (const c of unit)
                contexts.push({
                    ...c,
                    suppliers: c.suppliers.map(([a, b, d, basis]) => [
                        a,
                        b,
                        d,
                        basis !== null && basis < 0 ? first - basis - 1 : basis,
                    ]),
                });
        }
        const flat = { ...story, contexts, text: '', paragraphs: [], items: [], mappings: [] };
        delete flat.bindings;
        delete flat.chunks;
        const bindings = [];
        let base = ['0', 0, 0, 0];
        for (const b of entries(story.bindings)) {
            base = [sum(base[0], b[0]), base[1] + b[1], base[2] + b[2], base[3] + b[3]];
            bindings.push(base);
        }
        assert.equal(bindings.length, story.chunks.length - 1);
        let logical = 0;
        story.chunks.slice(0, -1).forEach((chunk, at) => {
            const [source, occurrence, construction, context] = bindings[at];
            if (chunk.p) {
                const [start, length, item, items, mapping, mappings] = chunk.p;
                flat.paragraphs.push([
                    logical + start,
                    length,
                    flat.items.length + item,
                    items,
                    flat.mappings.length + mapping,
                    mappings,
                ]);
            }
            for (const [start, length, itemContext, kind] of chunk.i)
                flat.items.push([logical + start, length, context + itemContext, kind]);
            for (const m of chunk.m)
                flat.mappings.push({
                    start: logical + m[0],
                    length: m[1],
                    component: m[2],
                    domain: m[3],
                    occurrence: occurrence + m[4],
                    referenceCall: m[5],
                    construction: construction + m[6],
                    context: context + m[7],
                    // Less the chunk's base only for a source position (authored or trivia).
                    source: [sum(m[3] === 0 || m[3] === 2 ? source : '0', m[8]), m[9]],
                    generated: [m[10], m[11]],
                });
            flat.text += chunk.t;
            logical += chunk.t.length / 2;
        });
        return flat;
    });
    return out;
}
