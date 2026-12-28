import { VERSION, RESPONSE_HEADER, OP, FIELD } from '../apps/editor/host/protocol_constants.mjs';
import assert from 'node:assert/strict';
import {
    sections,
    fullPublication,
    shell,
    sectionLimit,
    snapshotVersion,
    sectionsDelta,
    resolveSections,
    sectionRootInput,
    pageStates,
} from '../apps/editor/host/sections.mjs';
import { createHash } from 'node:crypto';
import { ProtocolWorker } from '../apps/editor/host/protocol_stream.mjs';
import {
    decodePublicationSections,
    loadPublication,
    verifiedUnits,
} from '../apps/editor/src/publication.ts';
import {
    applySectionsDelta,
    sectionBytes,
    sectionSlice,
} from '../apps/editor/src/section_bytes.ts';
const body = '<header>Current</header><main>æ</main>',
    snapshot = '{"version":1,"packet":null}',
    prefix = '<!doctype html><style></style>',
    between = '<script type="application/json" id="snapshot">',
    suffix = '</script><script>void 0;</script></html>',
    html = prefix + body + between + snapshot.replace('null', '"//8="') + suffix;
// One independent directory entry per [kind, length] unit.
const directoryBytes = (units) => {
    const out = Buffer.alloc(units.length * 16);
    units.forEach(([kind, length], i) => {
        out.writeBigUInt64BE(BigInt(kind), i * 16);
        out.writeBigUInt64BE(BigInt(length), i * 16 + 8);
    });
    return out;
};
// A page table (PUBLISHING "Update transport") of runs, each [pages, state]: by default one run
// of `pages` pages in `state`.
const pageRunBytes = (runs, count = runs.reduce((n, [pages]) => n + pages, 0)) => {
    const table = Buffer.alloc(16 + 16 * runs.length);
    table.writeBigUInt64BE(BigInt(count), 0);
    table.writeBigUInt64BE(BigInt(runs.length), 8);
    runs.forEach(([pages, state], i) => {
        table.writeBigUInt64BE(BigInt(pages), 16 + i * 16);
        table.writeBigUInt64BE(BigInt(state), 24 + i * 16);
    });
    return table;
};
const pageTableBytes = (pages = 1, state = 1) => pageRunBytes([[pages, state]]);
// Sections laid out without a page table, given one: its bytes before the directory and its
// entry, the last.
const withPages = (sections, table = pageTableBytes()) => {
    const directory = Number(sections.readBigUInt64BE(40)),
        out = Buffer.concat([
            sections.subarray(0, sections.length - directory),
            table,
            sections.subarray(sections.length - directory),
            directoryBytes([[4, table.length]]),
        ]);
    out.write('LITRYNU3');
    out.writeBigUInt64BE(BigInt(directory + 16), 40);
    return out;
};
const envelope = () => withPages(envelopeBare());
function envelopeBare() {
    const head = Buffer.alloc(48),
        directory = directoryBytes([
            [0, Buffer.byteLength(body)],
            [0, Buffer.byteLength(snapshot)],
            [2, 2],
        ]);
    head.write('LITRYNU3');
    [
        Buffer.byteLength(body),
        Buffer.byteLength(snapshot),
        2,
        Buffer.byteLength(html),
        directory.length,
    ].forEach((n, i) => head.writeBigUInt64BE(BigInt(n), 8 + i * 8));
    return Buffer.concat([
        head,
        Buffer.from(body),
        Buffer.from(snapshot),
        Buffer.from([255, 255]),
        directory,
    ]);
}
const bytes = envelope();
assert.equal(fullPublication(bytes, shell(html)), html);
assert.equal(sections(bytes).body.toString(), body);
assert.deepEqual(decodePublicationSections(new Uint8Array(bytes)), {
    version: 1,
    pages: { states: new Uint8Array([1]) },
    body,
    snapshot,
    packetLength: 2,
    packet: new Uint8Array([255, 255]),
    completeBytes: Buffer.byteLength(html),
    sections: sectionBytes(new Uint8Array(bytes)),
});
// The page table: exact pages, whose generated fields alone may be pending, and pending pages, which
// may be blank, read on both sides; a state bit it does not define, generated fields pending on a
// pending page, a blank page in any other state, a count that disagrees with the table, or a table
// that is not the last unit refuse.
{
    const states = (table) =>
        decodePublicationSections(new Uint8Array(withPages(envelopeBare(), table))).pages.states;
    assert.deepEqual([...states(pageTableBytes(3, 0))], [0, 0, 0]);
    assert.deepEqual([...states(pageTableBytes(2, 3))], [3, 3]);
    assert.deepEqual([...states(pageTableBytes(2, 4))], [4, 4]);
    const mixed = pageRunBytes([
        [2, 1],
        [3, 0],
        [1, 4],
    ]);
    assert.deepEqual([...states(mixed)], [1, 1, 0, 0, 0, 4]);
    assert.deepEqual([...pageStates(mixed)], [1, 1, 0, 0, 0, 4]);
    for (const [table, label] of [
        [pageTableBytes(1, 8), 'an undefined state bit'],
        [pageTableBytes(1, 5), 'a blank page that is exact'],
        [pageTableBytes(1, 6), 'a blank page whose generated fields are pending'],
        [pageTableBytes(1, 2), 'generated fields pending on a pending page'],
        [
            (() => {
                const t = pageTableBytes(2);
                t.writeBigUInt64BE(3n, 0);
                return t;
            })(),
            'a count past the table',
        ],
        [pageRunBytes([[2, 1]], 1), 'a run past the count'],
        [
            pageRunBytes([
                [1, 1],
                [0, 0],
            ]),
            'an empty run',
        ],
        [
            pageRunBytes([
                [1, 1],
                [1, 1],
            ]),
            'a run repeating the state before it',
        ],
        [
            (() => {
                const t = pageTableBytes(2);
                t.writeBigUInt64BE(2n, 8);
                return t;
            })(),
            'a run count past the table',
        ],
    ]) {
        const bytes = withPages(envelopeBare(), table);
        assert.throws(() => decodePublicationSections(new Uint8Array(bytes)), /native/, label);
        // The host checks the runs; the page reads the state words too.
        if (!/^(an undefined|a blank|generated)/.test(label))
            assert.throws(() => sections(bytes), /native/, label);
    }
    // The page table's entry moved before the packet's: the host refuses the directory.
    const moved = withPages(envelopeBare()),
        directory = Number(moved.readBigUInt64BE(40)),
        at = moved.length - directory;
    const last = Buffer.from(moved.subarray(moved.length - 16)),
        packet = Buffer.from(moved.subarray(moved.length - 32, moved.length - 16));
    last.copy(moved, moved.length - 32);
    packet.copy(moved, moved.length - 16);
    assert(at > 0);
    assert.throws(() => resolveSections(moved, null), /native/);
}
// Decoding by directory unit equals whole decoding, and when the units arrived whole, a unit equal
// to one of the base's takes its text by key.
{
    const { units } = await verifiedUnits(sectionBytes(new Uint8Array(bytes)));
    const first = decodePublicationSections(new Uint8Array(bytes), units);
    assert.equal(first.body, body);
    assert.equal(first.snapshotParts.map((p) => p.text).join(''), snapshot);
    assert.deepEqual(
        first.packetUnits.map((u) => [...u.bytes]),
        [[255, 255]],
    );
    const zeroed = new Uint8Array(bytes);
    zeroed.fill(32, 48, 48 + Buffer.byteLength(body));
    const again = await verifiedUnits(sectionBytes(new Uint8Array(bytes)));
    assert.equal(decodePublicationSections(zeroed, again.units, first.units).body, body);
}
// An empty unit shares its start with the next one, so its kind says whose it is: an empty
// snapshot unit ending its section is not the packet's, and the packet's empty components unit
// (a publication without components) stays in packetUnits, which mirror the packet's layout.
{
    const units = [
        [0, Buffer.byteLength(body)],
        [1, 0],
        [3, Buffer.byteLength(snapshot)],
        [3, 0],
        [2, 1],
        [2, 0],
        [2, 1],
    ];
    const head = Buffer.alloc(48),
        directory = directoryBytes(units);
    head.write('LITRYNU3');
    [
        Buffer.byteLength(body),
        Buffer.byteLength(snapshot),
        2,
        Buffer.byteLength(html),
        directory.length,
    ].forEach((n, i) => head.writeBigUInt64BE(BigInt(n), 8 + i * 8));
    const sparse = withPages(
        Buffer.concat([
            head,
            Buffer.from(body),
            Buffer.from(snapshot),
            Buffer.from([255, 254]),
            directory,
        ]),
    );
    const verified = await verifiedUnits(sectionBytes(new Uint8Array(sparse)));
    const decoded = decodePublicationSections(new Uint8Array(sparse), verified.units);
    assert.equal(decoded.body, body);
    assert.equal(decoded.snapshotParts.map((p) => p.text).join(''), snapshot);
    // The snapshot's nonempty units, each marked by its directory kind as a producer unit (3).
    assert.deepEqual(
        decoded.snapshotParts.map((p) => p.unit),
        [true],
    );
    assert.deepEqual(
        decoded.packetUnits.map((u) => [u.key.length, u.bytes.length]),
        [
            [32, 1],
            [0, 0],
            [32, 1],
        ],
    );
    assert.notEqual(decoded.packetUnits[0].key, decoded.packetUnits[2].key);
}
for (const change of [
    (b) => (b[0] = 0),
    (b) => (b[0] |= 128),
    (b) => b.writeBigUInt64BE(0n, 8),
    (b) => b.writeBigUInt64BE(1n << 63n, 8),
    (b) => b.writeBigUInt64BE(BigInt(sectionLimit), 32),
    (b) => b.writeBigUInt64BE(0n, 32),
    (b) => b.writeBigUInt64BE(999n, 16),
]) {
    const bad = envelope();
    change(bad);
    assert.throws(() => sections(bad));
    assert.throws(() => decodePublicationSections(bad));
}
for (let i = 0; i < bytes.length; i++) {
    assert.throws(() => sections(bytes.subarray(0, i)));
    assert.throws(() => decodePublicationSections(bytes.subarray(0, i)));
}
assert.throws(() => fullPublication(bytes, { ...shell(html), prefix: Buffer.from('wrong') }));
const bad = envelope();
bad[48] = 255;
assert.throws(() => decodePublicationSections(bad));
console.log(
    'PASS native section lengths, complete cap, UTF-8, truncation and exact full reconstruction',
);

