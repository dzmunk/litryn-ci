import assert from 'node:assert/strict';
import fs from 'node:fs';
import { decodeResponse } from '../apps/editor/host/protocol.mjs';
import { Pieces } from '../apps/editor/host/source_pieces.mjs';
import { BUILT_IN_PAINTS, decodePublishing } from '../apps/editor/host/publishing.mjs';
import { imagePayload, treePayload } from '../apps/editor/host/session.mjs';
import { parseSnapshot, decimalIdentity, elementTarget } from '../apps/editor/src/protocol.ts';
import { hostFixed, parseAnswer } from '../apps/editor/src/replies.ts';
import { BLENDS, FIT_OUTCOMES, FLOW_OUTCOMES } from '../apps/editor/host/protocol_constants.mjs';

// Independently authored offsets: do not import generated field constants here.
const fixture = () => {
    const bytes = Buffer.alloc(2040 + 3 + 3);
    for (const [word, value] of [
        [0, 35],
        [1, 2],
        [2, 17],
        [3, 9],
        [4, 8],
        [5, 0],
        [6, 1],
        [7, 9],
        [8, 7],
        [12, 9],
        [16, 3],
        [17, 3],
        [20, 9],
        [27, 8],
        [40, 18446744073709551615n],
    ])
        bytes.writeBigUInt64BE(BigInt(value), word * 8);
    bytes.set([0xef, 0xbb, 0xbf], 2040); // exact source bytes are never decoded
    bytes.set(Buffer.from('Aé'), 2043);
    return bytes;
};
const decode = (b) => decodeResponse(b, { protocol: 35, op: 2 });
const r = decode(fixture());
assert.equal(r.document, '17');
assert.equal(r.revision, '8');
assert.equal(r.snapshot, '18446744073709551615');
assert.equal(r.projection, 'Aé');
assert.equal(r.source, '77u/');
assert.equal(r.committed, true);
assert.equal(r.derivedStatus, 9);
assert.equal(r.renderStatus, 9); // committed, not renderable
assert.throws(() => decode(fixture().subarray(0, 2039)), /Truncated/);
assert.throws(() => decode(fixture().subarray(0, 2045)), /Contradictory/);
assert.throws(() => decode(Buffer.concat([fixture(), Buffer.alloc(1)])), /Contradictory/);
for (const [word, value] of [
    [0, 18],
    [1, 3],
    [16, 1048577],
    [46, 65],
    [128, 256],
    [139, 17],
]) {
    const b = fixture();
    b.writeBigUInt64BE(BigInt(value), word * 8);
    assert.throws(() => decode(b), /Contradictory/);
}
for (const [word, value] of [
    [6, 2],
    [14, 3],
    [35, 4],
]) {
    const b = fixture();
    b.writeBigUInt64BE(BigInt(value), word * 8);
    assert.throws(() => decode(b), /boolean|flag/);
}
// Word 189: the stories no frame places, any number a count holds exactly.
{
    const many = fixture();
    many.writeBigUInt64BE(5000n, 189 * 8);
    assert.equal(decode(many).flow.unplaced, 5000);
}
const badUtf8 = fixture();
badUtf8[2043] = 255;
assert.throws(() => decode(badUtf8), /UTF-8/);
// Words 244-250: a replacement of the last reply's source (EDITOR_APP "Source replacements"):
// whether it replaces, the source's kept bytes at each end, the projection's kept bytes and its
// kept UTF-16 units at each end; the carried bytes are what lies between.
{
    const replacement = (words, carried, text, atoms = []) => {
        const b = Buffer.alloc(2040 + carried.length + text.length + 8 * atoms.length);
        for (const [word, value] of [
            [0, 35],
            [1, 2],
            [2, 17],
            [13, 4],
            [16, carried.length],
            [17, text.length],
            [40, 18446744073709551615n],
            ...words,
        ])
            b.writeBigUInt64BE(BigInt(value), word * 8);
        carried.copy(b, 2040);
        text.copy(b, 2040 + carried.length);
        atoms.forEach((n, i) =>
            b.writeBigUInt64BE(BigInt(n), 2040 + carried.length + text.length + 8 * i),
        );
        return b;
    };
    const base = {
        bytes: Pieces.bytes(Buffer.from([0xff, 0x41, 0x00, 0x42])),
        projection: Pieces.text('x\u{1f600}y'),
        atoms: [0, 0, 1, 3, 2, 1],
        problems: [],
    };
    const kept = [
        [244, 1],
        [245, 1],
        [246, 1],
        [247, 5],
        [248, 0],
        [249, 3],
        [250, 0],
    ];
    const replaced = (words, b = base) =>
        decodeResponse(replacement(words, Buffer.from([0x10, 0x11]), Buffer.from('z')), {
            protocol: 35,
            op: 2,
            base: b,
        });
    const r = replaced(kept);
    // Arbitrary bytes and a surrogate pair rebuild exactly.
    assert.deepEqual([...Buffer.from(r.source, 'base64')], [0xff, 0x10, 0x11, 0x42]);
    assert.equal(r.projection, 'x\u{1f600}z');
    assert.throws(() => replaced(kept, null), /without a base/);
    assert.throws(() => replaced([...kept, [245, 4]]), /Invalid native source replacement/);
    assert.throws(() => replaced([...kept, [249, 5]]), /Invalid native source replacement/);
    assert.throws(() => replaced([...kept, [249, 2]]), /Invalid native projection/);
    assert.throws(() => replaced([...kept, [244, 2]]), /Invalid native source replacement/);
    assert.throws(() => replaced([...kept, [244, 0]]), /Invalid native source replacement/);
    // Words 252-254: the atoms kept of the base's at each end and how many records of three words
    // (unit, first byte, length) follow the projection; the kept end moves by the change in units
    // and bytes.
    const atoms = (words, records) =>
        decodeResponse(
            replacement(
                [...kept, [252, words[0]], [253, words[1]], [254, records.length / 3]],
                Buffer.from([0x10, 0x11]),
                Buffer.from('z'),
                records,
            ),
            { protocol: 35, op: 2, base },
        ).atoms;
    assert.deepEqual(r.atoms, []);
    assert.deepEqual(atoms([1, 0], [3, 3, 1]), [0, 0, 1, 3, 3, 1]);
    assert.deepEqual(atoms([0, 1], []), [3, 2, 1]);
    assert.deepEqual(atoms([1, 1], []), [0, 0, 1, 3, 2, 1]);
    for (const [words, records] of [
        [[2, 1], []], // more kept than the base holds
        [
            [1, 0],
            [4, 3, 1],
        ], // past the projection
        [
            [1, 0],
            [3, 3, 2],
        ], // past the source
        [
            [1, 0],
            [3, 3, 0],
        ], // no bytes
        [
            [1, 0],
            [0, 0, 1],
        ], // out of order
    ])
        assert.throws(() => atoms(words, records), /Invalid native atoms/);
    // Words 46, 213 and 214: how many problems there are, how many changes of three words follow
    // (more that stay, that go, that come) and how many records of eleven that come: code, first
    // byte and length, UTF-16 range, then page, frame and box, or no page. The base's move with
    // the replacement, bytes 1 to 3 and unit 3: the first stays, the second goes and the last, a
    // warning at the end, is a byte further on.
    const none = 18446744073709551615n;
    const [first, second, last] = [
        { code: 2005, at: 0, length: 1, from: 0, to: 1 },
        { code: 3018, at: 1, length: 1, from: 3, to: 4 },
        { code: 4002, at: 4, length: 0, from: 4, to: 4 },
    ];
    const moved = { ...last, at: 5 };
    const problems = (count, changes, records = []) =>
        decodeResponse(
            replacement(
                [...kept, [46, count], [213, changes.length / 3], [214, records.length / 11]],
                Buffer.from([0x10, 0x11, 0x12]),
                Buffer.from('z'),
                [...changes, ...records.map((n) => BigInt.asUintN(64, BigInt(n)))],
            ),
            { protocol: 35, op: 2, base: { ...base, problems: [first, second, last] } },
        ).problems;
    const come = (from, length, to) => [3035, from, length, 3, to, none, none, 0, 0, 0, 0];
    assert.deepEqual(problems(2, []), [first, moved]);
    assert.deepEqual(problems(3, [1, 0, 1], come(1, 2, 4)), [
        first,
        { code: 3035, at: 1, length: 2, from: 3, to: 4 },
        moved,
    ]);
    const box = [1n << 31n, -(1n << 31n), 3n << 32n, 0];
    assert.deepEqual(problems(2, [0, 1, 1], [3018, 0, 0, 0, 0, 2, none, ...box]), [
        {
            code: 3018,
            ...{ at: 0, length: 0, from: 0, to: 0 },
            mark: { page: 2, frame: null, box: [0.5, -0.5, 3, 0] },
        },
        moved,
    ]);
    for (const [count, changes, records] of [
        [3, []], // another count
        [0, [0, 3, 0]], // more gone than there are
        [2, [3, 0, 0]], // more kept
        [2, [0, 0, 1]], // one that never came
        [3, [0, 0, 0], come(1, 2, 4)], // one that came unasked
        [3, [2, 0, 1], come(1, 2, 4)], // an error behind a warning
        [3, [1, 0, 1], come(1, 5, 4)], // past the source
        [3, [1, 0, 1], come(1, 2, 5)], // past the projection
    ])
        assert.throws(() => problems(count, changes, records), /Contradictory problem/);
}
// Source pieces (host/source_pieces.mjs): replacements equal the joined oracle over random edits,
// keep the base's pieces as views rather than copying the source, and stay bounded in count.
{
    let seed = 11;
    const random = (n) => (seed = (seed * 1103515245 + 12345) % 2 ** 31) % n;
    let bytes = Buffer.from('a'.repeat(20000)),
        text = 'b'.repeat(20000),
        bytePieces = Pieces.bytes(Buffer.from(bytes)),
        textPieces = Pieces.text(text);
    for (let i = 0; i < 2000; i++) {
        const at = random(bytes.length + 1),
            cut = Math.min(bytes.length - at, random(3)),
            middle = Buffer.from(Array.from({ length: random(4) }, () => 97 + random(26)));
        bytes = Buffer.concat([bytes.subarray(0, at), middle, bytes.subarray(at + cut)]);
        bytePieces = bytePieces.replace(at, at + cut, middle);
        const from = random(text.length + 1),
            to = from + Math.min(text.length - from, random(3)),
            inserted = middle.toString('latin1') + '\u{1f600}'.slice(0, random(3));
        text = text.slice(0, from) + inserted + text.slice(to);
        textPieces = textPieces.replace(from, to, inserted);
        assert.ok(bytePieces.count <= 64 && textPieces.count <= 64, 'bounded pieces');
        if (i % 97 === 0) {
            const a = random(bytes.length + 1),
                b = a + random(bytes.length + 1 - a);
            assert.deepEqual(bytePieces.slice(a, b), bytes.subarray(a, b));
            assert.equal(textPieces.slice(from, to + 3), text.slice(from, to + 3));
        }
    }
    assert.equal(bytePieces.length, bytes.length);
    assert.deepEqual(bytePieces.whole(), bytes);
    assert.equal(textPieces.whole(), text);
    assert.equal(bytePieces.count, 1, 'a source read whole is held as that one piece');
    // A keystroke against a megabyte source keeps both ends as views of it.
    const large = Buffer.alloc(1 << 20, 0x61),
        typed = Pieces.bytes(large).replace(500000, 500000, Buffer.from('z'));
    assert.equal(typed.count, 3);
    assert.equal(typed.slice(0, 10).buffer, large.buffer);
    assert.equal(typed.slice(500000, 500001).toString(), 'z');
}
// Words 186-190: continuation outcome 0 ready, 1 limit; failing flow (all ones: none);
// composition passes; unplaced stories; frame fit result.
assert.deepEqual(r.flow, { outcome: 'ready', failed: 0, passes: 0, unplaced: 0 });
{
    const b = fixture();
    b.writeBigUInt64BE(1n, 186 * 8);
    b.writeBigUInt64BE(18446744073709551615n, 187 * 8);
    b.writeBigUInt64BE(2n, 188 * 8);
    assert.deepEqual(decode(b).flow, { outcome: 'limit', failed: null, passes: 2, unplaced: 0 });
}
// The fit outcome is named from the engine's own enumeration (litryn_frame_fit_outcome), as the
// generated names read it from its header, and so is the continuation's: every value names one.
for (const [value, name] of FIT_OUTCOMES.entries()) {
    const b = fixture();
    b.writeBigUInt64BE(BigInt(value), 190 * 8);
    assert.equal(decode(b).fit.outcome, name);
}
assert.deepEqual(FLOW_OUTCOMES, ['ready', 'limit']);
for (const [word, value] of [
    [186, FLOW_OUTCOMES.length],
    [189, BigInt(Number.MAX_SAFE_INTEGER) + 1n],
    [190, FIT_OUTCOMES.length],
    [190, 1n << 24n],
]) {
    const b = fixture();
    b.writeBigUInt64BE(BigInt(value), word * 8);
    assert.throws(() => decode(b), /Contradictory/);
}
assert(decimalIdentity('18446744073709551615'));
assert(!decimalIdentity('18446744073709551616'));
const browser = {
    ...r,
    name: 'fixture.litryn',
    nameVersion: '1',
    untouched: null,
    preview: 'outdated',
    artifact: null,
    protocols: { app: 8 },
};
assert.equal(parseSnapshot(browser).committed, true);
for (const reason of [null, 'unassigned']) {
    const paste = { reason, name: '', problem: null };
    assert.throws(() => parseSnapshot({ ...browser, paste }), /paste reason/);
}
assert.throws(() => parseSnapshot({ ...browser, revision: 8 }), /identity/);
assert.throws(
    () =>
        parseSnapshot({
            ...browser,
            artifact: { url: 'artifact', revision: '8', publication: '1', generation: 1 },
        }),
    /publication/,
);
assert.throws(() => parseSnapshot({ ...browser, protocols: { app: 5 } }), /protocol/);
{
    // The page reads what the host lawfully sends at any length: a chapter's path, the reason a
    // project cannot be written, a project's profile (DEVELOPMENT "No artificial limits"). The
    // path's form is the host's (projectLibraryPathAllowed), where the book is opened. The
    // profile and the reason are the lease's reply's alone (replies.ts `hostFixed`).
    const deep = `${'part/'.repeat(80)}chapter.litryn`;
    const book = { main: 'book.litryn', path: deep };
    assert.deepEqual(parseSnapshot({ ...browser, book }).book, book);
    const said = 'x'.repeat(4096);
    const profile = Buffer.alloc(100000, 1).toString('base64');
    const leased = { ...browser, policies: {}, projectProfile: null, projectError: said };
    assert.equal(hostFixed(leased).projectError, said);
    assert.equal(hostFixed({ ...leased, projectProfile: profile }).projectProfile, profile);
    for (const fixed of [
        { policies: undefined },
        { projectProfile: 'WA==\n' },
        { projectProfile: undefined },
        { projectError: undefined },
    ])
        assert.throws(() => hostFixed({ ...leased, ...fixed }));
    assert.throws(() =>
        parseSnapshot({ ...browser, book: { main: 'a.litryn', path: 'a.litryn' } }),
    );
}
console.log(
    'PASS independent wire and browser fixtures: exact bytes/u64, framing, identity, limits, flags, UTF-8 and committed render failure',
);

// Independent publishing bytes, authored as header104/page176/story88/frame248/
// style192 literals. graphResponse widens them to the current layout: header 104 words 0-7
// (version to styles), then furniture, instances, graphics and images (authored at 72-96, the
// authored word 64 is always zero), flows, generated frames, owners, nodes, layers, shapes,
// values, bindings and fonts: 168 bytes; page 176: its first 160 bytes, then flow and
// occurrence, then 128 bytes of label and numbering; story 88 flow; frame 248 generated, flow,
// occurrence, tree node and column balance; style 192 its `for:` selector
// (88 bytes, zero: none), its paragraph box's properties (8 bytes, zero: none) and the spans of
// the values it writes (STYLE_VALUES bytes, zero: none written). Records after
// the authored 808 bytes are written in the current layout.
// This fixture has no flows.
const NONE = 18446744073709551615n;
// A style's paragraph fields, LITRYN_PUBLISHING_PARAGRAPH_FIELDS, and its character properties.
const PARAGRAPH_FIELDS = 32,
    CHARACTER_PROPERTIES = 29;
