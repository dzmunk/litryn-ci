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
    return Buffer.from(flatPacket(out));
}
// A page's own unit of a publication packet, at the start of `bytes` (OUTPUT): how long it is, and
// how many lines each of the page's runs has. The units of these follow it, a run's own and then
// one a line.
export function pageUnit(bytes) {
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength),
        [runs, copies, components] = [68, 72, 76].map((at) => view.getUint32(at, true)),
        first = 80 + 20 * copies + 8 * components;
    return {
        length: first + 72 * runs,
        lines: Array.from({ length: runs }, (_, k) => view.getUint32(first + 72 * k + 8, true)),
    };
}
// Independent reconstruction of the flat packet's bytes from a publication packet's units, never
// generated from the producer: every field is put back here by its documented rule (OUTPUT). A flat
// packet, and bytes that are no packet, stay as they are. A pure function of a Uint8Array, so
// browser tests can also evaluate it in the page.
export function flatPacket(wire) {
    const fail = (message) => {
        throw Error(message);
    };
    const version = wire[0] === 76 && wire[1] === 78 && wire[2] === 73 ? wire[3] : 16;
    if (version === 16) return wire;
    if (version !== 21) fail('A packet of another version');
    const view = new DataView(wire.buffer, wire.byteOffset, wire.byteLength),
        u64 = (at) => view.getBigUint64(at, true),
        u32 = (at) => view.getUint32(at, true),
        number = (at) => Number(u64(at)),
        none32 = 0xffffffff,
        none = 0xffffffffffffffffn,
        mask = (n) => BigInt.asUintN(64, n);
    if (number(8) !== wire.length) fail('Packet length');
    const pages = number(64),
        lines = number(72),
        components = number(88),
        regions = number(96),
        contributors = number(104),
        targets = number(112),
        cells = number(120),
        framed = number(128) === 1,
        bent = number(136),
        written = number(144),
        copyFrame = number(152),
        noted = number(160),
        flat =
            136 +
            pages * 64 +
            (framed ? lines * 56 : 0) +
            components * 16 +
            regions * 104 +
            contributors * 8 +
            cells * 96 +
            bent * 64,
        out = new Uint8Array(flat),
        put = new DataView(out.buffer),
        write = (at, n) => put.setBigUint64(at, BigInt.asUintN(64, BigInt(n)), true);
    out.set([76, 78, 73, 16, 76, 69, 0, 0]);
    write(8, flat);
    out.set(wire.subarray(16, 136), 16);
    let pageAt = 136,
        boxAt = pageAt + pages * 64,
        componentAt = boxAt + (framed ? lines * 56 : 0),
        regionAt = componentAt + components * 16,
        contributorAt = regionAt + regions * 104,
        cellAt = contributorAt + contributors * 8,
        // A turned cell's bend follows all the cells: axes as sent, place and anchor plus the
        // extent's left and top.
        bendAt = cellAt + cells * 96,
        bends = 0,
        line = 0,
        contributorBase = 0,
        at = 168;
    // What the texts so far count, where the next one's numbers start: lines, targets, navigation
    // groups and components; and the frame after the last copy's.
    let counted = [0, 0, 0, 0],
        nextFrame = copyFrame;
    const ORDER = 0,
        FRAME = 1,
        CLUSTER = 2;
    // `count` texts from their counts and then their components: per text what its numbers have
    // come to, in the order a run states them (its place in the text from zero). A written text's
    // frame is its first run's, a copy's stands after the copies' before it.
    const texts = (count, copies) => {
        const last = [];
        let tree = at + count * 20;
        for (let t = 0; t < count; t++, at += 20) {
            const [l, g, n, c, f] = [0, 4, 8, 12, 16].map((k) => u32(at + k)),
                first = counted[3],
                frame = copies ? (nextFrame + f) >>> 0 : f;
            if (copies && l) nextFrame = frame + 1;
            last.push([counted[0], frame, 0, counted[1], counted[2], counted[3], 0].map(BigInt));
            for (let i = 0; i < c; i++, tree += 8, componentAt += 16) {
                const parent = u32(tree);
                write(componentAt, parent === none32 ? none : first + parent);
                write(componentAt + 8, first + u32(tree + 4));
            }
            counted = [counted[0] + l, counted[1] + g, counted[2] + n, counted[3] + c];
        }
        at = tree;
        return last;
    };
    const writtenTexts = texts(written, false);
    // Per written text with notes, what their numbers have come to: they start in the text's own.
    const writtenNotes = [];
    for (let i = 0; i < noted; i++, at += 28) {
        const [text, order, frame, target, group, component, place] = [0, 1, 2, 3, 4, 5, 6].map(
                (k) => u32(at + 4 * k),
            ),
            from = writtenTexts[text];
        if (!from || text < writtenNotes.length) fail('Texts with notes');
        writtenNotes[text] = [order, 0, 0, target, group, component, place].map(
            (n, k) => from[k] + BigInt(n),
        );
        writtenNotes[text][FRAME] = BigInt(frame);
    }
    let text = 0,
        cluster = 0n; // Counted through every text together.
    const entrySize = (framed ? 32 : 0) + 68;
    for (let page = 0; page < pages; page++) {
        out.set(wire.subarray(at, at + 64), pageAt);
        pageAt += 64;
        const [count, pageRuns, copies] = [64, 68, 72].map((k) => u32(at + k)),
            copyComponents = u32(at + 76),
            before = counted[3];
        at += 80;
        const copied = texts(copies, true);
        if (counted[3] - before !== copyComponents) fail('Copies and their components');
        const firstLine = line;
        let run = at;
        at += pageRuns * 72;
        for (let k = 0; k < pageRuns; k++, run += 72) {
            const copy = u32(run + 4),
                runLines = u32(run + 8),
                ofNotes = u32(run + 12);
            if (ofNotes > 1) fail('A run of neither a text nor its notes');
            // The entries of the run's lines, then what each of these lines holds.
            let entry = at,
                unit = entry + runLines * entrySize;
            text += copy ? 0 : view.getInt32(run, true);
            const last = copy ? copied[copy - 1] : (ofNotes ? writtenNotes : writtenTexts)[text];
            if (!last) fail('A run of no text');
            // The smallest of each number, and what they come to, a line at a time.
            const low = last.map((n, i) =>
                    mask((i === CLUSTER ? cluster : n) + u64(run + 16 + i * 8)),
                ),
                seen = low.map(() => null),
                see = (i, n) => {
                    if (n < low[i] || n >= none) fail('A number below its run');
                    seen[i] ??= [n, n];
                    if (n < seen[i][0]) seen[i][0] = n;
                    if (n > seen[i][1]) seen[i][1] = n;
                    return n;
                };
            for (let i = 0; i < runLines; i++, line++, entry += entrySize) {
                let e = entry;
                const order = see(ORDER, low[ORDER] + BigInt(i)),
                    frame = see(FRAME, low[FRAME]);
                if (framed) {
                    out.set(wire.subarray(e, e + 32), boxAt);
                    write(boxAt + 32, page);
                    write(boxAt + 40, order);
                    write(boxAt + 48, frame);
                    boxAt += 56;
                    e += 32;
                }
                // The extent's left and top plus a record's offsets, its right and bottom less them;
                // the line's numbers are its run's plus its own offsets.
                const extent = [0, 1, 2, 3].map((j) => u64(e + j * 8)),
                    of = (j, relative) =>
                        see(j, low[j] + BigInt(u32(e + 24 + j * 4)) + BigInt(relative)),
                    [TARGET, GROUP, COMPONENT, PLACE] = [3, 4, 5, 6],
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
                        u32(unit + 32) === none32 ? none : of(CLUSTER, u32(unit + 32)),
                    );
                    write(regionAt + 56, contributorBase + first);
                    write(regionAt + 64, n);
                    write(regionAt + 72, packed & 255);
                    write(regionAt + 80, (packed >>> 8) & 255);
                    write(regionAt + 88, state);
                    write(regionAt + 96, state === 1 ? of(TARGET, u32(unit + 44)) : 0);
                    regionAt += 104;
                    taken += n;
                }
                if (taken !== lineContributors) fail('Line contributors');
                for (let c = 0; c < lineContributors; c++, contributor += 4) {
                    write(contributorAt, of(COMPONENT, u32(contributor)));
                    contributorAt += 8;
                }
                unit = contributor;
                for (let c = 0; c < lineCells; c++, unit += 56) {
                    write(cellAt, of(TARGET, u32(unit)));
                    write(cellAt + 8, page);
                    write(cellAt + 16, line);
                    write(
                        cellAt + 24,
                        u32(unit + 4) === none32 ? none : of(CLUSTER, u32(unit + 4)),
                    );
                    write(cellAt + 32, of(PLACE, u32(unit + 8)));
                    write(cellAt + 40, u32(unit + 12));
                    bounds(unit + 24, cellAt + 48);
                    write(cellAt + 80, u32(unit + 20));
                    write(cellAt + 88, of(GROUP, u32(unit + 16)));
                    cellAt += 96;
                }
                for (let b = 0; b < lineBends; b++, unit += 64, bendAt += 64) {
                    out.set(wire.subarray(unit, unit + 32), bendAt);
                    for (let j = 0; j < 4; j++)
                        write(bendAt + 32 + j * 8, mask(extent[j % 2] + u64(unit + 32 + j * 8)));
                }
                bends += lineBends;
                contributorBase += lineContributors;
            }
            seen.forEach((range, i) => {
                if (range ? range[0] !== low[i] : u64(run + 16 + i * 8))
                    fail("A run's smallest numbers");
                if (range && i === CLUSTER) cluster = range[1];
                else if (range) last[i] = range[1];
            });
            at = unit;
        }
        if (line - firstLine !== count) fail("A page's lines");
    }
    if (at !== wire.length || line !== lines || bends !== bent) fail('Packet tail');
    if (counted[1] !== targets || counted[3] !== components || (framed && counted[0] !== lines))
        fail("The texts' counts");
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