for (const version of [2, 3, 6]) {
    const changed = html.replace('{"version":1,', `{"version":${version},`);
    assert.equal(snapshotVersion(changed), version);
    const update = envelope(),
        token = Buffer.from(`{"version":${version},`);
    token.copy(update, 48 + Buffer.byteLength(body));
    assert.equal(snapshotVersion(undefined, update), version);
}
assert.throws(() => snapshotVersion(html), /Unsupported native snapshot/);
assert.throws(() => snapshotVersion('<header>no data'), /Missing native snapshot/);
console.log('PASS native snapshot view version for full and sections artifacts');

// Page-reference deltas: identical page paint is copied from the base, everything
// else is literal, and the rebuilt bytes equal the complete current sections.
{
    const page = (n, paint) =>
        `<section data-page="${n}" data-resource="1"><svg class="page" width="1">${paint}</svg></section>`;
    const artifact = (pages) => {
        const units = [],
            opening = '<header>x</header><main><article id="document">';
        let text = opening;
        pages.forEach((p, i) => {
            const whole = page(i, p),
                start = whole.indexOf('<svg'),
                end = whole.indexOf('</svg>') + 6;
            units.push([0, (units.length ? 0 : opening.length) + start], [1, end - start]);
            if (units.length > 2) units[units.length - 2][1] += '</section>'.length;
            text += whole;
        });
        text += '</article></main>';
        units.push([0, '</section></article></main>'.length]);
        const b = Buffer.from(text);
        const s = Buffer.from('{"version":1,"packet":null}'),
            head = Buffer.alloc(48);
        units.push([0, s.length], [2, 2]);
        const directory = directoryBytes(units);
        head.write('LITRYNU3');
        [b.length, s.length, 2, b.length + s.length + 2, directory.length].forEach((n, i) =>
            head.writeBigUInt64BE(BigInt(n), 8 + i * 8),
        );
        return withPages(Buffer.concat([head, b, s, Buffer.from([255, 255]), directory]));
    };
    const base = artifact(['A'.repeat(500), 'B'.repeat(500), 'C'.repeat(500)]),
        next = artifact(['A'.repeat(500), 'b'.repeat(500), 'C'.repeat(500), 'D']);
    const delta = sectionsDelta(base, '7', next);
    assert(delta.bytes.length < next.length && delta.copied > 1000);
    const whole = (s) => Buffer.from(sectionSlice(s, 0, s.length));
    const baseView = new Uint8Array(base.buffer, base.byteOffset, base.length);
    const rebuilt = applySectionsDelta(
        { publication: '7', sections: sectionBytes(baseView) },
        delta.bytes,
        next.length,
    );
    assert(whole(rebuilt.sections).equals(next) && rebuilt.reused === delta.copied);
    // The copied units are views of the base's buffer, the rest of the payload's: nothing is
    // rebuilt as one buffer.
    assert(
        rebuilt.sections.parts.some((p) => p.bytes.buffer === base.buffer) &&
            rebuilt.sections.parts.some((p) => p.bytes.buffer === delta.bytes.buffer),
    );
    // Units copied in order from one base view stay one view: the views grow with the changed
    // ranges, not with the units.
    const units = (paints, packets) => {
        const list = [[0, '<b>'], ...paints.map((p) => [1, p]), [0, '</b>']],
            b = Buffer.from(list.map((u) => u[1]).join('')),
            s = Buffer.from('{"version":1,"packet":null}'),
            k = Buffer.from(packets.join('')),
            directory = directoryBytes([
                ...list.map(([kind, text]) => [kind, text.length]),
                [0, s.length],
                ...packets.map((p) => [2, p.length]),
            ]),
            head = Buffer.alloc(48);
        head.write('LITRYNU3');
        [b.length, s.length, k.length, b.length + s.length + k.length, directory.length].forEach(
            (n, i) => head.writeBigUInt64BE(BigInt(n), 8 + i * 8),
        );
        return withPages(Buffer.concat([head, b, s, k, directory]));
    };
    const runs = units(['A'.repeat(300), 'B'.repeat(300)], ['P'.repeat(200), 'Q'.repeat(200)]),
        rerun = units(['A'.repeat(300), 'B'.repeat(300)], ['P'.repeat(200), 'q'.repeat(200)]),
        runsView = new Uint8Array(runs),
        merged = applySectionsDelta(
            { publication: '7', sections: sectionBytes(runsView) },
            sectionsDelta(runs, '7', rerun).bytes,
            rerun.length,
        ),
        views = merged.sections.parts;
    // Consecutive unchanged units are one copy: literal '<b>', copy A and B, literal '</b>' and
    // the snapshot, copy P, literal q, copy the page table, literal the directory.
    assert.equal(sectionsDelta(runs, '7', rerun).bytes.readBigUInt64BE(24), 7n);
    assert(
        whole(merged.sections).equals(rerun) &&
            merged.copies.length === 3 &&
            views.filter((p) => p.bytes.buffer === runsView.buffer).length === 3,
    );
    // Views of views: the rebuilt sections are the next delta's base.
    const third = artifact(['A'.repeat(500), 'b'.repeat(500), 'c'.repeat(500), 'D']),
        again = sectionsDelta(next, '8', third),
        chained = applySectionsDelta(
            { publication: '8', sections: rebuilt.sections },
            again.bytes,
            third.length,
        );
    assert(whole(chained.sections).equals(third) && chained.reused === again.copied);
    // A copied run across several of the base's views stays those views: no byte of the base is
    // copied, whatever the run spans.
    const buffers = new Set(rebuilt.sections.parts.map((p) => p.bytes.buffer));
    assert(
        chained.sections.parts.every(
            (p) => buffers.has(p.bytes.buffer) || p.bytes.buffer === again.bytes.buffer,
        ),
    );
    {
        const spread = {
            length: rerun.length,
            parts: [0, 100, 250, rerun.length].slice(0, -1).map((at, i, all) => ({
                at,
                bytes: new Uint8Array(rerun.subarray(at, [100, 250, rerun.length][i])),
            })),
        };
        const payload = sectionsDelta(rerun, '7', rerun).bytes,
            across = applySectionsDelta(
                { publication: '7', sections: spread },
                payload,
                rerun.length,
            );
        assert(whole(across.sections).equals(rerun));
        const held = new Set(across.sections.parts.map((p) => p.bytes.buffer));
        assert(
            spread.parts.every((p) => held.has(p.bytes.buffer)) &&
                [...held].every(
                    (b) => b === payload.buffer || spread.parts.some((p) => p.bytes.buffer === b),
                ),
        );
    }
    // Past twice the sections held, only views of buffers mostly unused are moved, into one buffer;
    // the buffer the rest are views of stays.
    {
        const big = new Uint8Array(rerun),
            small = Array.from({ length: 4 }, (_, i) => {
                const b = new Uint8Array(1 << 20);
                b.set(rerun.subarray(100 + i * 10, 110 + i * 10));
                return b.subarray(0, 10);
            });
        const sparse = {
            length: rerun.length,
            parts: [
                { at: 0, bytes: big.subarray(0, 100) },
                ...small.map((bytes, i) => ({ at: 100 + i * 10, bytes })),
                { at: 140, bytes: big.subarray(140) },
            ],
        };
        const packed = applySectionsDelta(
            { publication: '7', sections: sparse },
            sectionsDelta(rerun, '7', rerun).bytes,
            rerun.length,
        );
        assert(whole(packed.sections).equals(rerun));
        const kept = new Set(packed.sections.parts.map((p) => p.bytes.buffer));
        assert(kept.has(big.buffer) && small.every((b) => !kept.has(b.buffer)));
    }
    // A range across views is copied whole.
    const cut = rebuilt.sections.parts[1].at;
    assert(
        Buffer.from(sectionSlice(rebuilt.sections, cut - 3, cut + 3)).equals(
            next.subarray(cut - 3, cut + 3),
        ),
    );
    for (const [baseBytes, publication, bytes, length] of [
        [base, '8', delta.bytes, next.length],
        [base, '7', delta.bytes, next.length + 1],
        [base.subarray(0, 100), '7', delta.bytes, next.length],
        [base, '7', delta.bytes.subarray(0, delta.bytes.length - 1), next.length],
        [base, '7', Buffer.concat([delta.bytes, Buffer.from([0])]), next.length],
    ])
        assert.throws(() =>
            applySectionsDelta(
                { publication, sections: sectionBytes(new Uint8Array(baseBytes)) },
                bytes,
                length,
            ),
        );
    // Verification and decoding by run: a unit a delta copied keeps the base's digest, key and
    // decoded unit (the same object: nothing of it is hashed, decoded or allocated again), and the
    // units equal a cold verification and decoding of the complete sections.
    {
        const cold = async (bytes) => {
            const v = await verifiedUnits(sectionBytes(new Uint8Array(bytes)));
            return { ...v, decoded: decodePublicationSections(new Uint8Array(bytes), v.units) };
        };
        const first = await cold(runs),
            changed = applySectionsDelta(
                { publication: '7', sections: first.decoded.sections },
                sectionsDelta(runs, '7', rerun).bytes,
                rerun.length,
            );
        for (const views of [true, false]) {
            const v = await verifiedUnits(changed.sections, changed.copies, first.units),
                d = decodePublicationSections(changed.sections, v.units, first.units, views),
                oracle = await cold(rerun);
            assert(Buffer.from(v.root).equals(Buffer.from(oracle.root)));
            assert.deepEqual(v.units.keys, oracle.units.keys);
            assert.deepEqual([...v.units.starts], [...oracle.units.starts]);
            assert.equal(d.body, oracle.decoded.body);
            assert.deepEqual(d.snapshotParts, oracle.decoded.snapshotParts);
            assert.deepEqual(
                d.packetUnits.map((u) => [u.key, [...u.bytes]]),
                oracle.decoded.packetUnits.map((u) => [u.key, [...u.bytes]]),
            );
            // Copied: A, B, P and the page table; '<b>', '</b>' and the snapshot are literal, and
            // q arrived.
            assert.deepEqual([...v.units.from], [-1, 1, 2, -1, -1, 5, -1, 7]);
            assert.deepEqual(d.pages, oracle.decoded.pages);
            assert.equal(v.units.arrived, 3 + 4 + 27 + 200);
            assert.deepEqual(
                d.bodyUnits.map((u, i) => u === first.decoded.bodyUnits[i]),
                [false, true, true, false],
            );
            // A packet unit is a view of the sections: the base's only while its views are theirs.
            assert.equal(d.packetUnits[0] === first.decoded.packetUnits[0], views);
            assert.notEqual(d.packetUnits[1], first.decoded.packetUnits[1]);
        }
        // A copy that does not cover a base unit whole, or a base unit of another length, is
        // hashed as it arrived, and the digest stays exact.
        const shifted = units(
                ['A'.repeat(300), 'B'.repeat(299)],
                ['P'.repeat(200), 'Q'.repeat(200)],
            ),
            moved = applySectionsDelta(
                { publication: '7', sections: first.decoded.sections },
                sectionsDelta(runs, '7', shifted).bytes,
                shifted.length,
            ),
            v = await verifiedUnits(moved.sections, moved.copies, first.units),
            oracle = await cold(shifted);
        assert(Buffer.from(v.root).equals(Buffer.from(oracle.root)));
        assert.equal(v.units.from[2], -1);

        // A byte run only proves the entries covered by the matching directory
        // run. Change lengths, shift the common suffix and keep empty entries.
        const paints = Array.from({ length: 128 }, (_, i) =>
            i % 11 === 5 ? '' : String(i).padEnd(130 + i, '.'),
        );
        const original = units(paints, ['K'.repeat(280)]);
        const held = await cold(original);
        for (const edit of [['z'.repeat(paints[29].length)], ['inserted', 'and another'], []]) {
            const changed = units(
                [...paints.slice(0, 29), ...edit, ...paints.slice(30)],
                ['K'.repeat(280)],
            );
            const delta = applySectionsDelta(
                { publication: '7', sections: held.decoded.sections },
                sectionsDelta(original, '7', changed).bytes,
                changed.length,
            );
            const checked = await verifiedUnits(delta.sections, delta.copies, held.units);
            const fresh = await cold(changed);
            assert(checked.units.sharedEntries > 80);
            assert.deepEqual(checked.root, fresh.root);
            for (const column of ['starts', 'kinds', 'keys'])
                assert.deepEqual(checked.units[column], fresh.units[column]);
            assert.equal(
                decodePublicationSections(delta.sections, checked.units, held.units).body,
                fresh.decoded.body,
            );
        }
        // Literal bytes cut the copied interval in the middle of a unit. A
        // matching directory must never extend the proof through those bytes.
        const { starts, count } = held.units,
            end = starts[count],
            cut = starts[60] + 3;
        const split = Buffer.from(original);
        split[cut] ^= 1;
        const check = await verifiedUnits(
            sectionBytes(split),
            [
                [48, 48, cut - 48],
                [cut + 1, cut + 1, end - cut - 1],
                [end, end, original.length - end],
            ],
            held.units,
        );
        assert.equal(check.units.from[60], -1);
        assert(check.units.sharedEntries > 100);
        assert.deepEqual(check.root, (await cold(split)).root);
        // A copied directory prefix ends inside a changed length. The
        // unproved entry must still be checked for overflow.
        const bad = Buffer.from(original);
        const invalid = end + 48 * 16 + 8;
        bad[invalid] = 255;
        await assert.rejects(
            verifiedUnits(
                sectionBytes(bad),
                [
                    [48, 48, end - 48],
                    [end, end, invalid - end],
                ],
                held.units,
            ),
            /Invalid native directory/,
        );
    }
    console.log('PASS page-reference section deltas: exact rebuild and refusal of wrong bases');
}
{
    // A worker's LITRYNR1 response refers to units of its last sections: resolved to the complete
    // sections, then the host's delta to a browser holding the last ones, then rebuilt.
    const hash = (b) => createHash('sha256').update(b).digest();
    // Sections of [kind, bytes] units: a body of paint, a snapshot, packet units.
    const complete = (units) => {
        const split = units.findIndex((u) => u[2] === 'snapshot'),
            body = Buffer.concat(units.slice(0, split).map((u) => u[1])),
            snap = units[split][1],
            packet = Buffer.concat(units.filter((u) => u[0] === 2).map((u) => u[1])),
            table = Buffer.concat(units.filter((u) => u[0] === 4).map((u) => u[1])),
            directory = directoryBytes(units.map(([kind, bytes]) => [kind, bytes.length])),
            head = Buffer.alloc(48);
        head.write('LITRYNU3');
        const lengths = [body.length, snap.length, packet.length];
        [...lengths, lengths[0] + lengths[1] + lengths[2], directory.length].forEach((n, i) =>
            head.writeBigUInt64BE(BigInt(n), 8 + i * 8),
        );
        return Buffer.concat([head, body, snap, packet, table, directory]);
    };
    // The same sections as a reference response: refer[i] is 1 + the earlier unit unit i equals.
    // Units referring to consecutive earlier units are one run: 1 + its first unit, the run kind
    // 0xFFFF and its unit count; the header holds the wire directory's length.
    const runEntry = (first, count) => {
        const e = Buffer.alloc(16);
        e.writeUIntBE(first, 0, 6);
        e.writeUInt16BE(0xffff, 6);
        e.writeBigUInt64BE(BigInt(count), 8);
        return e;
    };
    const wire = (units, refer) => {
        const whole = complete(units),
            head = Buffer.from(whole.subarray(0, 48)),
            entries = [];
        head.write('LITRYNR1');
        for (let i = 0; i < units.length; ) {
            if (!refer[i]) {
                entries.push(directoryBytes([[units[i][0], units[i][1].length]]));
                ++i;
                continue;
            }
            let n = 1;
            while (i + n < units.length && refer[i + n] === refer[i] + n) ++n;
            entries.push(runEntry(refer[i], n));
            i += n;
        }
        const directory = Buffer.concat(entries);
        head.writeBigUInt64BE(BigInt(directory.length), 40);
        return Buffer.concat([
            head,
            ...units.filter((u, i) => !refer[i]).map((u) => u[1]),
            directory,
        ]);
    };
    // A wire of literal bytes and one directory entry: refused unless the entry is a run inside
    // the last sections.
    const lone = (entry) => {
        const head = Buffer.alloc(48);
        head.write('LITRYNR1');
        head.writeBigUInt64BE(16n, 40);
        return Buffer.concat([head, entry]);
    };
    const paints = (tag, size) =>
        Array.from({ length: 300 }, (_, i) => [1, Buffer.from(`${tag(i)}`.padEnd(size, '.'))]);
    const packets = (tag, size) =>
        Array.from({ length: 300 }, (_, i) => [2, Buffer.from(`${tag(i)}`.padEnd(size, ':'))]);
    const layout = (p, k) => [
        [0, Buffer.from('<b>')],
        ...p,
        [0, Buffer.from('{"s":1}'), 'snapshot'],
        ...k,
        [4, pageTableBytes()],
    ];
    const units0 = layout(
            paints((i) => `A${i}`, 40),
            packets((i) => `P${i}`, 40),
        ),
        units1 = units0.map((u, i) =>
            i === 20 || i === 310 ? [u[0], Buffer.from(String(u[1]).replace(/^./, 'X')), u[2]] : u,
        );
    const r0 = resolveSections(complete(units0), null, hash);
    const refer1 = units1.map((u, i) => (u[1] === units0[i][1] && u[0] ? i + 1 : 0));
    const r1 = resolveSections(wire(units1, refer1), r0, hash);
    assert(
        Buffer.from(r1.view.buffer()).equals(complete(units1)),
        'resolved sections are complete',
    );
    assert(
        r1.units.filter((u) => u.referenced).length === 599 &&
            r1.units[1].from === 1 &&
            r1.against === r0,
    );
    // Its digests, the root's input, equal those of the complete sections resolved alone.
    const alone = resolveSections(complete(units1), null, hash);
    {
        const response = (bytes) => {
            const frame = Buffer.alloc(4 + RESPONSE_HEADER + bytes.length);
            frame.writeUInt32BE(frame.length - 4);
            frame.writeBigUInt64BE(BigInt(VERSION), 4 + 8 * FIELD.version);
            frame.writeBigUInt64BE(BigInt(OP.prepare_sections), 4 + 8 * FIELD.operation);
            frame.writeBigUInt64BE(BigInt(bytes.length), 4 + 8 * FIELD.paint_length);
            bytes.copy(frame, 4 + RESPONSE_HEADER);
            return frame;
        };
        const make = () =>
            new ProtocolWorker(
                () => {},
                () => {},
                undefined,
                hash,
            );
        const worker = make();
        for (const [bytes, expected] of [
            [complete(units0), r0],
            [wire(units1, refer1), alone],
        ]) {
            const request = worker.request(OP.prepare_sections, 17, 9, 8);
            const frame = response(bytes);
            worker.receive(frame.subarray(0, 7));
            worker.receive(frame.subarray(7));
            assert.throws(() => worker.request(OP.prepare_sections, 17, 9, 8), /unavailable/);
            const reply = await request;
            assert.equal(reply.sectionRoot, hash(expected.rootInput()).toString('hex'));
            assert.deepEqual(reply.sections, expected.view.buffer());
        }
        worker.close();
        for (const close of [true, false]) {
            const interrupted = make();
            const request = interrupted.request(OP.prepare_sections, 17, 9, 8);
            interrupted.receive(response(complete(units0)));
            if (close) interrupted.close();
            else interrupted.receive(Buffer.of(0));
            await assert.rejects(request, close ? /closed/ : /Unexpected/);
            assert.equal(interrupted.pending, null);
        }
    }
    assert(r1.digests.equals(alone.digests) && r1.rootInput().equals(alone.rootInput()));
    assert.deepEqual([...r1.starts], [...alone.starts]);
    // Four runs, cut by the two changed units and the literal snapshot, and four literal units.
    assert.equal(wire(units1, refer1).readBigUInt64BE(40), 8n * 16n);
    const refused = (entry, label) =>
        assert.throws(() => resolveSections(lone(entry), r0, hash), /Invalid native/, label);
    refused(runEntry(1, 2n ** 64n - 1n), 'a count above the last sections');
    refused(runEntry(1, 2n ** 53n + 1n), 'a count past exact numbers');
    refused(runEntry(r0.units.length, 2), 'a run past the last sections');
    refused(runEntry(1, 0), 'an empty run');
    refused(runEntry(0, 1), 'a run without a first unit');
    const single = runEntry(2, 1);
    single.writeUInt16BE(1, 6);
    refused(single, 'a reference to one unit by its kind');
    // Consecutive references are one copy, and so are the directory's unchanged entries.
    const delta = sectionsDelta(r0.view, '1', r1.view, {
        baseSections: r0,
        currentSections: r1,
    });
    assert(delta.bytes.readBigUInt64BE(24) <= 12n, `${delta.bytes.readBigUInt64BE(24)} operations`);
    assert(delta.bytes.length < 1200, `${delta.bytes.length} delta bytes`);
    const base = sectionBytes(new Uint8Array(r0.view.buffer()));
    const rebuilt = applySectionsDelta(
        { publication: '1', sections: base },
        delta.bytes,
        r1.view.length,
    );
    assert(
        Buffer.from(sectionSlice(rebuilt.sections, 0, rebuilt.sections.length)).equals(
            complete(units1),
        ),
    );
    // Resolved against another base, the delta finds the same units by digest.
    const byDigest = sectionsDelta(r0.view, '1', r1.view, {
        baseSections: r0,
        currentSections: alone,
    });
    assert(byDigest.copied >= delta.copied - 16, `${byDigest.copied} bytes copied`);
    assert(
        Buffer.from(
            sectionSlice(
                applySectionsDelta(
                    { publication: '1', sections: base },
                    byDigest.bytes,
                    r1.view.length,
                ).sections,
                0,
                r1.view.length,
            ),
        ).equals(complete(units1)),
    );
    // A newer reference clears the link of the sections it refers to: no chain of publications.
    const r2 = resolveSections(
        wire(
            units1,
            units1.map((u, i) => (u[0] ? i + 1 : 0)),
        ),
        r1,
        hash,
    );
    assert(r1.against === null && r2.against === r1 && r2.units[1].from === 1);
    // Over 1 MB sent without references (equal to the base's units) is still found by digest.
    const big0 = layout(
            paints((i) => `A${i}`, 40),
            packets((i) => `Q${i}`, 4000),
        ),
        b0 = resolveSections(complete(big0), null, hash),
        b1 = resolveSections(
            wire(
                big0,
                big0.map((u, i) => (i === 1 ? 2 : 0)),
            ),
            b0,
            hash,
        ),
        bigDelta = sectionsDelta(b0.view, '1', b1.view, {
            baseSections: b0,
            currentSections: b1,
        });
    assert(bigDelta.copied > 1000000 && bigDelta.bytes.length < 20000, `${bigDelta.bytes.length}`);
    console.log(
        'PASS reference responses: resolved, merged copies, directory runs, no source chains, large arrivals by digest',
    );
    // An installation cancelled while its sections drain still verifies them and offers them as
    // the next update's base, then refuses; a wrong digest offers nothing.
    const sectionsBytes = complete(units1),
        digestOf = (bytes) =>
            createHash('sha256')
                .update(
                    sectionRootInput(
                        bytes,
                        r1.units.map((u) => u.digest),
                    ),
                )
                .digest('hex'),
        url = 'http://host/doc/artifact/1/1/update.bin',
        identity = { document: 'd', revision: '2', publication: '2', generation: '1' };
    const serve = (digest, cancel) => async () => {
        cancel?.abort();
        const response = new Response(sectionsBytes, {
            headers: {
                'Content-Type': 'application/vnd.litryn.sections-v1',
                'X-Litryn-Artifact-Length': String(sectionsBytes.length),
                'X-Litryn-Artifact-Sha256': digest,
                'X-Litryn-Document': 'd',
                'X-Litryn-Revision': '2',
                'X-Litryn-Publication': '2',
                'X-Litryn-Generation': '1',
            },
        });
        Object.defineProperty(response, 'url', { value: url });
        return response;
    };
    for (const [digest, offers] of [
        [digestOf(sectionsBytes), true],
        ['0'.repeat(64), false],
    ]) {
        const cancel = new AbortController();
        let offered = null;
        await assert.rejects(
            loadPublication(
                url,
                identity,
                cancel.signal,
                serve(digest, cancel),
                undefined,
                true,
                undefined,
                (c) => (offered = c),
            ),
        );
        assert.equal(!!offered, offers);
        if (offers)
            assert(
                Buffer.from(sectionSlice(offered.sections, 0, offered.sections.length)).equals(
                    sectionsBytes,
                ) && offered.units.count > 0,
            );
    }
    console.log('PASS a cancelled installation offers its verified sections as the next base');
}
{
    // The editor's synchronous SHA-256 equals Node's on every length around the block and padding
    // boundaries and on larger random inputs.
    const { sha256 } = await import('../apps/editor/src/sha256.ts');
    const { createHash, randomBytes } = await import('node:crypto');
    assert.equal(
        Buffer.from(sha256(new Uint8Array(0))).toString('hex'),
        'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855',
    );
    const lengths = [...Array(200).keys(), 447, 448, 511, 512, 1000, 4095, 4096, 65537, 1 << 20];
    for (const n of lengths) {
        const data = randomBytes(n);
        assert.deepEqual(
            Buffer.from(sha256(new Uint8Array(data))),
            createHash('sha256').update(data).digest(),
            `length ${n}`,
        );
    }
    console.log(`PASS synchronous SHA-256 equals Node's on ${lengths.length} lengths`);
}