// A style's written values: a mask, then a span of 16 bytes for each paragraph field, character
// property and box property (5), then the whole declaration.
const STYLE_VALUES = 16 + (PARAGRAPH_FIELDS + CHARACTER_PROPERTIES + 5 + 1) * 16;
const withContinuation = (old, placed) => {
    // A frame record holds its bounds' start too, 16 bytes more, and its
    // first-baseline's length, an exact-inch triple, zero. A story's and a style's
    // records hold no composer word: the composer is composition.
    const b = Buffer.alloc(old.length + 64 + 8 + 32 + 96 + 8 + 16 + 24 - 16 + STYLE_VALUES);
    old.copy(b, 0, 0, 64);
    old.copy(b, 64, 72, 104);
    // One owner and one node follow a placed graphic or image: its tree node is required.
    if (placed) {
        b.writeBigUInt64BE(1n, 112);
        b.writeBigUInt64BE(1n, 120);
    }
    old.copy(b, 168, 104, 264);
    // The story: its id and first frame, then its style (the fixture's composer word dropped).
    old.copy(b, 344, 280, 352);
    old.copy(b, 416, 360, 368);
    old.copy(b, 432, 368, 616);
    // A truncated fixture stays truncated: the decoder must refuse it. The style's composer word
    // (at 768) is dropped.
    old.copy(b, 760, 616, Math.min(768, old.length));
    if (old.length > 776) old.copy(b, 912, 776, Math.min(808, old.length));
    if (old.length > 808) old.copy(b, 1040 + STYLE_VALUES, 808);
    b.writeBigUInt64BE(1n, 432 + 304 + 8);
    b.writeBigUInt64BE(NONE, 168 + 160);
    b.writeBigUInt64BE(NONE, 344 + 80);
    b.writeBigUInt64BE(NONE, 432 + 256);
    b.writeBigUInt64BE(NONE, 432 + 272);
    // A page record ends with its label and its producer's numbering as authored: the label "1"
    // (a name on the wire), numbering unset, no prefix (a name on the wire).
    const label = Buffer.alloc(128);
    label.write('1', 0);
    // Then its bleed's right, bottom and left, its slug and its margins by edge: eleven exact
    // zeros (zero over one).
    const edges = Buffer.alloc(264);
    for (let k = 0; k < 11; ++k) edges.writeBigUInt64BE(1n, k * 24 + 8);
    return old.length >= 104 + 176
        ? Buffer.concat([b.subarray(0, 344), label, edges, b.subarray(344)])
        : b;
};
const graphFixture = () => {
    const b = Buffer.alloc(104 + 176 + 88 + 248 + 192);
    const put = (at, n) => b.writeBigUInt64BE(BigInt(n), at);
    for (const [at, n] of [
        [0, 1],
        [32, 1],
        [40, 1],
        [48, 1],
        [56, 1],
    ])
        put(at, n);
    b.write('page', 104);
    b.write('story', 280);
    b.write('frame', 368);
    for (const at of [168, 192, 240, 472, 496, 520, 544, 568, 592]) put(at + 8, 1);
    put(168, 8);
    put(192, 10);
    put(352, 1);
    put(448, 18446744073709551615n);
    put(456, 1);
    put(464, 7);
    put(472, 18446744073709551615n);
    put(480, 2);
    put(488, 0);
    put(520, 3);
    put(544, 5);
    b.write('body', 616);
    put(680, 18446744073709551615n);
    // Leading, break-before, keep-with-next, orphans and widows.
    put(688, 121);
    put(696, 1);
    put(704, 4);
    put(728, 1);
    put(752, 1);
    put(776, 3);
    put(784, 1);
    put(792, 2);
    put(800, 3);
    return b;
};
// A graph ends with the document's identity and CMYK profile, five zero lengths for none, then its
// layers: a zero count for none; then its baseline grid, increment and
// start each a numerator and a denominator (zero over one: none); then the size a page writing
// none takes, width and height the same (A4 by default).
// Then the paper's colour: unset, 0, no name (80 bytes). Then the
// counts of artworks' inputs and of the values uses give them, zero, and their records. Then the
// headers and footers written: a zero count for none.
const A4 = [1050n, 127n, 1485n, 127n];
const gridTail = (increment = [0n, 1n], start = [0n, 1n], inputs = Buffer.alloc(16), size = A4) => {
    const tail = Buffer.alloc(32 + 32 + 80);
    [...increment, ...start, ...size].forEach((word, k) => tail.writeBigUInt64BE(word, k * 8));
    return Buffer.concat([tail, inputs, Buffer.alloc(8)]);
};
const graphResponse = (old, placed = false, grid = gridTail()) => {
    const graph = old.length
        ? Buffer.concat([withContinuation(old, placed), Buffer.alloc(48 + 8), grid])
        : old;
    const b = Buffer.alloc(2040 + graph.length);
    b.writeBigUInt64BE(35n, 0);
    b.writeBigUInt64BE(24n, 8);
    b.writeBigUInt64BE(BigInt(graph.length), 1432);
    graph.copy(b, 2040);
    return b;
};
const placedResponse = (old) => graphResponse(old, true);
// The fixtures author each name as a 64-byte field in its record. On the wire a record is its
// names, then its words, and a name is its byte length, then its bytes padded to eight
// (EDITOR_APP "Names"): `namedGraph` moves each field's bytes, to its last nonzero one, out ahead of
// its record's words. Each record's fields as authored: its size and its names' offsets (with
// their size when it is not 64). A frame's inset, authored as one length, is four on the wire: where
// it stands, its size and the copies that follow it. A graph cut short keeps its remaining bytes as they are, for the
// decoder to refuse.
const NAMED_RECORDS = [
    // Header count word, record size, name offsets: pages, stories, frames (source and
    // generated), flows, styles, furniture, instances, graphics, images, owners, nodes, layers,
    // shapes, fonts, values, bindings. A page's are its id, its label and its format's prefix
    // (48 bytes as authored).
    [[32], 568, [0, 176, [256, 48]]],
    [[40], 88, [0]],
    [[48, 104], 328, [0], [200, 24, 3]],
    [[96], 376, [0]],
    [[56], 280 + STYLE_VALUES, [0, 208]],
    [[64], 64, [0]],
    [[72], 120, []],
    [[80], 416, [0, 256]],
    [[88], 440, [0]],
    [[112], 120, [0]],
    [[120], 1232, [0, 384, 448, 624, 1168]],
    [[128], 64, []],
    [[136], 64, [0]],
    [[160], 136, [[0, 128]]],
    [[144], 280, [0]],
    [[152], 184, [0]],
];
const fieldName = (field) => {
    let end = field.length;
    while (end && !field[end - 1]) --end;
    const out = Buffer.alloc(8 + Math.ceil(end / 8) * 8);
    out.writeBigUInt64BE(BigInt(end));
    field.copy(out, 8, 0, end);
    return out;
};
const namedRecord = (authored, names, [start, width, copies] = [0, 0, 0]) => {
    const end = start + width;
    const record = Buffer.concat([
        authored.subarray(0, end),
        ...Array(copies).fill(authored.subarray(start, end)),
        authored.subarray(end),
    ]);
    const fields = names.map((name) => (Array.isArray(name) ? name : [name, 64]));
    const words = [];
    let from = 0;
    for (const [at, size] of fields) {
        words.push(record.subarray(from, at));
        from = at + size;
    }
    words.push(record.subarray(from));
    return Buffer.concat([
        ...fields.map(([at, size]) => fieldName(record.subarray(at, at + size))),
        ...words,
    ]);
};
const namedGraph = (graph) => {
    if (graph.length < 168) return graph;
    const parts = [graph.subarray(0, 168)];
    let at = 168;
    const take = (size, names, repeated) => {
        if (at + size > graph.length) return false;
        parts.push(namedRecord(graph.subarray(at, at + size), names, repeated));
        at += size;
        return true;
    };
    const whole = (() => {
        for (const [counts, size, names, repeated] of NAMED_RECORDS) {
            const n = counts.reduce((sum, k) => sum + Number(graph.readBigUInt64BE(k)), 0);
            for (let i = 0; i < n; ++i) {
                if (!take(size, names, repeated)) return false;
                // A line's row can carry how it goes: two names and 80 bytes, as on the wire.
                if (counts[0] === 80 && graph.readBigUInt64BE(at - 8))
                    for (const size of [0, 0, 80]) {
                        const length = size ? 0 : Number(graph.readBigUInt64BE(at));
                        if (!take(size || 8 + 8 * Math.ceil(length / 8), [])) return false;
                    }
                // A page image can carry a trailing length-prefixed description.
                if (counts[0] === 88 && graph.readBigUInt64BE(at - size + 208) & 0x200n) {
                    if (at + 8 > graph.length) return false;
                    const length = Number(graph.readBigUInt64BE(at));
                    if (!take(8 + 8 * Math.ceil(length / 8), [])) return false;
                }
            }
        }
        if (graph.readBigUInt64BE(8) !== 0n) return true;
        // The identity's, the CMYK profile's and the hyphenation exceptions' six lengths and
        // padded values, the document layers' count and each one's word and name, the baseline grid,
        // the size a page writing none takes, the paper's colour (its name at 16), then the inputs' counts, each input (its owner, its
        // name at 8) and each value a use gives.
        if (at + 48 > graph.length) return false;
        let identity = 48;
        for (let k = 0; k < 6; ++k) {
            const n = Number(graph.readBigUInt64BE(at + 8 * k));
            identity += Math.ceil(n / 8) * 8;
        }
        if (!take(identity, []) || at + 8 > graph.length) return false;
        const layers = Number(graph.readBigUInt64BE(at));
        if (!take(8, [])) return false;
        for (let k = 0; k < layers; ++k) if (!take(72, [0])) return false;
        if (!take(32, []) || !take(32, []) || !take(80, [16]) || at + 16 > graph.length)
            return false;
        const inputs = Number(graph.readBigUInt64BE(at)),
            uses = Number(graph.readBigUInt64BE(at + 8));
        if (!take(16, [])) return false;
        for (let k = 0; k < inputs; ++k) if (!take(208, [8])) return false;
        for (let k = 0; k < uses; ++k) if (!take(160, [])) return false;
        return true;
    })();
    if (!whole || at < graph.length) parts.push(graph.subarray(at));
    return Buffer.concat(parts);
};
const namedResponse = (response) => {
    if (response.length < 2040) return response;
    const length = Number(response.readBigUInt64BE(1432));
    if (2040 + length > response.length) return response;
    const graph = namedGraph(response.subarray(2040, 2040 + length));
    const out = Buffer.concat([
        response.subarray(0, 2040),
        graph,
        response.subarray(2040 + length),
    ]);
    out.writeBigUInt64BE(BigInt(graph.length), 1432);
    return out;
};
const graphDecode = (b) => decodeResponse(namedResponse(b), { protocol: 35, op: 24 });
const graph = graphDecode(graphResponse(graphFixture())).publishing;
{
    // Read beside the graph before it, each table of the same bytes is the same array; one with a
    // byte of its own is read, and with other counts every one is.
    const reply = namedResponse(graphResponse(graphFixture())),
        bytes = reply.subarray(2040, 2040 + Number(reply.readBigUInt64BE(1432))),
        tables = (g) => Object.keys(g).filter((name) => Array.isArray(g[name]) && g[name].length);
    const first = decodePublishing(bytes, 4),
        kept = (g) => tables(first).filter((name) => g[name] === first[name]);
    const again = decodePublishing(bytes, 4, first);
    assert.deepEqual(again, first);
    const standing = kept(again);
    for (const table of ['pages', 'stories', 'frames', 'styles'])
        assert(standing.includes(table), table);
    const other = Buffer.from(bytes);
    other.write('q', bytes.indexOf('page'));
    const changed = decodePublishing(other, 4, first);
    assert.equal(changed.pages[0].id, 'qage');
    assert.deepEqual(changed, decodePublishing(other, 4));
    assert.deepEqual(
        kept(changed),
        standing.filter((name) => name !== 'pages'),
    );
}
assert.equal(graph.pages[0].id, 'page');
{
    // The document's identity, its CMYK profile and its hyphenation exceptions end the graph: six
    // lengths, then each value padded to eight bytes; the exceptions each language's tag, then
    // its words, each ended by NUL, the list by an empty one.
    const identity = Buffer.alloc(48 + 8 + 8 + 16 + 8);
    identity.writeBigUInt64BE(1n, 0);
    identity.writeBigUInt64BE(5n, 32);
    identity.writeBigUInt64BE(12n, 40);
    identity.write('T', 48);
    identity.write('p.icc', 56);
    identity.write('en\0a-b\0\0de\0\0', 64);
    const whole = Buffer.concat([withContinuation(graphFixture(), false), identity, gridTail()]);
    const b = Buffer.alloc(2040 + whole.length);
    b.writeBigUInt64BE(35n, 0);
    b.writeBigUInt64BE(24n, 8);
    b.writeBigUInt64BE(BigInt(whole.length), 1432);
    whole.copy(b, 2040);
    assert.deepEqual(graphDecode(b).publishing.identity, {
        title: 'T',
        author: '',
        description: '',
        keywords: '',
        cmykProfile: 'p.icc',
        exceptions: [
            { language: 'en', words: ['a-b'] },
            { language: 'de', words: [] },
        ],
    });
    const start = 2040 + whole.length - gridTail().length - identity.length;
    const exceptions = start + 64;
    b.write('en\0a-b\0\0\0\0\0\0', exceptions); // An empty tag.
    assert.throws(() => graphDecode(b), /Invalid native publishing graph/);
    b.write('en\0a-b\0\0de\0\0', exceptions);
    b.writeBigUInt64BE(1000n, start); // A title longer than the graph.
    assert.throws(() => graphDecode(b), /Invalid native publishing graph/);
}
{
    // Then the document's layers, bottom first: a count, then each one's name and its word, 1 when
    // it is non-printing (the fixture's name field first, then the word).
    const layers = (count, flags, names) => {
        const tail = Buffer.alloc(48 + 8 + names.length * 72);
        tail.writeBigUInt64BE(BigInt(count), 48);
        names.forEach((name, k) => {
            tail.write(name, 56 + k * 72);
            tail.writeBigUInt64BE(BigInt(flags[k] ?? 0), 120 + k * 72);
        });
        const whole = Buffer.concat([withContinuation(graphFixture(), false), tail, gridTail()]);
        const b = Buffer.alloc(2040 + whole.length);
        b.writeBigUInt64BE(35n, 0);
        b.writeBigUInt64BE(24n, 8);
        b.writeBigUInt64BE(BigInt(whole.length), 1432);
        whole.copy(b, 2040);
        return b;
    };
    assert.deepEqual(graphDecode(layers(2, [0, 1], ['art', 'notes'])).publishing.documentLayers, [
        { name: 'art', nonPrinting: false },
        { name: 'notes', nonPrinting: true },
    ]);
    assert.deepEqual(graphDecode(graphResponse(graphFixture())).publishing.documentLayers, []);
    // Forty layers, the last two non-printing: as many as the graph holds.
    const forty = Array.from({ length: 40 }, (_, k) => `L${k}`);
    assert.deepEqual(
        graphDecode(
            layers(40, [...Array(38).fill(0), 1, 1], forty),
        ).publishing.documentLayers.flatMap((l, k) => (l.nonPrinting ? [l.name] : [])),
        ['L38', 'L39'],
    );
    // A word other than 0 or 1, a count past the layers written, a missing name and a bad one all
    // refuse.
    for (const bad of [
        layers(2, [2, 0], ['art', 'notes']),
        layers(3, [], ['art', 'notes']),
        layers(2, [], ['art', '']),
        layers(1, [], ['1bad']),
    ])
        assert.throws(() => graphDecode(bad), /Invalid native publishing graph/);
    // The baseline grid, exact; a zero denominator, a zero over two and a missing tail refuse.
    assert.deepEqual(
        graphDecode(graphResponse(graphFixture(), false, gridTail([1n, 6n], [1n, 24n]))).publishing
            .baselineGrid,
        {
            increment: { numerator: '1', denominator: '6' },
            start: { numerator: '1', denominator: '24' },
        },
    );
    // The size a page writing none takes, exact: A4 here, `\document`'s A5 there; a zero width
    // or height refuses.
    assert.deepEqual(graph.pageSize, {
        width: { numerator: '1050', denominator: '127' },
        height: { numerator: '1485', denominator: '127' },
    });
    assert.deepEqual(
        graphDecode(
            graphResponse(
                graphFixture(),
                false,
                gridTail(undefined, undefined, undefined, [740n, 127n, 1050n, 127n]),
            ),
        ).publishing.pageSize,
        {
            width: { numerator: '740', denominator: '127' },
            height: { numerator: '1050', denominator: '127' },
        },
    );
    for (const grid of [
        gridTail([1n, 0n]),
        gridTail([0n, 2n]),
        gridTail(undefined, undefined, undefined, [0n, 1n, 1485n, 127n]),
        gridTail(undefined, undefined, undefined, [1050n, 127n, 0n, 1n]),
        Buffer.alloc(0),
    ])
        assert.throws(
            () => graphDecode(graphResponse(graphFixture(), false, grid)),
            /Invalid native publishing graph/,
        );
}
// A name as the wire has it (EDITOR_APP "Names"): its length, then its bytes padded to eight.
const wireName = (text) => {
    const bytes = Buffer.from(text);
    const out = Buffer.alloc(8 + Math.ceil(bytes.length / 8) * 8);
    out.writeBigUInt64BE(BigInt(bytes.length));
    bytes.copy(out, 8);
    return out;
};
assert.equal(graph.pages[0].written, null);
assert.equal(graph.pages[0].inherits, false);
{
    // A page's written-in-paginate word names a paginate (1 + index), inheritance needs one, and
    // the word after them is its side, 0 none, 1 left or 2 right. This fixture has no paginate.
    const pageWord = (offset, n) => {
        const b = graphResponse(graphFixture());
        b.writeBigUInt64BE(BigInt(n), 2040 + 168 + offset);
        return b;
    };
    assert.equal(graphDecode(pageWord(112, 0)).publishing.pages[0].written, null);
    for (const [offset, n] of [
        [112, 1],
        [120, 1],
        [128, 3],
        // Opened needs a paginate; a blank page with no paginate needs its `@blankN` name.
        [128, 1 << 8],
        [128, 2 << 8],
        [128, 3 << 8],
        // The first page of a spread is one of its pages; no other bit is set.
        [128, (1 << 17) | 2],
        [128, (1 << 18) | 2],
    ])
        assert.throws(() => graphDecode(pageWord(offset, n)), /Invalid native publishing graph/);
    assert.equal(graphDecode(pageWord(128, 2)).publishing.pages[0].side, 'right');
    assert.equal(graphDecode(pageWord(128, 2)).publishing.pages[0].opening, null);
    // A page of a spread, and its first (LANGUAGE §7).
    assert.equal(graphDecode(pageWord(128, 2)).publishing.pages[0].spread, null);
    assert.equal(graphDecode(pageWord(128, (1 << 16) | 2)).publishing.pages[0].spread, 'next');
    assert.equal(graphDecode(pageWord(128, (3 << 16) | 2)).publishing.pages[0].spread, 'first');
    // The blank page before a root spread: no paginate, named `@blankN`, and nothing else.
    const blank = (name) => {
        const b = pageWord(128, (2 << 8) | 2);
        Buffer.alloc(64).copy(b, 2040 + 168);
        b.write(name, 2040 + 168, 'ascii');
        return b;
    };
    const page = graphDecode(blank('@blank1')).publishing.pages[0];
    assert.deepEqual([page.id, page.opening, page.side], ['@blank1', 'blank', 'right']);
    // Its number has no ceiling (DEVELOPMENT "No artificial limits").
    assert.equal(graphDecode(blank('@blank1234567')).publishing.pages[0].id, '@blank1234567');
    for (const name of ['@blank0', '@blank', 'blank1'])
        assert.throws(() => graphDecode(blank(name)), /Invalid native publishing graph/);
}
assert.equal(graph.stories[0].style, 0);
assert.deepEqual(graph.styles, [
    {
        id: 'body',
        base: null,
        paragraph: {
            specified: 121,
            lengths: [
                { numerator: '1', denominator: '4', negative: false },
                { numerator: '0', denominator: '1', negative: false },
                { numerator: '0', denominator: '1', negative: false },
            ],
            breakBefore: 'page',
            keepWithNext: 1,
            orphans: 2,
            widows: 3,
        },
        for: null,
        box: [],
        written: {},
        external: ['leading', 'break-before', 'keep-with-next', 'orphans', 'widows'],
    },
]);
{
    // Its paragraph box's properties follow the selector: bit k for fill, stroke, corner, inset
    // and box-width; no sixth.
    const boxed = (bits) => {
        const b = graphResponse(graphFixture());
        b.writeBigUInt64BE(BigInt(bits), 2040 + 1152 + 272);
        return b;
    };
    assert.deepEqual(graphDecode(boxed(25)).publishing.styles[0].box, [
        'fill',
        'inset',
        'box-width',
    ]);
    assert.throws(() => graphDecode(boxed(32)), /publishing graph/);
}
{
    // Then what it writes: the character properties' mask, then each option's
    // value's span, paragraph fields, character properties and box in their native order. An
    // option it does not write has an empty span, and a span stays inside the source (here 4
    // bytes long).
    const styleRecord = (writes) => {
        const b = Buffer.concat([
            withContinuation(graphFixture(), false),
            Buffer.alloc(48 + 8),
            gridTail(),
        ]);
        for (const [word, value] of writes) b.writeBigUInt64BE(BigInt(value), 1152 + 280 + word);
        return decodePublishing(namedGraph(b), 4).styles[0];
    };
    const declaration = STYLE_VALUES - 16;
    const references = (symbols) =>
        styleRecord([
            [declaration - 8, symbols],
            [declaration + 8, 4],
        ]).nameReferences;
    assert.equal(references(0), undefined);
    assert.equal(references(1), 0);
    assert.equal(references(3), 2);
    assert.throws(() => references(5), /publishing graph/);
    assert.throws(() => styleRecord([[declaration - 8, 1]]), /publishing graph/);
    const position = (start, length) =>
        styleRecord([
            [declaration, start],
            [declaration + 8, length],
        ]).declaration;
    assert.equal(position(0, 0), undefined);
    assert.deepEqual(position(0, 4), { start: 0, length: 4 });
    assert.deepEqual(position(1, 3), { start: 1, length: 3 });
    assert.throws(() => position(1, 0), /publishing graph/);
    assert.throws(() => position(1, 4), /publishing graph/);
    const spans = (writes) => styleRecord(writes).written;
    assert.deepEqual(spans([]), {});
    // A bit without local bytes names a supplier in another file. A local span takes that
    // option out of the list, even if its own first byte is byte zero.
    const mixed = styleRecord([
        [0, 2],
        [16, 1],
    ]);
    assert.deepEqual(mixed.written, { leading: { start: 0, length: 1 } });
    assert.deepEqual(mixed.external, [
        'break-before',
        'keep-with-next',
        'orphans',
        'widows',
        'font-size',
    ]);
    assert.deepEqual(
        spans([
            [8, 2],
            [16, 1],
        ]),
        { leading: { start: 2, length: 1 } },
    );
    assert.deepEqual(
        spans([
            [0, 2],
            [8 + PARAGRAPH_FIELDS * 16 + 16, 1],
            [8 + PARAGRAPH_FIELDS * 16 + 24, 1],
        ]),
        { 'font-size': { start: 1, length: 1 } },
    );
    for (const writes of [
        [[8 + 16 + 8, 1]],
        [[8 + PARAGRAPH_FIELDS * 16 + 8, 1]],
        [[8 + (PARAGRAPH_FIELDS + CHARACTER_PROPERTIES) * 16 + 8, 1]],
        [
            [8, 4],
            [16, 1],
        ],
        [[0, 1 << 29]],
    ])
        assert.throws(() => spans(writes), /publishing graph/);
}
{
    // The selector follows the style's paragraph words: command 16 bytes and level; its kind is
    // authored as a 64-byte field, which `namedGraph` moves among the style's names.
    const selected = (command, level, kind) => {
        const b = graphResponse(graphFixture());
        b.write(command, 2040 + 1152 + 184, 'latin1');
        b.writeBigUInt64BE(BigInt(level), 2040 + 1152 + 200);
        b.write(kind, 2040 + 1152 + 208, 'latin1');
        return b;
    };
    assert.deepEqual(graphDecode(selected('list', 2, 'numbered')).publishing.styles[0].for, {
        command: 'list',
        level: 2,
        kind: 'numbered',
    });
    assert.deepEqual(graphDecode(selected('caption', 0, '')).publishing.styles[0].for, {
        command: 'caption',
        level: null,
        kind: null,
    });
    for (const [command, level, kind] of [
        ['', 2, ''],
        ['', 0, 'numbered'],
        ['Heading', 1, ''],
        ['heading', 7, ''],
    ])
        assert.throws(() => graphDecode(selected(command, level, kind)), /publishing graph/);
}
{
    // A frame's grow, bits 59 and 60 of its word at 280: none, down or up; 3 is
    // no word, and a frame with a shape does not grow.
    const grown = (bits) => {
        const b = graphResponse(graphFixture());
        b.writeBigUInt64BE(bits, 2040 + 824 + 280);
        return b;
    };
    assert.equal(graphDecode(grown(0n)).publishing.frames[0].wrapIgnore, false);
    assert.equal(graphDecode(grown(3n)).publishing.frames[0].wrapIgnore, true);
    assert.equal(graphDecode(grown(3n)).publishing.frames[0].columnBalance, true);
    assert.throws(() => graphDecode(grown(4n)), /publishing graph/);
    assert.equal(graphDecode(grown(0n)).publishing.frames[0].grow, null);
    assert.equal(graphDecode(grown(1n << 59n)).publishing.frames[0].grow, 'down');
    assert.equal(graphDecode(grown(2n << 59n)).publishing.frames[0].grow, 'up');
    assert.equal(graphDecode(grown(2n << 59n)).publishing.frames[0].wide, false);
    assert.equal(graphDecode(grown(1n << 61n)).publishing.frames[0].wide, true);
    assert.throws(() => graphDecode(grown(3n << 59n)), /publishing graph/);
    assert.throws(() => graphDecode(grown((1n << 59n) | (1n << 8n))), /publishing graph/);
}
assert.equal(graph.stories[0].firstFrame, 0);
assert.equal(graph.frames[0].next, null);
assert.deepEqual(graph.frames[0].lengths[0], {
    numerator: '18446744073709551615',
    denominator: '2',
    negative: false,
});
for (const [at, value] of [
    [0, 2],
    [8, 9],
    [32, 33],
    [56, 129],
    [360, 1],
    [680, 0],
    [344, 1],
    [432, 1],
    [440, 1],
    [688, 256],
    [688, 0],
    [696, 0],
    [704, 0],
    [712, 1],
    [720, 1],
    [776, 6],
    [784, 2 ** 32],
    [792, 9],
    [800, 9],
    [688, 113],
    [688, 105],
    [688, 89],
    [688, 57],
    [448, 0],
    [456, 0],
    [456, 2 ** 32 - 1],
    [464, 2 ** 32],
    [480, 0],
    [488, 2],
    [176, 2],
    [224, 2],
]) {
    const bytes = graphFixture();
    bytes.writeBigUInt64BE(BigInt(value), at);
    assert.throws(
        () => graphDecode(graphResponse(bytes)),
        /Invalid native publishing graph/,
        `field ${at}`,
    );
}
const badId = graphFixture();
badId[110] = 65;
assert.throws(() => graphDecode(graphResponse(badId)), /publishing graph/);
{
    // A record's name on the wire (EDITOR_APP "Names"), here the page's at byte 168 of the graph:
    // its length, then its bytes padded to eight, read whole however long. One past the end, a
    // zero byte in it, nonzero padding, a length past every reply and an empty id refuse.
    const page = (bytes, padding = 0) => {
        const b = namedResponse(graphResponse(graphFixture()));
        const at = 2040 + 168,
            was = 8 + Math.ceil(Number(b.readBigUInt64BE(at)) / 8) * 8;
        const field = Buffer.alloc(8 + Math.ceil(bytes.length / 8) * 8);
        field.writeBigUInt64BE(BigInt(bytes.length));
        bytes.copy(field, 8);
        if (padding) field[field.length - 1] = padding;
        const out = Buffer.concat([b.subarray(0, at), field, b.subarray(at + was)]);
        out.writeBigUInt64BE(BigInt(out.length - 2040), 1432);
        return out;
    };
    const decoded = (b) => decodeResponse(b, { protocol: 35, op: 24 }).publishing;
    for (const length of [1, 63, 64, 65, 200, 5000]) {
        const id = `p${'x'.repeat(length - 1)}`;
        assert.equal(decoded(page(Buffer.from(id))).pages[0].id, id);
    }
    const length = (b, value) => {
        b.writeBigUInt64BE(value, 2040 + 168);
        return b;
    };
    for (const bad of [
        page(Buffer.from('page'), 1),
        page(Buffer.from('pa\0ge')),
        page(Buffer.alloc(0)),
        length(page(Buffer.from('page')), 9n),
        length(page(Buffer.from('page')), 0xffffffffffffffffn),
    ])
        assert.throws(() => decoded(bad), /publishing graph/);
}
{
    // A page's label and its format's prefix follow its id, each a name read whole however long
    // (LANGUAGE §12 "Limits"): labels of 63, 64 and 301 bytes and a prefix of 47, 48 and 297 bytes
    // with the format bit decode whole, the numbering as written; a prefix without the format bit
    // refuses.
    const named = (label, prefix, style) => {
        const b = namedResponse(graphResponse(graphFixture()));
        const size = (at) => 8 + Math.ceil(Number(b.readBigUInt64BE(at)) / 8) * 8;
        const labelAt = 2040 + 168 + size(2040 + 168);
        const prefixAt = labelAt + size(labelAt);
        const rest = prefixAt + size(prefixAt);
        const names = Buffer.concat([wireName(label), wireName(prefix)]);
        const out = Buffer.concat([b.subarray(0, labelAt), names, b.subarray(rest)]);
        out.writeBigUInt64BE(BigInt(out.length - 2040), 1432);
        out.writeBigUInt64BE(BigInt(style), labelAt + names.length + 112);
        return decodeResponse(out, { protocol: 35, op: 24 }).publishing.pages[0];
    };
    const letters = (n) =>
        Array.from({ length: n }, (_, i) => 'abcdefghijklmnopqrstuvwxyz'[i % 26]);
    for (const [labelLength, prefixLength] of [
        [63, 47],
        [64, 48],
        [301, 297],
    ]) {
        const prefix = letters(prefixLength).join('');
        const label = `${letters(labelLength - 1).join('')}i`;
        const page = named(label, prefix, 8 + 2);
        assert.equal(page.label, label);
        assert.equal(page.numbering, `${prefix}{n:i}`);
    }
    assert.equal(named('1', '', 2).numbering, 'roman');
    assert.throws(() => named('1', 'A-', 2), /publishing graph/);
}
for (const bytes of [
    graphFixture().subarray(0, 639),
    Buffer.concat([graphFixture(), Buffer.alloc(1)]),
])
    assert.throws(() => graphDecode(graphResponse(bytes)), /publishing graph/);
const unsolicited = graphResponse(graphFixture());
unsolicited.writeBigUInt64BE(2n, 8);
assert.throws(() => decode(unsolicited), /for its operation/);
const errorGraph = graphResponse(graphFixture());
errorGraph.writeBigUInt64BE(1n, 40);
assert.throws(() => graphDecode(errorGraph), /for its operation/);
const old = fixture();
old.writeBigUInt64BE(21n, 0);
assert.throws(() => decode(old), /Contradictory/);
console.log(
    'PASS independent publishing wire: exact rationals, closed version/ranges, framing, padding, references and cycle refusal',
);

const missingGraph = graphResponse(Buffer.alloc(0));
assert.throws(() => graphDecode(missingGraph), /for its operation/);
// A frame's x and y may be negative, as any object's; its size, inset and gutter never are.
const frameOffPage = graphFixture();
frameOffPage.writeBigUInt64BE(1n, 488);
assert.equal(
    graphDecode(graphResponse(frameOffPage)).publishing.frames[0].lengths[0].negative,
    true,
);
const negativeGraph = graphFixture();
negativeGraph.writeBigUInt64BE(1n, 536);
assert.throws(() => graphDecode(graphResponse(negativeGraph)), /publishing graph/);

// Extraction response: independently specified word180, UTF-8 tail and unchanged
// semantic bounds. It cannot masquerade as another operation or a failed query.
const extraction = (text = Buffer.from('Bé\nEnd')) => {
    const b = Buffer.alloc(2040 + text.length);
    b.writeBigUInt64BE(35n, 0);
    b.writeBigUInt64BE(30n, 8);
    b.writeBigUInt64BE(BigInt(text.length), 1440);
    text.copy(b, 2040);
    return b;
};
const extractDecode = (b) => decodeResponse(b, { protocol: 35, op: 30 });
assert.equal(extractDecode(extraction()).clipboard, 'Bé\nEnd');
assert.equal(extractDecode(extraction(Buffer.alloc(0))).clipboard, '');
assert.throws(() => extractDecode(extraction(Buffer.from([255]))), /UTF-8/);
for (const [at, value] of [
    [0, 9],
    [40, 1],
    [1440, 65537],
    [1440, 1],
]) {
    const b = extraction();
    b.writeBigUInt64BE(BigInt(value), at);
    assert.throws(() => extractDecode(b), /Contradictory|for its operation/);
}
const unsolicitedText = extraction();
unsolicitedText.writeBigUInt64BE(2n, 8);
assert.throws(() => decode(unsolicitedText), /Contradictory|for its operation/);
console.log(
    'PASS independent native extraction wire: exact UTF-8, bounds, operation/status association and old-version refusal',
);

// Repeated text: a furniture record and one instance record per use on a page, literal bytes.
// Instance words: page, item, lengths x, y, width, height (24 bytes each), paint.
const decorationFixture = () => {
    const b = Buffer.alloc(808 + 64 + 120);
    graphFixture().copy(b);
    const put = (at, n) => b.writeBigUInt64BE(BigInt(n), at);
    put(72, 1); // furniture
    put(80, 1); // instances
    b.write('header', 808);
    for (const [j, n] of [
        [0, 2],
        [1, 0],
        [2, 3],
        [3, 1],
    ]) {
        put(872 + 16 + 24 * j, n);
        put(872 + 24 + 24 * j, 1);
    }
    put(872 + 112, 4);
    return b;
};
const decorated = graphDecode(graphResponse(decorationFixture())).publishing;
{
    // A paint position has no ceiling but its 32 bits (an unsigned position in its page's tree).
    const b = decorationFixture();
    b.writeBigUInt64BE(65536n, 984);
    assert.equal(graphDecode(graphResponse(b)).publishing.instances[0].paint, 65536);
    b.writeBigUInt64BE(2n ** 32n - 1n, 984);
    assert.equal(graphDecode(graphResponse(b)).publishing.instances[0].paint, 2 ** 32 - 1);
}
assert.deepEqual(decorated.furniture, [{ id: 'header' }]);
assert.deepEqual(decorated.instances, [
    {
        page: 0,
        item: 0,
        lengths: [2, 0, 3, 1].map((n) => ({
            numerator: String(n),
            denominator: '1',
            negative: false,
        })),
        paint: 4,
    },
]);
assert.equal(decorated.stories.length, 1);
assert.equal(decorated.frames.length, 1, 'repeated text is not an editable source frame');
for (const [at, n] of [
    [72, 129],
    [80, 129],
    [872, 1],
    [880, 1],
    [896, 0],
    [920, 0],
    [944, 0],
    [968, 0],
    [984, 2 ** 32],
]) {
    const b = decorationFixture();
    b.writeBigUInt64BE(BigInt(n), at);
    assert.throws(() => graphDecode(graphResponse(b)), /publishing graph/, `instance field ${at}`);
}
// One artwork used twice on a page repeats its text twice: no pair is unique.
const twice = Buffer.concat([decorationFixture(), decorationFixture().subarray(872)]);
twice.writeBigUInt64BE(2n, 80);
assert.equal(graphDecode(graphResponse(twice)).publishing.instances.length, 2);
assert.throws(
    () => graphDecode(graphResponse(decorationFixture().subarray(0, 991))),
    /publishing graph/,
);
console.log(
    'PASS independent repeated-text wire: exact readonly instances, closed indices and quantities, framing',
);

// The page owner and leaf node a placed record names: 120- and 1232-byte literal values.
const NO_INDEX = 18446744073709551615n;
const NODE = 1232;
const putTree = (b, at, kind, id) => {
    const put = (offset, n) => b.writeBigUInt64BE(BigInt(n), at + offset);
    b.write('page', at);
    put(72, NO_INDEX); // flow
    put(88, 1); // end
    b.write(id, at + 120);
    put(120 + 64, kind);
    put(120 + 80, NO_INDEX); // parent
    put(120 + 88, 1); // end
    put(120 + 104, 1); // leaves
};
// Native shape records: independent 408-byte values after all text records; 72 is the kind (0
// rectangle, 1 line, 2 ellipse, 3 path), 240 the derived-extent flag, 248 the outline drawn (0
// none, 1 a declared one named at 256, 2 union, 3 intersect, 4 subtract); 320 whether it strokes,
// 328 how its stroke is written (0 not, 1 a paint, 2 a record, 3 a line's name), 336 its width,
// 360 its cap, join, align, start, end and dash, a byte each from the low one; 384 the paint of
// its fill or a line's stroke and 392 another shape's stroke's (0 none, 1 written, then the built-in
// colours and the shared ones), 400 that stroke's colour and whether the shape writes the paint at
// 384, the one at 392 and the width, bits 24 to 26; 408 whether a line's way follows it. A drawn
// shape has no id.
const GRAPHIC = 416;
const graphicFixture = () => {
    const b = Buffer.alloc(808 + GRAPHIC + 120 + NODE);
    graphFixture().copy(b);
    b.writeBigUInt64BE(1n, 88);
    const put = (at, n) => b.writeBigUInt64BE(BigInt(n), 808 + at);
    put(72, 1);
    for (const [j, n, d, neg] of [
        [0, 3, 1, 0],
        [1, 4, 1, 0],
        [2, 2, 1, 1],
        [3, 1, 1, 0],
        [4, 1, 72, 0],
    ]) {
        put(80 + j * 24, n);
        put(88 + j * 24, d);
        put(96 + j * 24, neg);
    }
    put(200, 10);
    put(208, 20);
    put(216, 30);
    put(224, 4);
    put(320, 1);
    put(336, 1);
    put(344, 72);
    put(384, 1);
    put(400, 5 << 24);
    putTree(b, 808 + GRAPHIC, 2, '');
    return b;
};
const plainStroke = {
    painted: true,
    form: 'none',
    width: { numerator: '1', denominator: '72', negative: false },
    paint: { kind: 'none' },
    rgb: [0, 0, 0],
    paintWritten: true,
    widthWritten: true,
    cap: 'butt',
    join: 'miter',
    position: 'center',
    start: 'none',
    end: 'none',
    dash: 'solid',
};
const graphic = graphDecode(placedResponse(graphicFixture())).publishing.graphics[0];
assert.deepEqual(graphic, {
    id: '',
    page: 0,
    shape: 'line',
    outline: '',
    lengths: [
        { numerator: '3', denominator: '1', negative: false },
        { numerator: '4', denominator: '1', negative: false },
        { numerator: '2', denominator: '1', negative: true },
        { numerator: '1', denominator: '1', negative: false },
        { numerator: '1', denominator: '72', negative: false },
    ],
    rgb: [10, 20, 30],
    paint: 4,
    node: 0,
    fill: { kind: 'written' },
    fillWritten: true,
    stroke: plainStroke,
    overprint: 'none',
    ink: 'rgb',
    cmyk: null,
});
{
    // Print colour (LANGUAGE §5): its overprint bits and ink space, then a CMYK ink's shares.
    const inked = graphicFixture();
    inked.writeBigUInt64BE(0x02_02n, 808 + 368);
    inked.writeBigUInt64BE(0x1f40_03e8_0000_07d0n, 808 + 376);
    const decoded = graphDecode(placedResponse(inked)).publishing.graphics[0];
    assert.deepEqual(
        [decoded.overprint, decoded.ink, decoded.cmyk],
        ['stroke', 'cmyk', [8000, 1000, 0, 2000]],
    );
    for (const [at, value] of [
        [368, 0x04n],
        [368, 0x06_00n],
        [368, 0x01_00_00n], // Nothing past its ink space.
        [368, 0xc000_0000_0000_0000n],
        [376, 0x2711_0000_0000_0000n],
    ]) {
        const bad = graphicFixture();
        bad.writeBigUInt64BE(0x02_00n, 808 + 368);
        bad.writeBigUInt64BE(value, 808 + at);
        assert.throws(() => graphDecode(placedResponse(bad)), /Invalid native publishing graph/);
    }
}
// A styled stroke: a record, round caps, bevelled joins, a triangle at the start, an arrow at
// the end, dotted; a line's name.
const styled = graphicFixture();
styled.writeBigUInt64BE(2n, 808 + 328);
styled.writeBigUInt64BE(0x02_01_02_00_02_01n, 808 + 360);
assert.deepEqual(graphDecode(placedResponse(styled)).publishing.graphics[0].stroke, {
    ...plainStroke,
    form: 'record',
    cap: 'round',
    join: 'bevel',
    start: 'triangle',
    end: 'arrow',
    dash: 'dotted',
});
styled.writeBigUInt64BE(3n, 808 + 328);
assert.equal(graphDecode(placedResponse(styled)).publishing.graphics[0].stroke.form, 'named');
for (const [offset, n] of [
    [64, 1],
    [72, 4],
    [96, 2],
    [144, 2],
    [160, 0],
    [168, 2],
    [176, 0],
    [184, 0],
    [192, 1],
    [200, 256],
    [224, 2 ** 32],
    [232, 1],
    [240, 2],
    [248, 1],
    [248, 2],
    // A stroke flag, a form, a width and each part's word in range; no align on a line.
    [320, 2],
    [328, 5],
    [336, 0],
    [360, 3],
    [360, 0x300],
    [360, 0x10000],
    [360, 0x5000000],
    [360, 0x500000000],
    [360, 0x40000000000],
    [360, 0x1000000000000],
]) {
    const b = graphicFixture();
    b.writeBigUInt64BE(BigInt(n), 808 + offset);
    assert.throws(
        () => graphDecode(placedResponse(b)),
        /publishing graph/,
        `graphic field ${offset} ${n}`,
    );
}
// A line tied to objects, with right angles and a label: its ends' names and points, its first
// turn and corner, and its label's place and side, behind its own row.
{
    const way = (from, to, flags, lengths = []) => {
        const name = (text) => {
            const b = Buffer.alloc(8 + Math.ceil(text.length / 8) * 8);
            b.writeBigUInt64BE(BigInt(text.length));
            b.write(text, 8);
            return b;
        };
        const line = graphicFixture(),
            row = Buffer.alloc(80);
        line.writeBigUInt64BE(1n, 808 + 408);
        row.writeBigUInt64BE(flags);
        for (const k of [0, 1, 2]) {
            const [n, d] = lengths[k] ?? [0, 1];
            row.writeBigUInt64BE(BigInt(n), 8 + 24 * k);
            row.writeBigUInt64BE(BigInt(d), 16 + 24 * k);
        }
        const at = 808 + GRAPHIC;
        return Buffer.concat([line.subarray(0, at), name(from), name(to), row, line.subarray(at)]);
    };
    const inches = (numerator, denominator) => ({ numerator, denominator, negative: false });
    const read = (b) => graphDecode(placedResponse(b)).publishing.graphics[0].line;
    assert.equal(graphic.line, undefined);
    assert.deepEqual(
        read(
            way('check', 'done', 0x06_00_05_2fn, [
                [1, 2],
                [1, 8],
                [3, 4],
            ]),
        ),
        {
            from: { object: 'check', point: '' },
            to: { object: 'done', point: 'right' },
            route: 'elbow',
            routeStyled: true,
            turnAt: inches('1', '2'),
            corner: inches('1', '8'),
            label: { at: inches('3', '4'), share: null, side: 'center' },
        },
    );
    assert.deepEqual(
        read(
            way('', 'done', 0x00_00_00_1cn, [
                [0, 1],
                [0, 1],
                [1, 5],
            ]),
        ),
        {
            from: null,
            to: { object: 'done', point: '' },
            route: 'straight',
            routeStyled: false,
            turnAt: null,
            corner: inches('0', '1'),
            label: { at: null, share: { numerator: '1', denominator: '5' }, side: '' },
        },
    );
    for (const [why, b] of [
        ['a point with no object', way('', 'done', 0x00_01_00_00n)],
        ['a tenth point', way('check', 'done', 0x0a_00_00n)],
        ['a sixth side', way('check', 'done', 0x06_04n)],
        ['a place with no label', way('check', 'done', 0x08n)],
        ['a share not given', way('check', 'done', 0x14n)],
        ['a flag past the last', way('check', 'done', 0x40n)],
        ['a word past the last', way('check', 'done', 0x1_00_00_00_00n)],
    ])
        assert.throws(() => read(b), /publishing graph/, why);
}
const namedShape = graphicFixture();
namedShape.write('rule', 808);
assert.equal(graphDecode(placedResponse(namedShape)).publishing.graphics[0].id, 'rule');
// Any shape but a line has a stroke's paint of its own beside its fill's: here paper, written, in
// the default width.
const ownStroke = (b) => {
    b.writeBigUInt64BE(4n, 808 + 392);
    b.writeBigUInt64BE((3n << 24n) | 0x0a141en, 808 + 400);
    return b;
};
const rect = ownStroke(graphicFixture());
rect.writeBigUInt64BE(0n, 880);
rect.writeBigUInt64BE(0n, 952);
rect.writeBigUInt64BE(0n, 984);
rect.writeBigUInt64BE(1n, 992);
const drawnRect = graphDecode(placedResponse(rect)).publishing.graphics[0];
assert.equal(drawnRect.shape, 'rectangle');
assert.deepEqual(drawnRect.stroke.paint, { kind: 'named', name: 'paper' });
assert.deepEqual(drawnRect.stroke.rgb, [10, 20, 30]);
assert.deepEqual([drawnRect.stroke.paintWritten, drawnRect.stroke.widthWritten], [true, false]);
// No fill, black, a shared colour there is none of; a painted stroke of no paint; a line with two.
const filled = (n) => {
    const b = Buffer.from(rect);
    b.writeBigUInt64BE(n, 808 + 384);
    return graphDecode(placedResponse(b)).publishing.graphics[0].fill;
};
assert.deepEqual(filled(0n), { kind: 'none' });
assert.deepEqual(filled(2n), { kind: 'named', name: 'black' });
// Past none, a paint not by name and the built-in names, the document's shared paints: it has none.
assert.throws(
    () => filled(BigInt(2 + BUILT_IN_PAINTS.length)),
    /publishing graph/,
    "a shared paint past the document's",
);
for (const [record, at, n] of [
    [rect, 392, 0n],
    [rect, 320, 0n],
    [rect, 400, 1n << 27n],
    [graphicFixture(), 392, 2n],
]) {
    const bad = Buffer.from(record);
    bad.writeBigUInt64BE(n, 808 + at);
    assert.throws(() => graphDecode(placedResponse(bad)), /publishing graph/, `paint ${at} ${n}`);
}
// An ellipse is a box as a rectangle is; a derived shape is no ellipse.
const ellipse = Buffer.from(rect);
ellipse.writeBigUInt64BE(2n, 808 + 72);
assert.equal(graphDecode(placedResponse(ellipse)).publishing.graphics[0].shape, 'ellipse');
const oddEllipse = Buffer.from(ellipse);
oddEllipse.writeBigUInt64BE(1n, 808 + 240);
assert.throws(() => graphDecode(placedResponse(oddEllipse)), /publishing graph/);
// A line's coordinates may leave the page: both its start and its delta carry a sign.
const offPage = graphicFixture();
offPage.writeBigUInt64BE(1n, 808 + 96);
offPage.writeBigUInt64BE(40n, 808 + 128);
assert.deepEqual(graphDecode(placedResponse(offPage)).publishing.graphics[0].lengths[0], {
    numerator: '3',
    denominator: '1',
    negative: true,
});
// A drawn outline's extent is derived: its row holds a placement and no width or height, and
// says which outline it draws.
const shaped = ownStroke(graphicFixture());
shaped.writeBigUInt64BE(0n, 808 + 72);
shaped.writeBigUInt64BE(1n, 808 + 240);
shaped.writeBigUInt64BE(4n, 808 + 248);
for (const [offset, n] of [
    [128, 0],
    [136, 1],
    [144, 0],
    [152, 0],
    [160, 1],
    [176, 0],
    [184, 1],
])
    shaped.writeBigUInt64BE(BigInt(n), 808 + offset);
assert.equal(graphDecode(placedResponse(shaped)).publishing.graphics[0].shape, 'shape');
assert.equal(graphDecode(placedResponse(shaped)).publishing.graphics[0].outline, 'subtract');
const namedOutline = Buffer.from(shaped);
namedOutline.writeBigUInt64BE(1n, 808 + 248);
namedOutline.write('lens', 808 + 256);
assert.equal(graphDecode(placedResponse(namedOutline)).publishing.graphics[0].outline, 'lens');
// A library's outline is drawn by its qualified name.
const libraryOutline = Buffer.from(namedOutline);
libraryOutline.write('house.lens', 808 + 256);
assert.equal(
    graphDecode(placedResponse(libraryOutline)).publishing.graphics[0].outline,
    'house.lens',
);
for (const [outline, name] of [
    [0n, ''],
    [5n, ''],
    [1n, ''],
    [2n, 'lens'],
]) {
    const odd = Buffer.from(shaped);
    odd.writeBigUInt64BE(outline, 808 + 248);
    odd.write(name, 808 + 256);
    assert.throws(() => graphDecode(placedResponse(odd)), /publishing graph/, `outline ${outline}`);
}
// A path is placed as an outline is, its extent its outline's: kind 3 always with the derived
// flag, and no outline row of its own.
const path = Buffer.from(shaped);
path.writeBigUInt64BE(3n, 808 + 72);
path.writeBigUInt64BE(0n, 808 + 248);
assert.equal(graphDecode(placedResponse(path)).publishing.graphics[0].shape, 'path');
const underivedPath = Buffer.from(path);
underivedPath.writeBigUInt64BE(0n, 808 + 240);
assert.throws(() => graphDecode(placedResponse(underivedPath)), /publishing graph/);
// Its row holds no stroke width: that is a line's alone.
const sizedPath = Buffer.from(path);
sizedPath.writeBigUInt64BE(1n, 808 + 176);
assert.throws(() => graphDecode(placedResponse(sizedPath)), /publishing graph/);
const outlinedPath = Buffer.from(path);
outlinedPath.writeBigUInt64BE(2n, 808 + 248);
assert.throws(() => graphDecode(placedResponse(outlinedPath)), /publishing graph/);
const extra = Buffer.concat([graphicFixture(), Buffer.alloc(1)]);
assert.throws(() => graphDecode(placedResponse(extra)), /publishing graph/);
console.log(
    'PASS literal graphic records: signed coordinates and deltas, the shape word, ellipses, paths, drawn outlines and their names, derived extents, closed RGB, unused stroke, framing and no names',
);

// Image graph: independently specified digest bytes and exact native placement. Words: 104 x,
// y, width and height triples, 200 group, 208 specified, 216 parent, 224 paint, 232 node,
// 240 window and 336 placed (four signed triples each), 432 effective ppi (two unsigned 32-bit axes), 440 bytes.
const imageFixture = () => {
    const b = Buffer.alloc(808 + 440 + 120 + NODE);
    graphFixture().copy(b);
    b.writeBigUInt64BE(1n, 96);
    const put = (at, n) => b.writeBigUInt64BE(BigInt(n), 808 + at);
    b.write('picture', 808);
    Buffer.from(Array.from({ length: 32 }, (_, i) => i)).copy(b, 880);
    // x 1/3, y 2 and width 4 written; the height follows, and its bytes stay zero.
    for (const [j, n, d] of [
        [0, 1, 3],
        [1, 2, 1],
        [2, 4, 1],
    ]) {
        put(104 + 24 * j, n);
        put(112 + 24 * j, d);
    }
    for (const [at, n] of [
        [200, NONE],
        [208, 1],
        [216, NONE],
        [224, 5],
    ])
        put(at, n);
    // With no group, the window is the image's rectangle, and so is its placement.
    for (const base of [240, 336])
        for (const [j, n, d] of [
            [0, 1, 3],
            [1, 2, 1],
            [2, 4, 1],
            [3, 3, 1],
        ]) {
            put(base + 24 * j, n);
            put(base + 8 + 24 * j, d);
        }
    putTree(b, 1248, 3, 'picture');
    return b;
};
const exact = ([numerator, denominator, negative = false]) => ({
    numerator,
    denominator,
    negative,
});
const labelledPicture = (label) => {
    const b = imageFixture();
    b.writeBigUInt64BE(0x201n, 808 + 208);
    const text = Buffer.alloc(8 + 8 * Math.ceil(Buffer.byteLength(label) / 8));
    text.writeBigUInt64BE(BigInt(Buffer.byteLength(label)));
    text.write(label, 8);
    return Buffer.concat([b.subarray(0, 1248), text, b.subarray(1248)]);
};
for (const label of ['', 'A quay — Ø']) {
    assert.equal(
        graphDecode(placedResponse(labelledPicture(label))).publishing.images[0].alt,
        label,
    );
}
const paddedPicture = labelledPicture('X');
paddedPicture[1248 + 9] = 1;
assert.throws(() => graphDecode(placedResponse(paddedPicture)), /publishing graph/);
const pictureRect = [
    ['1', '3'],
    ['2', '1'],
    ['4', '1'],
    ['3', '1'],
].map(exact);
assert.deepEqual(graphDecode(placedResponse(imageFixture())).publishing.images, [
    {
        id: 'picture',
        page: 0,
        digest: '000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f',
        lengths: [...pictureRect.slice(0, 3), null],
        group: null,
        parent: null,
        window: pictureRect,
        placed: pictureRect,
        paint: 5,
        node: 0,
    },
]);
for (const [offset, n] of [
    [64, 1],
    [112, 0],
    [120, 2],
    [152, 0], // A written width is positive.
    [168, 1],
    [176, 1], // An unwritten height has zero bytes.
    [184, 1],
    [200, 0], // A group is the parent, and this image has none.
    [200, 1],
    [208, 0], // Natural size, but a width is written.
    [208, 2],
    [208, 3], // At most one of width and height.
    [208, 5],
    [208, 0x201],
    [432, 1], // No resolution flag.
    [216, 0], // Node 0 is the image itself, not a group above it.
    [216, 1],
    [224, 2 ** 32],
    [232, 1],
    [248, 0],
    [256, 2],
    [344, 0],
    [352, 2],
]) {
    const b = imageFixture();
    b.writeBigUInt64BE(BigInt(n), 808 + offset);
    assert.throws(
        () => graphDecode(placedResponse(b)),
        /publishing graph/,
        `image field ${offset}`,
    );
}
// Even zero is a measurement for an extreme enlargement.
{
    const b = imageFixture();
    b.writeBigUInt64BE(0x101n, 808 + 208);
    b.writeUInt32BE(300, 808 + 432);
    assert.deepEqual(graphDecode(placedResponse(b)).publishing.images[0].ppi, [300, 0]);
}
// Off the page, at its natural size, behind a window and placed through a fit: a negative x,
// no width or height, and signed window and placement.
const windowed = imageFixture();
const putImage = (at, n) => windowed.writeBigUInt64BE(BigInt(n), 808 + at);
putImage(120, 1);
putImage(208, 0);
windowed.fill(0, 808 + 152, 808 + 176);
for (const [base, values] of [
    [
        240,
        [
            [1, 4, 1],
            [0, 1, 0],
            [3, 2, 0],
            [1, 1, 0],
        ],
    ],
    [
        336,
        [
            [1, 2, 1],
            [1, 8, 1],
            [5, 2, 0],
            [5, 4, 0],
        ],
    ],
])
    for (const [j, [n, d, negative]] of values.entries()) {
        putImage(base + j * 24, n);
        putImage(base + 8 + j * 24, d);
        putImage(base + 16 + j * 24, negative);
    }
const windowRow = graphDecode(placedResponse(windowed)).publishing.images[0];
assert.deepEqual(windowRow.lengths, [exact(['1', '3', true]), exact(['2', '1']), null, null]);
assert.deepEqual(
    windowRow.window,
    [
        ['1', '4', true],
        ['0', '1'],
        ['3', '2'],
        ['1', '1'],
    ].map(exact),
);
assert.deepEqual(
    windowRow.placed,
    [
        ['1', '2', true],
        ['1', '8', true],
        ['5', '2'],
        ['5', '4'],
    ].map(exact),
);
// A height alone scales it.
{
    const tall = imageFixture();
    tall.writeBigUInt64BE(2n, 808 + 208);
    tall.copy(tall, 808 + 176, 808 + 152, 808 + 176);
    tall.fill(0, 808 + 152, 808 + 176);
    assert.deepEqual(graphDecode(placedResponse(tall)).publishing.images[0].lengths.slice(2), [
        null,
        exact(['4', '1']),
    ]);
}
// A copy a flow repeats: no tool acts on it, and its window and placement are zero lengths.
{
    const copy = imageFixture();
    copy.fill(0, 808 + 240, 808 + 432);
    for (let j = 0; j < 8; ++j) copy.writeBigUInt64BE(1n, 808 + 248 + 24 * j);
    const row = graphDecode(placedResponse(copy)).publishing.images[0];
    assert.deepEqual(row.window, Array(4).fill(exact(['0', '1'])));
    assert.deepEqual(row.placed, row.window);
}
// The group holding the image alone: node 0 is the group, node 1 the image. The group is what a
// crop or fit edits in place; with an effect it cannot take, only the parent is named.
const holderFixture = (group, parent = 0) => {
    const old = imageFixture();
    const b = Buffer.concat([old, Buffer.alloc(NODE)]);
    const owner = 808 + 440,
        holder = owner + 120,
        leaf = holder + NODE;
    old.copy(b, leaf, holder, holder + NODE);
    b.fill(0, holder, leaf);
    b.write('holder', holder);
    for (const [at, n] of [
        [holder + 64, 0], // kind group
        [holder + 80, NONE], // parent
        [holder + 88, 2], // end
        [holder + 104, 1], // leaves
        [leaf + 80, 0], // parent
        [leaf + 88, 2], // end
        [leaf + 96, 1], // depth
        [owner + 88, 2], // the owner's end
        [808 + 200, group],
        [808 + 216, parent],
        [808 + 232, 1],
    ])
        b.writeBigUInt64BE(BigInt(n), at);
    const response = placedResponse(b);
    response.writeBigUInt64BE(2n, 2040 + 120);
    return response;
};
{
    const held = graphDecode(holderFixture(0)).publishing;
    assert.deepEqual([held.images[0].group, held.images[0].parent, held.images[0].node], [0, 0, 1]);
    assert.equal(held.nodes[0].kind, 'group');
    const wrapped = graphDecode(holderFixture(NONE)).publishing.images[0];
    assert.deepEqual([wrapped.group, wrapped.parent], [null, 0]);
    // A parent other than the group above the image refuses.
    assert.throws(() => graphDecode(holderFixture(NONE, 1)), /publishing graph/);
    assert.throws(() => graphDecode(holderFixture(0, NONE)), /publishing graph/);
}
for (const bytes of [
    imageFixture().subarray(0, 808 + 440 + 120 + 615),
    Buffer.concat([imageFixture(), Buffer.from([0])]),
])
    assert.throws(() => graphDecode(placedResponse(bytes)), /publishing graph/);
const collision = imageFixture();
collision.fill(0, 808, 872);
collision.write('frame', 808);
assert.throws(
    () => graphDecode(placedResponse(collision)),
    /publishing graph/,
    'shared frame/image identity',
);
const imagePadding = imageFixture();
imagePadding[871] = 1;
assert.throws(() => graphDecode(placedResponse(imagePadding)), /publishing graph/);
console.log(
    'PASS independent image wire: exact digest and rationals, signed placement, at most one size, natural size, group and parent, window and placement, framing, ID padding and collisions',
);

// A group node's effect words and matrix, and an artwork owner: literal offsets 128 flags, 136
// non-printing, 144 world, 192 position, 240 origin, 288 rotation, 312 scale, 360 opacity, 384 clip id,
// 448 mask id, 512 inline clip rectangle, 624 layer, 688 children's matrix, 736 box, 784 fit,
// 792 content-align, 800 clip to the box. Shape records follow the layers.
const groupFixture = () => {
    const b = Buffer.alloc(808 + 120 + NODE + 64);
    graphFixture().copy(b);
    const owner = 808;
    const node = owner + 120;
    const put = (at, n) => b.writeBigUInt64BE(BigInt.asUintN(64, BigInt(n)), node + at);
    putTree(b, owner, 0, 'hero');
    b.writeBigUInt64BE(2n, owner + 64); // An artwork owner: no page.
    // Bits 8 to 12: blend mode 2, screen; bit 13 a shadow.
    put(128, 1 | 2 | 8 | 32 | (2 << 8) | (1 << 13));
    put(136, 1);
    for (const [j, v] of [
        [0, 4294967296n],
        [1, -2147483648n],
        [2, 2147483648n],
        [3, 4294967296n],
        [4, -8589934592n],
        [5, 0],
    ])
        put(144 + j * 8, v);
    for (const [at, n, d, negative] of [
        [192, 3, 2, 0],
        [216, 1, 4, 1],
        [288, 15, 1, 1],
        [360, 4, 5, 0],
    ]) {
        put(at, n);
        put(at + 8, d);
        put(at + 16, negative);
    }
    b.write('lens', node + 384);
    b.write('notes', node + 624); // Its document layer.
    for (const [j, v] of [
        [0, 8589934592n],
        [3, 4294967296n],
        [4, -1n],
    ])
        put(688 + j * 8, v);
    for (const [at, n, d] of [
        [736, 2, 1],
        [760, 3, 2],
    ]) {
        put(at, n);
        put(at + 8, d);
    }
    put(784, 3);
    put(792, 6);
    put(800, 1);
    // Its shadow from 808: paint 0xRRGGBB, offset x and y, blur, opacity (LANGUAGE §5).
    put(808, 0x0a141e);
    for (const [at, n, d, negative] of [
        [816, 5, 127, 0],
        [840, 1, 3, 1],
        [864, 10, 127, 0],
        [888, 3, 4, 0],
    ]) {
        put(at, n);
        put(at + 8, d);
        put(at + 16, negative);
    }
    b.write('window', node + NODE);
    return b;
};
const groupBytes = groupFixture();
groupBytes.writeBigUInt64BE(1n, 112);
groupBytes.writeBigUInt64BE(1n, 120);
const groupResponse = (bytes, inputs = Buffer.alloc(16)) => {
    const widened = withContinuation(bytes.subarray(0, 808), false);
    const whole = Buffer.concat([
        widened,
        bytes.subarray(808),
        Buffer.alloc(48 + 8),
        gridTail(undefined, undefined, inputs),
    ]);
    whole.writeBigUInt64BE(1n, 112);
    whole.writeBigUInt64BE(1n, 120);
    whole.writeBigUInt64BE(1n, 136);
    const out = Buffer.alloc(2040 + whole.length);
    out.writeBigUInt64BE(35n, 0);
    out.writeBigUInt64BE(24n, 8);
    out.writeBigUInt64BE(BigInt(whole.length), 1432);
    whole.copy(out, 2040);
    return out;
};
const grouped = graphDecode(groupResponse(groupFixture())).publishing;
// Artworks' inputs: 208 bytes each, the artwork's owner row, the name at 8, the
// kind at 72 (0 length, 1 colour, 2 paint, 3 string, 4 list, 5 choice; bit 8 required), the default's text at 80 (128 bytes,
// zero after its end); then 160 bytes for each value a use gives: the use's node, the input's
// row, its start and length in source, its text at 32. The owner is an artwork; a value's node is
// a use of the input's artwork.
{
    const tail = (records, values = []) => {
        const b = Buffer.alloc(16 + records.length * 208 + values.length * 160);
        b.writeBigUInt64BE(BigInt(records.length), 0);
        b.writeBigUInt64BE(BigInt(values.length), 8);
        records.forEach(([owner, name, kind, text], k) => {
            const at = 16 + k * 208;
            b.writeBigUInt64BE(BigInt(owner), at);
            b.write(name, at + 8, 'ascii');
            b.writeBigUInt64BE(BigInt(kind), at + 72);
            b.write(text, at + 80, 'utf8');
        });
        values.forEach(([node, input], k) => {
            const at = 16 + records.length * 208 + k * 160;
            b.writeBigUInt64BE(BigInt(node), at);
            b.writeBigUInt64BE(BigInt(input), at + 8);
        });
        return b;
    };
    const decoded = (records, values) =>
        graphDecode(groupResponse(groupFixture(), tail(records, values))).publishing;
    const two = decoded([
        [0, 'tone', 1, 'navy'],
        [0, 'size', 0, '1in'],
        [0, 'ink', 2 | 256, 'paint'],
        [0, 'legend', 3, '"Methods"'],
        [0, 'beat', 4, '[3pt, 2pt]'],
        [0, 'ends', 5, '\\choice([butt, round])'],
        [0, 'turn', 6, '30deg'],
        [0, 'fade', 7, '50%'],
        [0, 'steps', 8, '2.5'],
        [0, 'cols', 9, '2'],
        [0, 'shown', 10, 'false'],
        [0, 'edge', 11, 'blob'],
    ]);
    assert.deepEqual(two.inputs, [
        { owner: 0, id: 'tone', kind: 'color', required: false, text: 'navy' },
        { owner: 0, id: 'size', kind: 'length', required: false, text: '1in' },
        { owner: 0, id: 'ink', kind: 'paint', required: true, text: 'paint' },
        { owner: 0, id: 'legend', kind: 'string', required: false, text: '"Methods"' },
        { owner: 0, id: 'beat', kind: 'list', required: false, text: '[3pt, 2pt]' },
        { owner: 0, id: 'ends', kind: 'choice', required: false, text: '\\choice([butt, round])' },
        { owner: 0, id: 'turn', kind: 'angle', required: false, text: '30deg' },
        { owner: 0, id: 'fade', kind: 'percentage', required: false, text: '50%' },
        { owner: 0, id: 'steps', kind: 'number', required: false, text: '2.5' },
        { owner: 0, id: 'cols', kind: 'integer', required: false, text: '2' },
        { owner: 0, id: 'shown', kind: 'boolean', required: false, text: 'false' },
        { owner: 0, id: 'edge', kind: 'geometry', required: false, text: 'blob' },
    ]);
    assert.deepEqual(two.useArguments, []);
    assert.deepEqual(grouped.inputs, []);
    for (const [records, values] of [
        [[[1, 'tone', 1, 'navy']], []], // No such owner.
        [[[0, 'tone', 12, 'navy']], []], // No such kind.
        [[[0, 'tone', 1 | 512, 'navy']], []], // Bits above the required flag.
        [[[0, 'Tone!', 1, 'navy']], []], // Not a name.
        [[[0, 'tone', 1, 'navy']], [[0, 0]]], // Node 0 is a group, no use.
        [[[0, 'tone', 1, 'navy']], [[0, 1]]], // No such input.
    ])
        assert.throws(() => decoded(records, values), /publishing graph/);
    // Bytes after a text's end are zero; and the counts cover the rest of the graph exactly.
    const stray = tail([[0, 'tone', 1, 'navy']]);
    stray[16 + 80 + 6] = 1;
    assert.throws(() => graphDecode(groupResponse(groupFixture(), stray)), /publishing graph/);
    const short = tail([[0, 'tone', 1, 'navy']]).subarray(0, 16 + 100);
    assert.throws(() => graphDecode(groupResponse(groupFixture(), short)), /publishing graph/);
    const long = Buffer.concat([tail([[0, 'tone', 1, 'navy']]), Buffer.alloc(8)]);
    assert.throws(() => graphDecode(groupResponse(groupFixture(), long)), /publishing graph/);
}
assert.equal(grouped.owners[0].kind, 'artwork');
assert.equal(grouped.nodes[0].layer, 'notes');
assert.deepEqual(grouped.shapes, [{ id: 'window' }]);
assert.deepEqual(grouped.nodes[0].effects, {
    position: true,
    rotation: true,
    scale: false,
    clip: true,
    mask: false,
    opacity: true,
    matrix: false,
    blend: true,
    shadow: true,
    glow: false,
    feather: false,
});
assert.equal(grouped.nodes[0].nonPrinting, true);
assert.deepEqual(grouped.nodes[0].world, [
    '4294967296',
    '-2147483648',
    '2147483648',
    '4294967296',
    '-8589934592',
    '0',
]);
assert.deepEqual(grouped.nodes[0].values, {
    position: [
        { numerator: '3', denominator: '2', negative: false },
        { numerator: '1', denominator: '4', negative: true },
    ],
    origin: null,
    rotation: { numerator: '15', denominator: '1', negative: true },
    skew: null,
    scale: null,
    opacity: { numerator: '4', denominator: '5', negative: false },
    clipId: 'lens',
    maskId: '',
    clipRect: null,
    box: [
        { numerator: '2', denominator: '1', negative: false },
        { numerator: '3', denominator: '2', negative: false },
    ],
    fit: 'stretch',
    contentAlign: 'bottom-left',
    clipBounds: true,
    clipOutline: false,
    blend: 'screen',
    shadow: {
        paint: [10, 20, 30],
        offset: [
            { numerator: '5', denominator: '127', negative: false },
            { numerator: '1', denominator: '3', negative: true },
        ],
        blur: { numerator: '10', denominator: '127', negative: false },
        opacity: { numerator: '3', denominator: '4', negative: false },
    },
    glow: null,
    feather: null,
    wrap: 'none',
    wrapSide: 'both',
    wrapGap: '',
    wrapOutline: false,
    arrange: 'none',
    columns: null,
    rows: null,
    gap: null,
    arranged: false,
});
// A group clips by a library's outline, its qualified name; a name of three parts is no id.
{
    const clipped = (name) => {
        const bytes = groupFixture();
        bytes.fill(0, 808 + 120 + 384, 808 + 120 + 448);
        bytes.write(name, 808 + 120 + 384);
        return groupResponse(bytes);
    };
    assert.equal(
        graphDecode(clipped('house.lens')).publishing.nodes[0].values.clipId,
        'house.lens',
    );
    assert.throws(() => graphDecode(clipped('a.house.lens')), /Invalid native publishing graph/);
}
// A node's text wrap (LANGUAGE §5) at 1048: whether text can follow its outline in bit 0, its kind
// in bits 16 to 23 (none, bounds, jump, jump-column, outline), its side in bits 24 to 31 (both,
// largest, left, right, inside, outside); nothing else, no kind past outline, no side past outside.
// Its gap is a name, as its option writes it: one length or a record of its edges.
{
    const wrapped = (n, gap = '') => {
        const bytes = groupFixture();
        bytes.writeBigUInt64BE(n, 808 + 120 + 1048);
        bytes.write(gap, 808 + 120 + 1168);
        const values = graphDecode(groupResponse(bytes)).publishing.nodes[0].values;
        return [values.wrap, values.wrapSide, values.wrapGap, values.wrapOutline];
    };
    assert.deepEqual(wrapped((1n << 16n) | (5n << 24n) | 1n, '8.5pt'), [
        'bounds',
        'outside',
        '8.5pt',
        true,
    ]);
    assert.deepEqual(wrapped(2n << 16n, '(top: 3mm, outside: 1in)'), [
        'jump',
        'both',
        '(top: 3mm, outside: 1in)',
        false,
    ]);
    assert.deepEqual(wrapped((4n << 16n) | (1n << 24n)), ['outline', 'largest', '', false]);
    for (const n of [2n, 1n << 8n, 5n << 16n, 6n << 24n, (1n << 16n) | (1n << 32n), 1n << 63n])
        assert.throws(() => wrapped(n), /publishing graph/);
}
// `clip: outline`: 2 in the word at 800, where 1 is `clip: bounds`.
{
    const bytes = groupFixture();
    bytes.writeBigUInt64BE(2n, 808 + 120 + 800);
    const values = graphDecode(groupResponse(bytes)).publishing.nodes[0].values;
    assert.deepEqual([values.clipBounds, values.clipOutline], [false, true]);
}
// A group's arrangement at 1056: its kind in bits 0 and 1, bit 2 a grid counted by
// rows, bit 3 a node an arrangement moves, a grid's count from bit 16 (exactly a grid's); its gap
// at 1064 when it arranges, zero otherwise; nothing else.
{
    const arranged = (n, gap = 0n) => {
        const bytes = groupFixture();
        bytes.writeBigUInt64BE(n, 808 + 120 + 1056);
        // Its gap, zero when unsaid, is there exactly when it arranges.
        if (gap || n & 3n) {
            bytes.writeBigUInt64BE(gap, 808 + 120 + 1064);
            bytes.writeBigUInt64BE(gap ? 254n : 1n, 808 + 120 + 1072);
        }
        return graphDecode(groupResponse(bytes)).publishing.nodes[0].values;
    };
    const grid = arranged(3n | 4n | (3n << 16n), 5n);
    assert.deepEqual(
        [grid.arrange, grid.columns, grid.rows, grid.gap, grid.arranged],
        ['grid', null, 3, { numerator: '5', denominator: '254', negative: false }, false],
    );
    const row = arranged(1n | 8n);
    assert.deepEqual([row.arrange, row.columns, row.rows, row.arranged], ['row', null, null, true]);
    assert.equal(arranged(3n | (2n << 16n)).columns, 2);
    assert.equal(arranged(8n).arranged, true);
    for (const [n, gap] of [
        [3n, 0n],
        [1n | (2n << 16n), 0n],
        [1n | 4n, 0n],
        [16n, 0n],
        [0n, 5n],
    ])
        assert.throws(() => arranged(n, gap), /publishing graph/);
}
// Two reduced, signed angles, both strictly inside ±90 degrees. A group has
// no box corners or style bits. A missing half cannot be read as a zero.
{
    const skew = (words) => {
        const bytes = groupFixture();
        words.forEach((value, i) =>
            bytes.writeBigUInt64BE(BigInt(value), 808 + 120 + 1088 + 8 * i),
        );
        return graphDecode(groupResponse(bytes)).publishing.nodes[0].values.skew;
    };
    assert.deepEqual(skew([5, 2, 1, 0, 1, 0]), [
        { numerator: '5', denominator: '2', negative: true },
        { numerator: '0', denominator: '1', negative: false },
    ]);
    for (const bad of [
        [1, 1, 0],
        [0, 0, 0, 1, 1, 0],
        [1, 1, 2, 0, 1, 0],
        [1, 1, 0, 90, 1, 1],
        [2, 4, 0, 1, 1, 0],
        [0, 1, 0, 0, 1, 0, 1],
    ])
        assert.throws(() => skew(bad), /publishing graph/);
}
assert.deepEqual(grouped.nodes[0].content, ['8589934592', '0', '0', '4294967296', '-1', '0']);
// Flag 128 marks a use of an artwork; bits 8 to 12 a blend mode, 1 to 15; 13 and 14 a shadow and
// a glow, each with its parts (a glow's here are none); nothing above.
for (const [at, n] of [
    [128, 16 << 8],
    [128, 1 << 16],
    [128, 1 | 2 | 8 | 32 | (2 << 8) | (1 << 13) | (1 << 15)],
    [1032, 3],
    [128, 1 | 2 | 8 | 32 | (2 << 8) | (3 << 13)],
    [128, 1 | 2 | 8 | 32 | (2 << 8)],
    [872, 0],
    [808, 1 << 24],
    [136, 2],
    [296, 0],
    [784, 4],
    [792, 9],
    [800, 3],
]) {
    const bytes = groupFixture();
    bytes.writeBigUInt64BE(BigInt(n), 808 + 120 + at);
    if (at !== 296) assert.throws(() => graphDecode(groupResponse(bytes)), /publishing graph/);
    else assert.equal(graphDecode(groupResponse(bytes)).publishing.nodes[0].values.rotation, null);
}
// Every blend mode the engine has (litryn_publishing_blend, as the generated names read it from
// its header) is read by its name, normal as none.
for (const [mode, name] of BLENDS.entries()) {
    const bytes = groupFixture(),
        at = 808 + 120 + 128;
    const flags = bytes.readBigUInt64BE(at) & ~(31n << 8n);
    bytes.writeBigUInt64BE(flags | (BigInt(mode) << 8n), at);
    assert.equal(graphDecode(groupResponse(bytes)).publishing.nodes[0].values.blend, name);
}
// A frame node's own paint and corner (LANGUAGE §5), literal offsets 808 fill and 816 stroke
// paint (0 none, 1 written but not as a name, 2 to 12 the built-in colours, 13 + k shared value k),
// 824 the stroke's form, 832 its width, 856 the corner's form, 864 its top-left radius
// and, from 1088, the other three, 1160 the parts it takes from its object style (bit 0
// fill, 1 the stroke's paint, 2 its width, 3 + k edge k's paint, 7 + k its width, 11 + k corner
// k). A group carries none of it.
{
    const framed = (words) => {
        const bytes = groupFixture();
        const at = 808 + 120;
        bytes.writeBigUInt64BE(1n, at + 64); // kind frame
        // A frame has no shadow: its flag and parts go; the box's words are its own.
        bytes.writeBigUInt64BE(1n | 2n | 8n | 32n | (2n << 8n), at + 128);
        bytes.fill(0, at + 808, at + 1032);
        for (const [offset, n] of words) bytes.writeBigUInt64BE(BigInt(n), at + offset);
        return groupResponse(bytes);
    };
    const paint = [
        [808, 2],
        [816, 1],
        [824, 2],
        [832, 1],
        [840, 48],
        [856, 2],
        [864, 1],
        [872, 9],
        [1096, 1],
        [1112, 1],
        [1120, 18],
        [1136, 1],
        [1144, 9],
        [1160, 1 | 4 | (1 << 12)],
    ];
    // A frame has no wrap of its own: its word at 1048 stays zero.
    assert.throws(() => graphDecode(framed([[1048, 1 << 16]])), /publishing graph/);
    assert.throws(() => graphDecode(framed([[1048, 1]])), /publishing graph/);
    // The flags' high bits hold a style row plus one. This graph has one style.
    assert.equal(graphDecode(framed([[128, 1 << 16]])).publishing.nodes[0].ownStyle, 0);
    assert.throws(() => graphDecode(framed([[128, 2 << 16]])), /publishing graph/);
    assert.deepEqual(graphDecode(framed(paint)).publishing.nodes[0].box, {
        fill: { kind: 'named', name: 'black' },
        stroke: { kind: 'written' },
        strokeForm: 'record',
        strokeWidth: { numerator: '1', denominator: '48', negative: false },
        corner: 'record',
        radius: { numerator: '1', denominator: '9', negative: false },
        radii: [
            { numerator: '1', denominator: '9', negative: false },
            { numerator: '0', denominator: '1', negative: false },
            { numerator: '1', denominator: '18', negative: false },
            { numerator: '1', denominator: '9', negative: false },
        ],
        fromStyle: {
            fill: true,
            paint: false,
            width: true,
            edgePaint: [false, false, false, false],
            edgeWidth: [false, false, false, false],
            corners: [false, true, false, false],
        },
        edges: null,
    });
    assert.deepEqual(graphDecode(framed([])).publishing.nodes[0].box, {
        fill: { kind: 'none' },
        stroke: { kind: 'none' },
        strokeForm: 'none',
        strokeWidth: null,
        corner: 'none',
        radius: null,
        radii: null,
        fromStyle: {
            fill: false,
            paint: false,
            width: false,
            edgePaint: [false, false, false, false],
            edgeWidth: [false, false, false, false],
            corners: [false, false, false, false],
        },
        edges: null,
    });
    // No shared value 0 here, no fifth stroke form or third corner form, and a stroke has a width;
    // no radius past the first without a corner, no sixteenth style bit.
    for (const words of [
        [[808, 13]],
        [[824, 5]],
        [[856, 3]],
        [[816, 2]],
        [[1096, 1]],
        [[1160, 1 << 15]],
    ])
        assert.throws(() => graphDecode(framed(words)), /publishing graph/);
    // A stroke by edge (LANGUAGE §12): form 4 at 824, then each edge, top, right, bottom and
    // left, 40 bytes from 888: its form (0 not written, 1 a paint, 2 a record, 3 a line's name),
    // its paint as above, and its width when it paints.
    const edged = [
        [816, 1],
        [824, 4],
        [832, 1],
        [840, 72],
        [888, 1],
        [896, 2],
        [904, 1],
        [912, 72],
        [968, 2],
        [976, 3],
        [984, 1],
        [992, 36],
        [1008, 1],
    ];
    assert.deepEqual(graphDecode(framed(edged)).publishing.nodes[0].box.edges, [
        {
            edge: 'top',
            form: 'paint',
            paint: { kind: 'named', name: 'black' },
            width: { numerator: '1', denominator: '72', negative: false },
        },
        { edge: 'right', form: 'none', paint: { kind: 'none' }, width: null },
        {
            edge: 'bottom',
            form: 'record',
            paint: { kind: 'named', name: 'white' },
            width: { numerator: '1', denominator: '36', negative: false },
        },
        { edge: 'left', form: 'paint', paint: { kind: 'none' }, width: null },
    ]);
    // Edges exactly with form 4; a painted edge has a width and an unpainted one none; an edge
    // not written paints nothing; no fourth edge form.
    for (const words of [
        edged.filter(([at]) => at !== 824),
        [[888, 1]],
        [...edged, [928, 1], [936, 2]],
        edged.filter(([at]) => at !== 912),
        [...edged, [936, 2], [952, 1], [960, 72]],
        [...edged, [1008, 4]],
    ])
        assert.throws(() => graphDecode(framed(words)), /publishing graph/);
    assert.equal(grouped.nodes[0].box, undefined);
}
console.log(
    'PASS literal group node: effect flags, closed non-printing word, signed Q31.32 world and children matrix, authored values, box and fit, artwork owner and shape records, and frame paint',
);

// Request bytes, written out by hand: never derived from the encoder under test.
const word = (bytes, at) => bytes.readBigUInt64BE(at);
const zeroLength = [0n, 1n, 0n];
const lengthAt = (bytes, at) => [word(bytes, at), word(bytes, at + 8), word(bytes, at + 16)];
const inch = (numerator, denominator = '1', negative = false) => ({
    numerator,
    denominator,
    negative,
});
const hash = 'ab'.repeat(32);
// The key and the page, names: a u64 length, then the bytes zero padded to a multiple of eight.
// Then the words: operation 0, digest 8, x y width height 40, specified 136, fit 144,
// content-align 152, window 160, 256 bytes. Every unused length is 0/1/false.
const nameAt = (bytes, at) => bytes.subarray(at + 8, at + 8 + Number(word(bytes, at))).toString();
const nameEnd = (bytes, at) => at + 8 + Math.ceil(Number(word(bytes, at)) / 8) * 8;
const wordsAt = (bytes) => nameEnd(bytes, nameEnd(bytes, 0));
const imageWord = (bytes, at) => word(bytes, wordsAt(bytes) + at);
const imageLength = (bytes, at) => lengthAt(bytes, wordsAt(bytes) + at);
const unusedWindow = (bytes) => [160, 184, 208, 232].map((at) => imageLength(bytes, at));
// An image has no id: an existing one is `#N`, a new one has no key.
const imageBytes = imagePayload({
    operation: 'update',
    imageId: '#3',
    pageId: '@body/2',
    digest: hash,
    lengths: [inch('1', '4', true), inch('2'), inch('3'), null],
});
assert.equal(imageBytes.length, 16 + 16 + 256);
// A generated page's occurrence and a node's number have no ceiling (DEVELOPMENT "No artificial
// limits"): the ten-thousandth page and the millionth node are named as the first are.
{
    const far = imagePayload({
        operation: 'update',
        imageId: '#1234567',
        pageId: '@body/10000',
        digest: hash,
        lengths: [inch('1'), inch('2'), inch('3'), null],
    });
    assert.equal(nameAt(far, 0), '#1234567');
    assert.equal(nameAt(far, 16), '@body/10000');
}
assert.equal(nameAt(imageBytes, 0), '#3');
assert.equal(nameAt(imageBytes, 16), '@body/2');
assert.equal(wordsAt(imageBytes), 32);
assert.equal(imageWord(imageBytes, 0), 1n);
assert.equal(imageBytes.subarray(40, 72).toString('hex'), hash);
assert.deepEqual(imageLength(imageBytes, 40), [1n, 4n, 1n]);
assert.deepEqual(imageLength(imageBytes, 64), [2n, 1n, 0n]);
assert.deepEqual(imageLength(imageBytes, 88), [3n, 1n, 0n]);
assert.deepEqual(imageLength(imageBytes, 112), zeroLength);
assert.equal(imageWord(imageBytes, 136), 1n);
assert.equal(imageWord(imageBytes, 144), 0n);
assert.equal(imageWord(imageBytes, 152), 0n);
assert.deepEqual(unusedWindow(imageBytes), Array(4).fill(zeroLength));
// A height alone, a new image with no key, and its PNG after the words.
const tallImage = imagePayload({
    operation: 'create',
    imageId: '',
    pageId: 'p',
    digest: hash,
    lengths: [inch('1'), inch('1'), null, inch('2')],
    png: 'AP8N',
});
assert.equal(tallImage.length, 8 + 16 + 256 + 3);
assert.equal(word(tallImage, 0), 0n); // No key.
assert.equal(nameAt(tallImage, 8), 'p');
assert.equal(imageWord(tallImage, 0), 0n);
assert.deepEqual(imageLength(tallImage, 88), zeroLength);
assert.deepEqual(imageLength(tallImage, 112), [2n, 1n, 0n]);
assert.equal(imageWord(tallImage, 136), 2n);
assert.deepEqual([...tallImage.subarray(24 + 256)], [0, 255, 13]);
// Neither size: the natural one.
const naturalImage = imagePayload({
    operation: 'create',
    imageId: '',
    pageId: 'p',
    digest: hash,
    lengths: [inch('1'), inch('1'), null, null],
});
assert.equal(imageWord(naturalImage, 136), 0n);
assert.deepEqual(imageLength(naturalImage, 88), zeroLength);
// Fit once: the key alone; its page is empty.
const fitOnce = imagePayload({ operation: 'fit-once', imageId: '#4' });
assert.equal(fitOnce.length, 16 + 8 + 256);
assert.equal(nameAt(fitOnce, 0), '#4');
assert.equal(imageWord(fitOnce, 0), 2n);
assert.ok(fitOnce.subarray(16, 64).every((byte, i) => byte === 0 || i === 15));
assert.deepEqual(
    [40, 64, 88, 112].map((at) => imageLength(fitOnce, at)),
    Array(4).fill(zeroLength),
);
assert.deepEqual(
    [136, 144, 152].map((at) => imageWord(fitOnce, at)),
    [0n, 0n, 0n],
);
assert.deepEqual(unusedWindow(fitOnce), Array(4).fill(zeroLength));
// Crop: the window, and the image's x, y and width, in crop space; no page, digest or size bit.
const crop = imagePayload({
    operation: 'crop',
    imageId: '#3',
    window: [inch('1', '2'), inch('1', '4', true), inch('2'), inch('3', '2')],
    placed: [inch('1', '8', true), inch('0'), inch('4')],
});
assert.equal(crop.length, 16 + 8 + 256);
assert.equal(imageWord(crop, 0), 3n);
assert.ok(crop.subarray(16, 64).every((byte, i) => byte === 0 || i === 15));
assert.deepEqual(imageLength(crop, 40), [1n, 8n, 1n]);
assert.deepEqual(imageLength(crop, 64), zeroLength);
assert.deepEqual(imageLength(crop, 88), [4n, 1n, 0n]);
assert.deepEqual(imageLength(crop, 112), zeroLength);
assert.deepEqual(
    [136, 144, 152].map((at) => imageWord(crop, at)),
    [0n, 0n, 0n],
);
assert.deepEqual(imageLength(crop, 160), [1n, 2n, 0n]);
assert.deepEqual(imageLength(crop, 184), [1n, 4n, 1n]);
assert.deepEqual(imageLength(crop, 208), [2n, 1n, 0n]);
assert.deepEqual(imageLength(crop, 232), [3n, 2n, 0n]);
// Fit: 0 none, 1 contain, 2 cover, 3 stretch, and a position 0 to 8, row by row; centre (4)
// when none is named, and nothing with none.
const fitBytes = (fit, contentAlign) =>
    imagePayload({
        operation: 'fit',
        imageId: '#3',
        fit,
        ...(contentAlign ? { contentAlign } : {}),
    });
const fitted = fitBytes('cover', 'bottom-left');
assert.equal(imageWord(fitted, 0), 4n);
assert.deepEqual(
    [136, 144, 152].map((at) => imageWord(fitted, at)),
    [0n, 2n, 6n],
);
assert.deepEqual(
    [40, 64, 88, 112].map((at) => imageLength(fitted, at)),
    Array(4).fill(zeroLength),
);
assert.deepEqual(unusedWindow(fitted), Array(4).fill(zeroLength));
assert.deepEqual(
    [144, 152].map((at) => imageWord(fitBytes('contain'), at)),
    [1n, 4n],
);
assert.deepEqual(
    [144, 152].map((at) => imageWord(fitBytes('stretch', 'top-left'), at)),
    [3n, 0n],
);
assert.deepEqual(
    [144, 152].map((at) => imageWord(fitBytes('none'), at)),
    [0n, 0n],
);
// The image file, one selection, and a place in the line or a figure after the paragraph.
const insertImage = {
    operation: 'insert',
    imageId: '',
    digest: hash,
    png: 'AQL/Aw==',
    visual: false,
    target: Array(10).fill('0'),
    from: 23,
    to: 29,
    place: 'line',
};
for (const visual of [false, true]) {
    const target = insertImage.target.map((_, i) => (visual ? String(i + 3) : '0'));
    const payload = imagePayload({
        ...insertImage,
        visual,
        target,
        place: visual ? 'block' : 'line',
    });
    assert.equal(wordsAt(payload), 16);
    assert.equal(imageWord(payload, 0), 5n);
    assert.equal(payload.subarray(24, 56).toString('hex'), hash);
    assert.deepEqual(
        [40, 64, 88, 112].map((at) => imageLength(payload, at)),
        Array(4).fill(zeroLength),
    );
    assert.deepEqual(
        [136, 144, 152].map((at) => imageWord(payload, at)),
        [0n, 0n, 0n],
    );
    assert.deepEqual(unusedWindow(payload), Array(4).fill(zeroLength));
    assert.deepEqual(
        Array.from({ length: 16 }, (_, i) => imageWord(payload, 256 + i * 8)),
        [visual ? 1n : 0n, 0n, 0n, 23n, 29n, ...target.map(BigInt), visual ? 2n : 0n],
    );
    assert.deepEqual([...payload.subarray(16 + 256 + 128)], [1, 2, 255, 3]);
}
const placing = {
    operation: 'update',
    imageId: '#3',
    pageId: 'p',
    digest: hash,
    lengths: [inch('1'), inch('1'), inch('2'), null],
};
for (const bad of [
    { ...insertImage, imageId: '#8' },
    { ...insertImage, pageId: 'p' },
    { ...insertImage, lengths: placing.lengths },
    { ...insertImage, png: undefined },
    { ...insertImage, png: '' },
    { ...insertImage, target: [] },
    { ...insertImage, place: 'behind' },
    { ...insertImage, place: 'first' },
    { ...placing, place: 'line' },
    // A name is never an image's; a new one has no key.
    { ...placing, imageId: 'photo' },
    { ...placing, operation: 'create', imageId: 'photo' },
    { ...placing, operation: 'create', imageId: '#3' },
    { operation: 'fit-once', imageId: 'photo' },
    { operation: 'move', imageId: '#3' },
    { operation: 'delete', imageId: '#3' },
    { ...placing, digest: 'ab' },
    { ...placing, lengths: [] },
    // Both sizes: a box is a group's.
    { ...placing, lengths: [inch('1'), inch('1'), inch('2'), inch('2')] },
    { ...placing, lengths: [inch('1'), inch('1'), inch('0'), null] },
    { ...placing, lengths: [inch('1'), inch('1'), inch('2', '1', true), null] },
    { ...placing, window: [inch('0'), inch('0'), inch('1'), inch('1')] },
    { ...placing, fit: 'contain' },
    { operation: 'fit-once', imageId: '#3', pageId: 'p' },
    { operation: 'fit-once', imageId: '' },
    { operation: 'crop', imageId: '#3', window: [inch('1')], placed: [] },
    {
        operation: 'crop',
        imageId: '#3',
        window: [inch('0'), inch('0'), inch('0'), inch('1')],
        placed: [inch('0'), inch('0'), inch('1')],
    },
    {
        operation: 'crop',
        imageId: '#3',
        window: [inch('0'), inch('0'), inch('1'), inch('1')],
        placed: [inch('0'), inch('0'), inch('1')],
        lengths: [],
    },
    { operation: 'fit', imageId: '#3', fit: 'fill' },
    { operation: 'fit', imageId: '#3', fit: 'none', contentAlign: 'top' },
    { operation: 'fit', imageId: '#3', fit: 'cover', contentAlign: 'middle' },
])
    assert.throws(() => imagePayload(bad), /image|object ID/i);
// A name: its u64 byte length, then its bytes zero padded to a multiple of eight.
const subject = (name) => {
    const bytes = Buffer.alloc(8 + Math.ceil(name.length / 8) * 8);
    bytes.writeBigUInt64BE(BigInt(name.length));
    bytes.write(name, 8);
    return bytes;
};
// The action word and two deltas (56 bytes), the empty target and before, then the name at 72;
// the 160-byte extension follows the name.
const extensionAt = (payload) => 80 + Math.ceil(Number(word(payload, 72)) / 8) * 8;
// The name at 72, as text.
const nameOf = (payload) => payload.subarray(80, 80 + Number(word(payload, 72))).toString();
const setScale = treePayload(
    {
        action: 'set',
        ids: ['hero'],
        field: 'scale',
        value: [
            { numerator: '3', denominator: '2' },
            { numerator: '1', denominator: '2' },
        ],
    },
    [subject('hero')],
);
assert.equal(setScale.length, 56 + 3 * 8 + 160 + 16);
assert.equal(word(setScale, 0), 8n);
const tail = extensionAt(setScale);
assert.equal(tail, 80);
assert.equal(word(setScale, tail), 2n);
assert.equal(word(setScale, tail + 8), 0n);
assert.deepEqual(lengthAt(setScale, tail + 16), [3n, 2n, 0n]);
assert.deepEqual(lengthAt(setScale, tail + 40), [1n, 2n, 0n]);
assert.equal(word(setScale, tail + 160), 4n);
assert.equal(setScale.subarray(tail + 168, tail + 172).toString(), 'hero');
const clearClip = treePayload({ action: 'set', ids: ['hero'], field: 'clip', value: null }, []);
assert.equal(word(clearClip, extensionAt(clearClip)), 4n);
assert.equal(word(clearClip, extensionAt(clearClip) + 8), 1n);
const clipRect = treePayload(
    {
        action: 'set',
        ids: ['hero'],
        field: 'clip',
        value: { rect: [inch('1', '2', true), inch('0'), inch('2'), inch('3')] },
    },
    [],
);
assert.deepEqual(lengthAt(clipRect, 8), [1n, 2n, 1n]);
assert.deepEqual(lengthAt(clipRect, 32), zeroLength);
assert.deepEqual(lengthAt(clipRect, extensionAt(clipRect) + 64), [2n, 1n, 0n]);
assert.deepEqual(lengthAt(clipRect, extensionAt(clipRect) + 88), [3n, 1n, 0n]);
const named = treePayload({ action: 'set', ids: ['hero'], field: 'mask', value: 'fade' }, []);
assert.equal(word(named, extensionAt(named)), 5n);
assert.equal(nameOf(named), 'fade');
// Matrix (only cleared) is field 7.
const matrixClear = treePayload({ action: 'set', ids: ['hero'], field: 'matrix', value: null }, []);
assert.equal(word(matrixClear, extensionAt(matrixClear)), 7n);
assert.equal(word(matrixClear, extensionAt(matrixClear) + 8), 1n);
assert.equal(word(matrixClear, extensionAt(matrixClear) + 112), 0n);
// A group's box takes the two length slots; a fit and a position are names, as a clip's `bounds` is.
const boxSet = treePayload(
    { action: 'set', ids: ['hero'], field: 'box', value: [inch('2'), inch('3', '2')] },
    [],
);
assert.equal(word(boxSet, extensionAt(boxSet)), 8n);
assert.deepEqual(lengthAt(boxSet, extensionAt(boxSet) + 64), [2n, 1n, 0n]);
assert.deepEqual(lengthAt(boxSet, extensionAt(boxSet) + 88), [3n, 2n, 0n]);
const fitSet = treePayload({ action: 'set', ids: ['hero'], field: 'fit', value: 'cover' }, []);
assert.equal(word(fitSet, extensionAt(fitSet)), 9n);
assert.equal(nameOf(fitSet), 'cover');
const alignSet = treePayload(
    { action: 'set', ids: ['hero'], field: 'content-align', value: 'top' },
    [],
);
assert.equal(word(alignSet, extensionAt(alignSet)), 10n);
// A blend mode is a name too: field 11.
const blendSet = treePayload(
    { action: 'set', ids: ['hero'], field: 'blend', value: 'multiply' },
    [],
);
assert.equal(word(blendSet, extensionAt(blendSet)), 11n);
assert.equal(nameOf(blendSet), 'multiply');
// A text wrap's gap is spelled as source spells it, all round or at the edge `specified` names, from
// 1; null clears it.
for (const [edge, value, specified] of [
    [undefined, '3mm', 0n],
    ['top', '1/8 * in', 1n],
    ['left', '0pt', 4n],
    ['outside', null, 6n],
]) {
    const gap = treePayload(
        { action: 'set', ids: ['hero'], field: 'wrap-gap', value, ...(edge && { edge }) },
        [],
    );
    assert.equal(word(gap, extensionAt(gap)), 16n);
    assert.equal(word(gap, extensionAt(gap) + 8), value === null ? 1n : 0n);
    assert.equal(word(gap, extensionAt(gap) + 128), specified);
    assert.equal(nameOf(gap), value ?? '');
}
for (const wrong of [{ value: '3mm', edge: 'middle' }, { value: 3 }, { value: '3\0mm' }, {}])
    assert.throws(
        () => treePayload({ action: 'set', ids: ['hero'], field: 'wrap-gap', ...wrong }, []),
        /Invalid wrap gap/,
    );
// A shadow's and a glow's parts: fields 12 and 13, `specified` (at tail + 128) the part.
const shadowBlur = treePayload(
    {
        action: 'set',
        ids: ['hero'],
        field: 'shadow',
        part: 'blur',
        value: { numerator: '10', denominator: '127' },
    },
    [],
);
assert.equal(word(shadowBlur, extensionAt(shadowBlur)), 12n);
assert.equal(word(shadowBlur, extensionAt(shadowBlur) + 128), 2n);
assert.equal(word(shadowBlur, extensionAt(shadowBlur) + 64), 10n);
const glowPaint = treePayload(
    { action: 'set', ids: ['hero'], field: 'glow', part: 'paint', value: { rgb: [1, 2, 3] } },
    [],
);
assert.equal(word(glowPaint, extensionAt(glowPaint)), 13n);
assert.deepEqual(
    [136, 144, 152].map((k) => word(glowPaint, extensionAt(glowPaint) + k)),
    [1n, 2n, 3n],
);
// A feather: field 14, its length in the first length slot.
const featherSet = treePayload(
    {
        action: 'set',
        ids: ['hero'],
        field: 'feather',
        value: { numerator: '15', denominator: '127' },
    },
    [],
);
assert.equal(word(featherSet, extensionAt(featherSet)), 14n);
assert.equal(word(featherSet, extensionAt(featherSet) + 64), 15n);
assert.equal(word(featherSet, extensionAt(featherSet) + 72), 127n);
const glowOff = treePayload(
    { action: 'set', ids: ['hero'], field: 'glow', part: 'effect', value: null },
    [],
);
assert.equal(word(glowOff, extensionAt(glowOff) + 8), 1n);
assert.equal(word(glowOff, extensionAt(glowOff) + 128), 4n);
assert.throws(
    () =>
        treePayload({ action: 'set', ids: ['hero'], field: 'glow', part: 'size', value: null }, []),
    /effect part/,
);
assert.throws(
    () =>
        treePayload(
            {
                action: 'set',
                ids: ['hero'],
                field: 'shadow',
                part: 'paint',
                value: { rgb: [256, 0, 0] },
            },
            [],
        ),
    /effect paint/,
);
const boundsSet = treePayload({ action: 'set', ids: ['hero'], field: 'clip', value: 'bounds' }, []);
assert.equal(word(boundsSet, extensionAt(boundsSet)), 4n);
assert.equal(nameOf(boundsSet), 'bounds');
assert.equal(word(treePayload({ action: 'materialize', ids: ['ring'] }, []), 0), 9n);
assert.equal(word(treePayload({ action: 'copy', ids: ['#3'] }, []), 0), 10n);
assert.equal(word(treePayload({ action: 'mask', ids: ['#2'], name: 'fade' }, []), 0), 11n);
assert.equal(word(treePayload({ action: 'page-copy', ids: ['m'], target: 'p' }, []), 0), 12n);
assert.equal(
    word(treePayload({ action: 'detach', ids: [], target: 'p', name: 'band' }, []), 0),
    13n,
);
for (const bad of [
    { action: 'spin', ids: [] },
    { action: 'set', ids: ['g'], field: 'blend', value: 1 },
    { action: 'set', ids: ['g'], field: 'filter', value: 'blur' },
    { action: 'set', ids: ['g'], field: 'output', value: 'draft' },
    { action: 'set', ids: ['g'], field: 'scale', value: [inch('1')] },
    { action: 'override', ids: ['g'], reset: true },
    // There is no override of an artwork's parts: the action is unknown.
    { action: 'instance-override', ids: ['g'], name: 'w', values: { x: inch('1') } },
])
    assert.throws(() => treePayload(bad, []), /page tree|override|occurrence/i);
console.log(
    'PASS literal requests: image 384 bytes, at most one size, Fit once, crop window and placement, fit and content-align; tree 160-byte extension with set (blend among its fields), instance override, reset, materialize, mask, page copy and detach',
);

// A project file's section: header word 182, a digest32 followed by the file's opaque bytes;
// word 181 is the files generation.
const resourceFixture = () => {
    const b = Buffer.alloc(2040 + 35);
    b.writeBigUInt64BE(35n);
    b.writeBigUInt64BE(76n, 8);
    b.writeBigUInt64BE(1n, 1448);
    b.writeBigUInt64BE(35n, 1456);
    b.fill(0xab, 2040, 2072);
    b.set([0, 255, 13], 2072);
    return b;
};
const resourceDecode = (b) => decodeResponse(b, { protocol: 35, op: 76 });
assert.deepEqual(resourceDecode(resourceFixture()).resource, {
    sha256: 'ab'.repeat(32),
    bytes: 'AP8N',
});
assert.equal(resourceDecode(resourceFixture()).filesGeneration, 1);
for (const [at, n] of [
    [0, 22],
    [1448, 2 ** 53],
    [1456, 0],
    [1456, 32],
    [1456, 1048609],
    [40, 1],
]) {
    const b = resourceFixture();
    b.writeBigUInt64BE(BigInt(n), at);
    assert.throws(() => resourceDecode(b), /Contradictory|for its operation/);
}
assert.throws(() => resourceDecode(resourceFixture().subarray(0, -1)), /Contradictory/);
assert.throws(() => decodeResponse(resourceFixture(), { protocol: 35, op: 2 }), /Contradictory/);
console.log(
    'PASS independent exact file bytes, files generation, identity, version and section framing',
);

// Facts have independent length field184 and versioned opaque bytes, never UTF-8 text.
const factsFixture = () => {
    const b = Buffer.alloc(2040 + 56);
    b.writeBigUInt64BE(35n);
    b.writeBigUInt64BE(44n, 8);
    b.writeBigUInt64BE(56n, 1464);
    b.set([76, 84, 70, 49, 76, 69, 0, 0], 2040);
    return b;
};
const factsDecode = (b) => decodeResponse(b, { protocol: 35, op: 44 });
assert.equal(factsDecode(factsFixture()).facts, factsFixture().subarray(2040).toString('base64'));
for (const [at, n] of [
    [0, 23],
    [8, 43],
    [40, 1],
    [1464, 0],
    [1464, 55],
    [1464, 134217729],
]) {
    const b = factsFixture();
    b.writeBigUInt64BE(BigInt(n), at);
    assert.throws(() => factsDecode(b), /Contradictory|for its operation/);
}
const unknownFacts = factsFixture();
unknownFacts[2043] = 50;
assert.throws(() => factsDecode(unknownFacts), /facts version/);
assert.throws(() => factsDecode(factsFixture().subarray(0, -1)), /Contradictory/);
assert.throws(() => factsDecode(Buffer.concat([factsFixture(), Buffer.alloc(1)])), /Contradictory/);
console.log(
    'PASS independent facts wire: exact bytes, private/format versions, identity, cap and framing',
);

// Independent preflight v1: header words are version/pages/stories/blocked;
// each story flag is overset(1), unplaced(2) or, on the first, the document's problems(4),
// never edit authority.
const preflightFixture = () => {
    const b = Buffer.alloc(2040 + 56);
    b.writeBigUInt64BE(35n);
    b.writeBigUInt64BE(45n, 8);
    b.writeBigUInt64BE(56n, 1472);
    for (const [i, v] of [1, 2, 3, 2, 0, 3, 4].entries())
        b.writeBigUInt64BE(BigInt(v), 2040 + i * 8);
    return b;
};
const preflightDecode = (b) => decodeResponse(b, { protocol: 35, op: 45 });
assert.deepEqual(preflightDecode(preflightFixture()).preflight, {
    pages: 2,
    blocked: 2,
    flags: [0, 3, 4],
});
// An empty publication reports zero pages; that is an answer, not a malformed record.
{
    const empty = preflightFixture();
    empty.writeBigUInt64BE(0n, 2048);
    assert.equal(preflightDecode(empty).preflight.pages, 0);
    // A preflight counts every page: no ceiling (DEVELOPMENT "No artificial limits").
    const long = preflightFixture();
    long.writeBigUInt64BE(1025n, 2048);
    assert.equal(preflightDecode(long).preflight.pages, 1025);
}
for (const [at, n] of [
    [0, 24],
    [8, 44],
    [40, 1],
    [1472, 0],
    [1472, 55],
    [1472, 1057],
    [2040, 2],
    [2056, 0],
    [2056, 4097],
    [2064, 1],
    [2064, 4],
    [2072, 8],
]) {
    const b = preflightFixture();
    b.writeBigUInt64BE(BigInt(n), at);
    assert.throws(() => preflightDecode(b), /Contradictory|preflight/);
}
assert.throws(() => preflightDecode(preflightFixture().subarray(0, -1)), /Contradictory/);
assert.throws(
    () => preflightDecode(Buffer.concat([preflightFixture(), Buffer.alloc(1)])),
    /Contradictory/,
);
for (const op of [46, 47]) {
    const magic = op === 46 ? '%PDF-1.7' : '<svg xml';
    const b = Buffer.alloc(2040 + 10);
    b.writeBigUInt64BE(35n);
    b.writeBigUInt64BE(BigInt(op), 8);
    b.writeBigUInt64BE(10n, 1480);
    b.write(magic, 2040);
    b[2048] = 0;
    b[2081] = 255;
    const decode = (b) => decodeResponse(b, { protocol: 35, op });
    assert.deepEqual(Buffer.from(decode(b).proof, 'base64'), b.subarray(2040));
    for (const [at, n] of [
        [0, 24],
        [8, 45],
        [40, 1],
        [1480, 0],
        [1480, 7],
        [1480, 134217729],
        [1464, 10],
        [1472, 40],
    ]) {
        const bad = Buffer.from(b);
        bad.writeBigUInt64BE(BigInt(n), at);
        assert.throws(() => decode(bad), /Contradictory|for its operation/);
    }
    const bad = Buffer.from(b);
    bad[2040] = 0;
    assert.throws(() => decode(bad), /proof format/);
    assert.throws(() => decode(b.subarray(0, -1)), /Contradictory/);
    assert.throws(() => decode(Buffer.concat([b, Buffer.alloc(1)])), /Contradictory/);
}
console.log(
    'PASS independent preflight/proof wire: literal flags, versions, exact binary bytes, limits, operation and status association',
);

// A preflight's and a proof's answers (replies.ts), each naming what it describes.
const proofAnswer = {
    document: browser.document,
    revision: browser.revision,
    status: 0,
    preflight: null,
    proof: null,
    proofRefusal: null,
    pdfxWarnings: null,
    picturesAsText: null,
    proofPublication: '9',
};
const preflighted = (extra) => parseAnswer('preflight', { ...proofAnswer, ...extra });
const proofed = (extra) => parseAnswer('proof-export', { ...proofAnswer, ...extra });
assert.equal(
    proofed({ proof: Buffer.from('%PDF-1.7\n').toString('base64') }).proofPublication,
    '9',
);
assert.deepEqual(
    preflighted({ preflight: { pages: 2, blocked: 2, flags: [0, 3, 4] } }).preflight.flags,
    [0, 3, 4],
);
// Empty source has no pages and a blank page has no stories: both are answers.
// No page or story ceiling (DEVELOPMENT "No artificial limits").
for (const report of [
    { pages: 0, blocked: 0, flags: [] },
    { pages: 1, blocked: 0, flags: [] },
    { pages: 33, blocked: 0, flags: Array(129).fill(0) },
])
    assert.deepEqual(preflighted({ preflight: report }).preflight, report);
for (const report of [
    { pages: -1, blocked: 0, flags: [0] },
    { pages: 1, blocked: 1, flags: [16] },
    { pages: 1, blocked: 0, flags: [1] },
])
    assert.throws(() => preflighted({ preflight: report }), /preflight preflight$/);
for (const proof of ['', '%%%%', 'AAAA=AAA', 'AAAA====', 'YWJjZA='])
    assert.throws(() => proofed({ proof }), /proof-export proof$/);
assert.throws(
    () => proofed({ proofPublication: '18446744073709551616' }),
    /proof-export proofPublication$/,
);
assert.throws(
    () => proofed({ status: 1, proof: Buffer.from('%PDF-1.7').toString('base64') }),
    /proof-export proof$/,
);
for (const extra of [{ revision: undefined }, { document: '01x' }, { status: undefined }])
    assert.throws(() => proofed(extra), /answer (identity|status)/);
console.log(
    'PASS browser proof observations: exact association, bounded canonical byte envelope and independently specified preflight flags',
);

// Current scoped settings header: literal independent offsets, closed scopes and masks. A
// reading's JSON (the written scopes round the paragraph) follows the other sections.
const scopesJson = Buffer.from('{"scopes":[]}');
const scoped = Buffer.concat([fixture(), scopesJson]);
scoped.writeBigUInt64BE(BigInt(scopesJson.length), 243 * 8);
scoped.writeBigUInt64BE(57n, 8);
scoped.writeBigUInt64BE(0n, 40);
scoped.writeBigUInt64BE(2n, 215 * 8);
scoped.writeBigUInt64BE(8n, 216 * 8);
scoped.writeBigUInt64BE(8n, 217 * 8);
scoped.writeBigUInt64BE(1n, 218 * 8);
scoped.writeBigUInt64BE(4n, 223 * 8);
const scopeResult = decodeResponse(scoped, { protocol: 35, op: 57 });
assert.equal(scopeResult.composition.paragraphs, 2);
assert.equal(scopeResult.composition.mixed, 8);
assert.equal(scopeResult.composition.scopes[3], 4);
{
    // Scope 5: a field an enclosing paragraph scope supplies.
    const enclosed = Buffer.from(scoped);
    enclosed.writeBigUInt64BE(5n, 239 * 8);
    assert.equal(decodeResponse(enclosed, { protocol: 35, op: 57 }).composition.scopes[19], 5);
    // Scope 2 names no supplier: a text owner takes no style (LANGUAGE §6).
    enclosed.writeBigUInt64BE(2n, 239 * 8);
    assert.throws(
        () => decodeResponse(enclosed, { protocol: 35, op: 57 }),
        /Invalid composition scope/,
    );
}
// Words 220..239 are the 20 field suppliers (0 engine to 5 enclosing); 240..242, 200..202 and
// 210..214 are reserved zero; word 121 is a refused reveal's pending page, one-based. Words 123 to
// 125 and 209 are the clipboard's: a copy's source length, and why a paste's source gave way to its
// text, with the bytes of it that is.
// Words 191..198 are the origins of fields 16 to 19 (the scoring's penalties, the direction and
// the composer), after the first sixteen's at 80..111; word 199 is the composer, 1 line.
// Word 203 is a closed tree refusal; word 204 names a refused Open's file, one-based.
{
    // The desired values' and later fields' origins come from their own words.
    const placed = Buffer.from(scoped);
    placed.writeBigUInt64BE(40n, 191 * 8);
    placed.writeBigUInt64BE(44n, 192 * 8);
    placed.writeBigUInt64BE(7n, 195 * 8);
    placed.writeBigUInt64BE(9n, 196 * 8);
    placed.writeBigUInt64BE(3n, 80 * 8);
    placed.writeBigUInt64BE(5n, 81 * 8);
    placed.writeBigUInt64BE(11n, 197 * 8);
    placed.writeBigUInt64BE(13n, 198 * 8);
    placed.writeBigUInt64BE(1n, 199 * 8);
    // Origin 20 (`protrusion-amounts`) past the composer's word.
    placed.writeBigUInt64BE(21n, 200 * 8);
    placed.writeBigUInt64BE(60n, 201 * 8);
    const c = decodeResponse(placed, { protocol: 35, op: 57 }).composition;
    assert.deepEqual(c.origins[19], { from: 11, to: 13 });
    assert.deepEqual(c.origins[20], { from: 21, to: 60 });
    assert.equal(c.composer, 'line');
    assert.deepEqual(c.origins[0], { from: 3, to: 5 });
    assert.deepEqual(c.origins[16], { from: 40, to: 44 });
    assert.deepEqual(c.origins[17], { from: 0, to: 0 });
    assert.deepEqual(c.origins[18], { from: 7, to: 9 });
}
// A refused paste can identify a name anywhere in the supplied source.
{
    const wide = Buffer.from(scoped);
    wide.writeBigUInt64BE(4n, 124 * 8);
    wide.writeBigUInt64BE(65537n, 125 * 8);
    wide.writeBigUInt64BE(65540n, 209 * 8);
    assert.deepEqual(decodeResponse(wide, { protocol: 35, op: 57 }).paste, {
        reason: 'lua',
        problem: null,
        from: 65537,
        to: 65540,
    });
}
// A scope counts every selected paragraph: no ceiling (DEVELOPMENT "No artificial limits").
{
    const wide = Buffer.from(scoped);
    wide.writeBigUInt64BE(65537n, 215 * 8);
    assert.equal(decodeResponse(wide, { protocol: 35, op: 57 }).composition.paragraphs, 65537);
    // A style's index has no ceiling: the 129th and the 100,000th are named as the first is.
    for (const style of [129, 100000]) {
        wide.writeBigUInt64BE(BigInt(style), 218 * 8);
        assert.equal(decodeResponse(wide, { protocol: 35, op: 57 }).composition.style, style);
    }
}
for (const [at, v] of [
    [216, 8388608],
    [217, 8388608],
    [218, 2 ** 53],
    [219, 2],
    // Scopes run 0-5 (5 an enclosing paragraph scope).
    [223, 6],
    [238, 6],
    [239, 6],
    [240, 6],
    [241, 1],
    [242, 1],
    [199, 2],
    [202, 1],
    [203, 99],
    [204, 1],
    // Field 206 is a refused change's problem: a code outside 3001-3999 is
    // refused.
    [206, 1],
    // A copy's source is within its clipboard's bytes, a paste's reason is a closed one, and the
    // bytes it names run forward.
    [123, 1],
    [124, 1],
    [124, 255],
    [124, 2999 * 256],
    [125, 1],
    [209, 1],
    [209, 2 ** 32],
]) {
    const bad = Buffer.from(scoped);
    bad.writeBigUInt64BE(BigInt(v), at * 8);
    assert.throws(
        () => decodeResponse(bad, { protocol: 35, op: 57 }),
        /scope|origin|composer|tree refusal|refused file|refusal problem|optimizer usage|Invalid paste/,
    );
}
{
    // Word 122 counts additional keys taken in a committed visual edit.
    const visual = fixture();
    visual.writeBigUInt64BE(1n, 122 * 8);
    assert.throws(
        () => decodeResponse(visual, { protocol: 35, op: 2 }),
        /Invalid repeated for its operation/,
    );
    visual.writeBigUInt64BE(3n, 8);
    for (const keys of [1, 128, 255]) {
        visual.writeBigUInt64BE(BigInt(keys), 122 * 8);
        assert.equal(decodeResponse(visual, { protocol: 35, op: 3 }).repeated, keys);
    }
    visual.writeBigUInt64BE(256n, 122 * 8);
    assert.throws(
        () => decodeResponse(visual, { protocol: 35, op: 3 }),
        /Invalid visual repeat count/,
    );
    visual.writeBigUInt64BE(1n, 122 * 8);
    visual.writeBigUInt64BE(0n, 6 * 8);
    assert.throws(
        () => decodeResponse(visual, { protocol: 35, op: 3 }),
        /Invalid visual repeat count/,
    );
}
{
    // Word 212 tells that a committed visual edit left its caret formatting for what is typed next.
    const visual = fixture();
    const read = (op) => decodeResponse(visual, { protocol: 35, op });
    visual.writeBigUInt64BE(1n, 212 * 8);
    assert.throws(() => read(2), /Invalid formats kept for its operation/);
    visual.writeBigUInt64BE(3n, 8);
    assert.equal(read(3).formatsKept, true);
    visual.writeBigUInt64BE(2n, 212 * 8);
    assert.throws(() => read(3), /Invalid kept formats/);
    visual.writeBigUInt64BE(1n, 212 * 8);
    visual.writeBigUInt64BE(0n, 6 * 8);
    assert.throws(() => read(3), /Invalid kept formats/);
}
{
    // A reveal names a pending page only when it is refused, as a safe integer: a success naming
    // one is malformed.
    const named = Buffer.from(scoped);
    named.writeBigUInt64BE(1n, 121 * 8);
    assert.throws(() => decodeResponse(named, { protocol: 35, op: 57 }), /Invalid reveal page/);
    named.writeBigUInt64BE(2n ** 53n, 121 * 8);
    assert.throws(() => decodeResponse(named, { protocol: 35, op: 57 }), /Invalid reveal page/);
}
{
    // Every operation's refusal may name its problem, a code of the document's (3001 to 3999); any
    // other code, or one beside a success, is malformed. The operations are the protocol's own.
    const { operations } = JSON.parse(fs.readFileSync('protocol/editor_app.json', 'utf8'));
    for (const [name, op] of Object.entries(operations)) {
        const answered = (status, problem) => {
            const b = fixture();
            b.writeBigUInt64BE(BigInt(op), 8);
            b.writeBigUInt64BE(BigInt(status), 5 * 8);
            b.writeBigUInt64BE(BigInt(problem), 206 * 8);
            return decodeResponse(b, { protocol: 35, op });
        };
        for (const problem of [3001, 3021, 3999])
            assert.equal(answered(1, problem).refusalProblem, problem, name);
        assert.equal(answered(1, 0).refusalProblem, null, name);
        for (const problem of [1, 3000, 4000, 2n ** 64n - 1n])
            assert.throws(() => answered(1, problem), /refusal problem/, `${name} ${problem}`);
        // (A proof or a graph answered 0 without its bytes is refused for that first.)
        assert.throws(
            () => answered(0, 3021),
            /refusal problem|Contradictory|for its operation/,
            name,
        );
    }
}
{
    // A field only some operations carry (protocol/editor_app.json `carriers`) is malformed in
    // every other operation's response, answered or refused, and in a carrier's of the other
    // status; a carrier answered without one it always carries is malformed too. Every operation
    // and every such field, from the protocol itself: a field the engine may lawfully send never
    // ends the session because a list here fell behind.
    const protocol = JSON.parse(fs.readFileSync('protocol/editor_app.json', 'utf8'));
    const notCarried = (field) => new RegExp(`${field.replaceAll('_', ' ')} for its operation`);
    for (const [name, op] of Object.entries(protocol.operations)) {
        for (const run of protocol.carriers) {
            const field = protocol.response.indexOf(run.fields[0]);
            const carrier = run.operations.includes(name);
            for (const answered of [true, false]) {
                const b = fixture();
                b.writeBigUInt64BE(BigInt(op), 8);
                b.writeBigUInt64BE(answered ? 0n : 1n, 5 * 8);
                b.writeBigUInt64BE(1n, field * 8);
                const lawful = carrier && answered === (run.when === 'answered');
                const why = `${name} ${run.fields[0]} ${answered ? 'answered' : 'refused'}`;
                // A lawful field may still be refused for what it says (a section's bytes, here
                // none): never as not carried.
                let error = null;
                try {
                    decodeResponse(b, { protocol: 35, op });
                } catch (e) {
                    error = e;
                }
                const named = notCarried(run.fields[0]).test(error?.message ?? '');
                assert.equal(named, !lawful, `${why}: ${error?.message}`);
            }
            if (carrier && run.required) {
                const b = fixture();
                b.writeBigUInt64BE(BigInt(op), 8);
                assert.throws(
                    () => decodeResponse(b, { protocol: 35, op }),
                    notCarried(run.fields[0]),
                    `${name} answered without ${run.fields[0]}`,
                );
            }
        }
    }
}
{
    // Only a refused operation 86 names a file: one more than its index in the request.
    const opened = fixture();
    opened.writeBigUInt64BE(86n, 8);
    opened.writeBigUInt64BE(3n, 5 * 8);
    opened.writeBigUInt64BE(2n, 204 * 8);
    assert.equal(decodeResponse(opened, { protocol: 35, op: 86 }).refusedFile, 1);
    opened.writeBigUInt64BE(0n, 204 * 8);
    assert.equal(decodeResponse(opened, { protocol: 35, op: 86 }).refusedFile, null);
    for (const [status, op] of [
        [0n, 86],
        [3n, 1],
    ]) {
        const bad = fixture();
        bad.writeBigUInt64BE(BigInt(op), 8);
        bad.writeBigUInt64BE(status, 5 * 8);
        bad.writeBigUInt64BE(1n, 204 * 8);
        assert.throws(() => decodeResponse(bad, { protocol: 35, op }), /refused file/);
    }
}
{
    // Word 205 names the reason for a refusal in the order of the native edit reasons.
    const refused = fixture();
    refused.writeBigUInt64BE(3n, 8);
    refused.writeBigUInt64BE(1n, 5 * 8);
    const names = ['cell-boundary', 'profile', 'source', 'caption', 'problem'].concat(
        ['no-cell', 'one-cell', 'across', 'problem', 'number', 'columns', 'last-row'].map(
            (name) => `table-${name}`,
        ),
        'table-last-column',
        'heading-named',
        'link-none',
        'link-target',
        'link-place',
        'link-comment',
        'insert-place',
        'insert-source',
        'heading-none',
        'heading-top',
        'heading-bottom',
        'level-none',
        'level-outermost',
        'level-first',
        'level-deep',
        'element-none',
        'code-text',
        'code-lines',
        'reference-caret',
        'reference-outside',
        'reference-target',
    );
    for (const [index, name] of names.entries()) {
        refused.writeBigUInt64BE(BigInt(index + 1), 205 * 8);
        assert.equal(decodeResponse(refused, { protocol: 35, op: 3 }).editRefusal, name);
    }
    refused.writeBigUInt64BE(0n, 205 * 8);
    assert.equal(decodeResponse(refused, { protocol: 35, op: 3 }).editRefusal, null);
    for (const [status, value] of [
        [0n, 1n],
        [1n, BigInt(names.length + 1)],
    ]) {
        const bad = fixture();
        bad.writeBigUInt64BE(3n, 8);
        bad.writeBigUInt64BE(status, 5 * 8);
        bad.writeBigUInt64BE(value, 205 * 8);
        assert.throws(() => decodeResponse(bad, { protocol: 35, op: 3 }), /edit refusal/);
    }
}
assert.throws(() => {
    const bad = fixture();
    bad.writeBigUInt64BE(1n, 215 * 8);
    decode(bad);
}, /scope/);
console.log(
    'PASS independent scoped settings wire: effective scope, mixed masks, range and operation refusal',
);
// Word 243 frames the JSON a query answers with; only such an operation, here the outline's, may
// carry those trailing bytes.
const jsonResponse = (op, status = 0n, text = '{"entries":[]}') => {
    const payload = Buffer.from(text);
    const b = Buffer.alloc(2040 + payload.length);
    b.writeBigUInt64BE(35n, 0);
    b.writeBigUInt64BE(BigInt(op), 8);
    b.writeBigUInt64BE(status, 5 * 8);
    b.writeBigUInt64BE(BigInt(payload.length), 243 * 8);
    payload.copy(b, 2040);
    return b;
};
assert.equal(decodeResponse(jsonResponse(70), { protocol: 35, op: 70 }).json, '{"entries":[]}');
assert.throws(
    () => decodeResponse(jsonResponse(2), { protocol: 35, op: 2 }),
    /Contradictory|for its operation/,
);
assert.throws(
    () => decodeResponse(jsonResponse(70, 1n), { protocol: 35, op: 70 }),
    /Contradictory|for its operation/,
);
assert.throws(
    () => decodeResponse(jsonResponse(70, 0n, ''), { protocol: 35, op: 70 }),
    /Contradictory|for its operation/,
);
console.log('PASS independent JSON answer wire: framing and operation refusal');

// The Outline names the page, frame, paginate or story a reference or link names; else none.
{
    const state = {
        pages: [{ id: 'map' }],
        frames: [{ id: 'key' }],
        flows: [{ id: 'guide' }],
        stories: [{ id: 'key-text' }],
    };
    assert.equal(elementTarget(state, 'map'), 'page map');
    assert.equal(elementTarget(state, 'key'), 'frame key');
    assert.equal(elementTarget(state, 'guide'), 'text flow guide');
    assert.equal(elementTarget(state, 'key-text'), 'story key-text');
    assert.equal(elementTarget(state, 'nowhere'), null);
    assert.equal(elementTarget(null, 'map'), null);
}
