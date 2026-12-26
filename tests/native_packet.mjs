// Independent bytes and malformed-envelope oracle for the production wrapper.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import vm from 'node:vm';
import { execFileSync } from 'node:child_process';
import { canonicalSvg, decodeDraw, renderedSvg } from './native_svg_oracle.mjs';
import { packetOracle, base64Packet, flatPacket } from './native_packet_oracle.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
import { inspectionAbi } from '../tools/inspection_abi.mjs';
// Literal independent markup witnesses: script strings are not paint, and a
// nested clipped image cannot truncate the containing page or its following ink.
const literalPage =
    '<svg class="page"><svg data-image="1"><image href="data:image/png;base64,AA=="/></svg><path d="M0 0L1 1"/></svg>';
assert.deepEqual(
    canonicalSvg(literalPage + '<script>const specimen="<svg>not paint</svg>";</script>'),
    [literalPage],
);
assert.deepEqual(
    canonicalSvg('<script>const specimen="<svg>not paint</svg>";</script>' + literalPage),
    [literalPage],
);
assert.deepEqual(renderedSvg('<svg/><svg><svg/></svg>'), ['<svg/>', '<svg><svg/></svg>']);
for (const broken of ['<svg>', '</svg>', '<svg></svg><script>', '<script>const x="<svg/>";'])
    assert.throws(() => renderedSvg(broken));
const good =
    '<use href="#g0" data-draw="3 0 1 2 -3 4 5 1 6 2048 1 1 0 0 1" transform="matrix(1 0 0 -1 0 0)"/>';
assert.deepEqual(decodeDraw(good).values, [
    '0',
    '1',
    '2',
    '-3',
    '4',
    '5',
    '1',
    '6',
    '2048',
    '1',
    '1',
    '0',
    '0',
    '1',
]);
for (const bad of [
    good.replace('"3 ', '"4 '),
    good.replace(' -3 ', ' -0 '),
    good.replace(' 2048 ', ' x '),
    good.replace(' 0 0 1"', ' 0 1"'),
    good.replace(' 1 2 ', ' -1 2 '),
    good.replace(' -3 ', ' -9223372036854775809 '),
    good.replace('/>', ' extra="0"/>'),
])
    assert.throws(() => decodeDraw(bad));
const source =
    (await fs.readFile('app/native_packet.js', 'utf8')) +
    '\n' +
    (await fs.readFile('app/native_geometry.js', 'utf8'));
const end = source.indexOf('// Geometry adapter');
assert(end > 0);
let allocations = 0;
const window = {};
vm.runInNewContext(source.slice(0, end), {
    window,
    atob,
    Uint8Array: new Proxy(Uint8Array, {
        construct(target, args) {
            allocations++;
            return new target(...args);
        },
    }),
});
const decode = window.litrynDecodePacket;
// The base's run of lines that has a run's very units: found in step, a page an edit put in or took
// away moving the rest alike, and a run moved far by the keys of its own unit and its last line's.
{
    const none = 0xffffffff;
    // Three units a run, its own and two lines', but for run 7, which has one line, and before
    // every other run its page's own.
    const layout = (names) => {
        const starts = [],
            ends = [],
            keys = ['identity', 'texts'];
        names.forEach((name, i) => {
            if (i % 2 === 0) keys.push(`page-of-${name}`);
            starts.push(keys.length);
            keys.push(`${name}-run`, `${name}-1`);
            if (name !== 'p7') keys.push(`${name}-2`);
            ends.push(keys.length);
        });
        return { starts, ends, keys };
    };
    const names = Array.from({ length: 300 }, (_, i) => `p${i}`),
        base = layout(names),
        taken = (now) => [...window.litrynTakenRuns(now, base)],
        was = (now) => now.map((name) => (names.includes(name) ? names.indexOf(name) : none));
    assert.deepEqual(taken(layout(names)), was(names));
    const typed = names.map((name, i) => (i === 250 ? 'new' : name));
    assert.deepEqual(taken(layout(typed)), was(typed));
    const inserted = ['first', ...names.slice(0, 20), 'x', 'y', ...names.slice(20, 100)];
    assert.deepEqual(taken(layout(inserted)), was(inserted));
    const swapped = [...names.slice(150), ...names.slice(0, 150)];
    assert.deepEqual(taken(layout(swapped)), was(swapped));
    // The same unit of a run over other lines, or over fewer, is another run.
    const other = layout(names);
    other.keys[other.starts[3] + 2] = 'p3-other';
    assert.deepEqual(
        taken(other),
        names.map((_, i) => (i === 3 ? none : i)),
    );
    const fewer = layout(names.slice(0, 2));
    fewer.keys.pop();
    --fewer.ends[1];
    assert.deepEqual(taken(fewer), [0, none]);
    assert.deepEqual([...window.litrynTakenRuns(layout([]), base)], []);
    assert.deepEqual([...window.litrynTakenRuns(layout(['p0']), layout([]))], [none]);
}
// A publication's packet is its units' bytes as they arrived, never copied.
{
    const first = Buffer.from([1, 65, 66]),
        second = Buffer.from([0, 0, 0, 67]),
        native = {
            packetEncoding: 'bytes-v1',
            packetLength: first.length + second.length,
            packet: null,
            packetUnits: [
                { key: 'a', bytes: first },
                { key: 'b', bytes: second },
            ],
        };
    const made = window.litrynDecodedPages(native);
    assert.equal(made.size, native.packetLength);
    assert.equal(made.pages[0], first);
    assert.equal(made.pages[1], second);
    assert.throws(() => window.litrynDecodedPages({ ...native, packetLength: 6 }));
    assert.equal(made.layout, null);
    assert.throws(
        () => window.litrynReaderPacket({ ...native, packet: { ...made } }),
        /Invalid native packet encoding/,
    );
    const bound = { ...native, packet: made };
    assert.equal(window.litrynReaderPacket(bound), made);
    assert.throws(() => window.litrynReaderPacket({ ...bound, packetLength: 6 }));
    for (const bad of [{ bytes: first }, { key: 'a', bytes: new Uint16Array(3) }, null]) {
        assert.throws(() =>
            window.litrynDecodedPages({ ...native, packetUnits: [bad, native.packetUnits[1]] }),
        );
    }
}
// The packet's first two units and every page's own always travel, and the units of every run of
// lines the base does not have.
{
    const head = Buffer.alloc(160);
    head.writeBigUInt64LE(3n, 64);
    // A page's own unit: its runs by how many lines each has, after `copies` copies' entries and
    // one component's.
    const page = (copies, ...runs) => {
        const at = 80 + 20 * copies + 8 * copies,
            bytes = Buffer.alloc(at + 68 * runs.length);
        [runs.length, copies, copies].forEach((n, i) => bytes.writeUInt32LE(n, 68 + 4 * i));
        runs.forEach((lines, k) => bytes.writeUInt32LE(lines, at + 68 * k + 8));
        return bytes;
    };
    const bytes = [
        head,
        Buffer.alloc(0),
        page(1, 2, 1),
        ...['run', 'x', 'y', 'run', 'a'].map((text) => Buffer.from(text)),
        page(0),
        page(0, 1),
        ...['run', 'z'].map((text) => Buffer.from(text)),
    ];
    const native = {
        packetUnits: bytes.map((bytes, i) => ({ key: String(i), bytes })),
        packetLength: bytes.reduce((sum, b) => sum + b.length, 0),
    };
    const load = () => window.litrynDecodedPages(native);
    const packet = load();
    assert.deepEqual([...packet.layout.starts], [3, 6, 10]);
    assert.deepEqual([...packet.layout.ends], [6, 8, 12]);
    assert.deepEqual(
        [...packet.layout.keys],
        bytes.map((_, i) => String(i)),
    );
    const base = {
        starts: [3, 6],
        ends: [5, 9],
        keys: ['a', 'b', 'c', '10', '11', 'd', '3', '4', '-'],
    };
    const { units, taken } = window.litrynChangedPacket(packet, base);
    assert.deepEqual([...taken], [0xffffffff, 0xffffffff, 0]);
    assert.deepEqual([...units], bytes.slice(0, 10));
    // Its middle run alone taken, what stands before it and after it travels.
    const middle = window.litrynChangedPacket(packet, { starts: [0], ends: [2], keys: ['6', '7'] });
    assert.deepEqual([...middle.taken], [0xffffffff, 0, 0xffffffff]);
    assert.deepEqual([...middle.units], [...bytes.slice(0, 6), ...bytes.slice(8)]);
    // A page's own unit that says other counts than the packet has units, or its own bytes.
    for (const [at, n] of [
        [88, 0],
        [88, 2],
        [88, 0xffffffff],
        [68, 0],
        [68, 2],
        [72, 1],
    ]) {
        const was = bytes[9].readUInt32LE(at);
        bytes[9].writeUInt32LE(n, at);
        assert.equal(load().layout, null);
        bytes[9].writeUInt32LE(was, at);
    }
    assert(load().layout);
    head.writeBigUInt64LE(0xffffffffffffffffn, 64);
    assert.equal(load().layout, null);
}
for (const length of [1, 2, 3, 127, 128, 129, 256, 65536, 16000000]) {
    const expected = Buffer.alloc(length);
    for (let i = 0; i < length; i++) expected[i] = i % 256;
    const input = base64Packet(expected);
    const bytes = new Uint8Array(expected);
    // Sections give the bytes themselves: they are the packet.
    assert.equal(decode({ ...input, packetEncoding: 'bytes-v1', packet: bytes }), bytes);
    assert.deepEqual(Buffer.from(decode(input)), expected);
    assert.deepEqual(packetOracle(input), expected);
}
for (const packet of [null, [], new Uint16Array([255, 1]), new Uint8Array([1]), 'AAA=']) {
    const before = allocations;
    assert.throws(() => decode({ packetEncoding: 'bytes-v1', packetLength: 2, packet }), /Invalid/);
    assert.equal(allocations, before);
}
const valid = base64Packet(Buffer.from([0, 0, 65, 66, 0]));
assert.deepEqual(Buffer.from(decode(valid)), Buffer.from([0, 0, 65, 66, 0]));
for (const bad of [
    null,
    {},
    { ...valid, packetEncoding: 'hex' },
    { ...valid, packetLength: 0 },
    { ...valid, packetLength: 4 },
    { ...valid, packetLength: 6 },
    { ...valid, packetLength: 16000001 },
    { ...valid, packet: 'AA' },
    { ...valid, packet: 'AA==' },
    { ...valid, packet: 'AB==' },
    { ...valid, packet: 'A===' },
    { ...valid, packet: '!!!!' },
    { ...valid, packet: 'AA\n=' },
    { ...valid, packet: 'A'.repeat(16777220) },
    { ...valid, packet: new Uint8Array([0, 0, 65, 66, 0]) },
]) {
    const before = allocations;
    assert.throws(() => decode(bad), /Invalid native packet encoding/);
    assert.equal(allocations, before, 'Malformed input must not allocate decoded storage');
}
const offsetBacking = new Uint8Array([77, 77, 0, 0, 65, 66, 0, 77]);
const offsetInput = {
    packetEncoding: 'bytes-v1',
    packetLength: 5,
    packet: offsetBacking.subarray(2, 7),
};
assert.deepEqual(Buffer.from(decode(offsetInput)), Buffer.from([0, 0, 65, 66, 0]));
assert.deepEqual([...offsetBacking], [77, 77, 0, 0, 65, 66, 0, 77]);

// Execute the real geometry owner with a controlled fresh engine. No copied
// admission/lifetime model: the fake only supplies native calls and linear memory.
async function geometryCase(kind) {
    const memory = new WebAssembly.Memory({ initial: 1, maximum: 3 }),
        events = [],
        seen = [];
    let retired = 0,
        valueReads = 0,
        mallocs = 0,
        loads = 0,
        oldHeap;
    const expected = Buffer.from([0, 0, 65, 66, 0]),
        pointer = 32;
    const engine = {
        HEAPU8: new Uint8Array(memory.buffer),
        _litryn_edit_pointer: () => 0,
        _litryn_edit_frame_pointer: () => 0,
        _litryn_edit_range: () => 0,
        _litryn_edit_cell_field: () => 0n,
        _litryn_inspection_visits: () => 0,
        _litryn_inspection_count: () => 250000,
        _litryn_inspection_value: (i) => (++valueReads, i),
        _litryn_inspection_abi_version: () => inspectionAbi() - (kind === 'abi' ? 1 : 0),
        _litryn_inspection_generation: () => 1,
        _malloc(size) {
            mallocs++;
            assert.equal(size, expected.length);
            if (kind === 'malloc-throw') throw Error('malloc fault');
            if (kind === 'malloc-refuse') return 0;
            if (kind === 'growth') {
                oldHeap = this.HEAPU8;
                memory.grow(1);
                this.HEAPU8 = new Uint8Array(memory.buffer);
                assert.equal(oldHeap.byteLength, 0);
            }
            this.HEAPU8.fill(173);
            if (kind === 'bounds') return this.HEAPU8.length - 2;
            if (kind === 'write')
                this.HEAPU8.set = () => {
                    throw Error('write fault');
                };
            return pointer;
        },
        _free(p) {
            seen.push(p);
        },
        _litryn_inspection_load(p, n) {
            loads++;
            assert.equal(p, pointer);
            assert.equal(n, expected.length);
            assert.deepEqual(
                Buffer.from(this.HEAPU8.subarray(p, p + n)),
                expected,
                'Complete dirty destination including zero runs',
            );
            assert.equal(this.HEAPU8[p - 1], 173);
            assert.equal(this.HEAPU8[p + n], 173);
            if (kind === 'load-throw') throw Error('load fault');
            return kind === 'load-refuse' ? 7 : 0;
        },
        _litryn_inspection_identity_field: () => (kind === 'identity' ? 2n : 1n),
        _litryn_inspection_count_field: () => 0,
        _litryn_edit_stop_count: () => 4,
        _litryn_edit_stop_field: (generation, id, field) =>
            BigInt(
                field === 0
                    ? [9, 3, 3, 18446744073709551615n][id]
                    : field === 7
                      ? [0, 8, 0, 0][id]
                      : 0,
            ),
        _litryn_inspection_retire() {
            retired++;
        },
    };
    const data = {
        publication: '1',
        evaluation: '1',
        sourceId: '1',
        revision: '1',
        sourceLength: '1',
        components: [],
        native: { ...valid, resources: '1' },
    };
    if (kind === 'malformed') data.native = { ...base64Packet(Buffer.from([65])), packetLength: 2 };
    const lifetime = { retired: false };
    let release;
    const creation = new Promise((resolve) => {
        release = resolve;
    });
    const parent = {
            litrynEditorFrame: {
                createInspectionEngine: () =>
                    kind === 'retired' ? creation : Promise.resolve(engine),
            },
        },
        ownerWindow = { parent };
    // The worker writes the reader's interface version in when it embeds the adapter.
    vm.runInNewContext(source, {
        LITRYN_INSPECTION_ABI: inspectionAbi(),
        window: ownerWindow,
        document: { documentElement: { dataset: { litrynEditor: 'true' } } },
        performance: { mark: (name) => events.push(name) },
        atob,
        Uint8Array,
    });
    let owner;
    const run = () =>
        ownerWindow.litrynNativeGeometry(data, { querySelectorAll: () => [] }, () => {}, lifetime);
    const errors = {
        abi: /version mismatch/,
        malformed: /Invalid native packet encoding/,
        'malloc-refuse': /storage refused/,
        'malloc-throw': /malloc fault/,
        bounds: /offset is out of bounds/,
        write: /write fault/,
        'load-refuse': /import refused \(7\)/,
        'load-throw': /load fault/,
        identity: /association mismatch/,
    };
    if (errors[kind]) await assert.rejects(run, errors[kind]);
    else if (kind === 'retired') {
        const pending = run();
        lifetime.retired = true;
        release(engine);
        owner = await pending;
    } else owner = await run();
    const noAllocation = ['abi', 'malformed', 'retired'].includes(kind);
    assert.equal(mallocs, noAllocation ? 0 : 1, kind);
    const allocated = !noAllocation && !['malloc-refuse', 'malloc-throw'].includes(kind);
    assert.deepEqual(
        seen,
        allocated ? [kind === 'bounds' ? engine.HEAPU8.length - 2 : pointer] : [],
        `${kind}: exactly one free`,
    );
    assert.equal(
        loads,
        ['success', 'growth', 'identity', 'load-refuse', 'load-throw'].includes(kind) ? 1 : 0,
        kind,
    );
    if (kind === 'success' || kind === 'growth') {
        assert(owner);
        assert.equal(retired, 0);
        assert.equal(data.native.packet, null);
        assert(events.includes('litryn-geometry-owner'));
        assert.equal(owner.firstEditable(3, 1), 2);
        assert.equal(owner.firstEditable(4, 4), null);
        assert.equal(owner.firstEditable(9, 1), 0);
        for (const args of [
            [-1, 1],
            [0, 0],
            [1, Number.MAX_SAFE_INTEGER],
            [0.5, 1],
        ])
            assert.equal(owner.firstEditable(...args), null);
        // A query's output is read whole, however many values: 250,000 cells of one range.
        assert.throws(() => owner.findRanges([[0, 1]]));
        assert.equal(valueReads, 250000);
        owner.retire();
        assert.equal(owner.firstEditable(3, 1), null);
        owner.retire();
        assert.equal(retired, 0, 'a press on its paint is still placed');
        owner.release();
        owner.release();
        assert.equal(retired, 1);
    } else {
        assert(!owner);
        // Only a loaded generation is retired: a failure before the load leaves none.
        assert.equal(retired >= 1, kind === 'identity', `${kind}: generation retirement`);
    }
}
for (const kind of [
    'success',
    'growth',
    'abi',
    'malformed',
    'malloc-refuse',
    'malloc-throw',
    'bounds',
    'write',
    'load-refuse',
    'load-throw',
    'identity',
    'retired',
])
    await geometryCase(kind);
console.log(
    'PASS offset bytes, complete preflight and actual geometry growth/allocation/import/retirement',
);
// A pending page (PUBLISHING "Update transport"): the real geometry owner over two
// pages, the second pending, answers a point on it `pending` without a native query, refuses a
// range with an end on it, and offers no stop on it; the exact page answers as before.
{
    const memory = new WebAssembly.Memory({ initial: 1, maximum: 1 }),
        calls = { point: 0, range: 0 };
    // Stops 0 and 1 on page 0, stop 2 on page 1; stops 1 and 2 hold target 3, stop 2 first.
    const stopPages = [0, 0, 1],
        stopTargets = [9, 3, 3],
        stopLogical = [0, 8, 0];
    const engine = {
        HEAPU8: new Uint8Array(memory.buffer),
        _litryn_edit_pointer: () => calls.point++,
        _litryn_edit_frame_pointer: () => calls.point++,
        _litryn_inspection_point: () => calls.point++,
        _litryn_inspection_abi_version: () => inspectionAbi(),
        _litryn_inspection_generation: () => 1,
        _malloc: () => 32,
        _free() {},
        _litryn_inspection_load: () => 0,
        _litryn_inspection_identity_field: () => 1n,
        // Two pages and one edit target.
        _litryn_inspection_count_field: (generation, field) =>
            field === 0 ? 2 : field === 5 ? 1 : 0,
        _litryn_inspection_page_box_field: (generation, page, field) => (field ? 200n : 100n),
        _litryn_inspection_page_field: () => 0n,
        _litryn_edit_stop_count: () => 3,
        _litryn_edit_stop_field: (generation, id, field) =>
            BigInt(
                field === 0
                    ? stopTargets[id]
                    : field === 1
                      ? stopPages[id]
                      : field === 7
                        ? stopLogical[id]
                        : 0,
            ),
        // The range keeps its focus (one story): litryn_edit_stop answers it.
        _litryn_edit_range: (anchor, focus) => (calls.range++, (calls.focus = focus), 0),
        _litryn_edit_stop: () => calls.focus,
        _litryn_inspection_visits: () => 0,
        _litryn_inspection_retire() {},
        // A press on the exact page meets no text taking a caret.
        _litryn_inspection_count: () => 0,
        _litryn_inspection_hit_field: () => 0,
        _litryn_edit_outcome: () => 0,
    };
    const element = () => ({
        attributes: new Map(),
        dataset: {},
        children: [],
        setAttribute(name, value) {
            this.attributes.set(name, String(value));
        },
        getAttribute(name) {
            return this.attributes.get(name) ?? null;
        },
        append(...nodes) {
            this.children.push(...nodes);
        },
        replaceChildren(...nodes) {
            this.children = nodes;
        },
        querySelector() {
            return null;
        },
    });
    const svgs = [element(), element()];
    // The page's paint, untransformed: its screen matrix and its points are the identity's.
    svgs[0].getScreenCTM = () => ({ a: 1, b: 0, c: 0, d: 1, e: 0, f: 0 });
    class DOMMatrix {
        constructor(m = [1, 0, 0, 1, 0, 0]) {
            [this.a, this.b, this.c, this.d, this.e, this.f] = m;
        }
        inverse() {
            return this;
        }
    }
    class DOMPoint {
        constructor(x, y) {
            [this.x, this.y] = [x, y];
        }
        matrixTransform() {
            return this;
        }
    }
    const sections = svgs.map((svg, i) => {
        const section = element();
        for (const [name, value] of [
            ['data-page', i],
            ['data-resource', '1'],
        ])
            section.setAttribute(name, value);
        section.querySelector = () => svg;
        svg.closest = () => svg;
        return section;
    });
    const ownerWindow = {
        parent: { litrynEditorFrame: { createInspectionEngine: async () => engine } },
    };
    vm.runInNewContext(source, {
        LITRYN_INSPECTION_ABI: inspectionAbi(),
        window: ownerWindow,
        document: {
            documentElement: { dataset: { litrynEditor: 'true' } },
            createElementNS: element,
        },
        performance: { mark() {} },
        atob,
        Uint8Array,
        getComputedStyle: () => ({ perspective: 'none', transform: 'none' }),
        DOMMatrix,
        DOMMatrixReadOnly: DOMMatrix,
        DOMPoint,
    });
    const publication = () => ({
        publication: '1',
        evaluation: '1',
        sourceId: '1',
        revision: '1',
        sourceLength: '1',
        components: [],
        native: { ...valid, resources: '1', edits: [[]] },
    });
    const owner = await ownerWindow.litrynNativeGeometry(
        publication(),
        { querySelectorAll: () => sections },
        () => {},
        { retired: false, pendingPages: [false, true] },
    );
    assert.deepEqual([owner.pagePending(0), owner.pagePending(1)], [false, true]);
    assert.deepEqual(JSON.parse(JSON.stringify(owner.point({ target: svgs[1] }))), {
        ids: [],
        ordinary: false,
        pending: 1,
    });
    assert.equal(calls.point, 0, 'A pending page asks the reader nothing');
    // A press says what text it was on in the paint pressed: none can be said on a pending page
    // (null), and the exact page's no text taking a caret is a press on no text (false), which no
    // later publication resolves again.
    assert.equal(owner.pressed({ target: svgs[1], clientX: 5, clientY: 5 }, null), null);
    assert.equal(calls.point, 0);
    assert.equal(owner.pressed({ target: svgs[0], clientX: 5, clientY: 5 }, null), false);
    assert.equal(calls.point, 1);
    for (const [anchor, focus] of [
        [2, 2],
        [0, 2],
        [2, 0],
    ])
        assert.throws(() => owner.editRange(anchor, focus), /still being laid out/);
    assert.equal(calls.range, 0, 'A range ending on a pending page is refused before the reader');
    assert.equal(owner.editRange(0, 1, false).anchorTarget, 9);
    assert.equal(calls.range, 1);
    // Stop 2 would be target 3's first; on a pending page it is not offered.
    assert.equal(owner.firstEditable(3, 1), 1);
    assert.equal(owner.firstInPageOrder(), 1);
    // Each retained page has one handoff. A candidate cancelled before
    // binding must relinquish the reference without taking the overlays.
    for (const cancel of [true, false]) {
        let releases = 0;
        const lifetime = {
            retired: false,
            pendingPages: [false, true],
            retained: sections.map((section, i) => {
                const record = owner.pageRecord(i);
                const release = record.release;
                record.attributes = section.attributes;
                record.release = () => {
                    ++releases;
                    release();
                };
                return { record, attributes: record.attributes };
            }),
        };
        const next = await ownerWindow.litrynNativeGeometry(
            publication(),
            { querySelectorAll: () => [] },
            () => {},
            lifetime,
        );
        assert.equal(next.pageRecord(0), null);
        assert.equal(releases, 0);
        if (!cancel) {
            next.bindRetained();
            assert.equal(next.pageRecord(0).section, sections[0]);
            assert.throws(() => next.bindRetained(), /Retired page adoption/);
        }
        next.release();
        assert.equal(lifetime.retained, null);
        assert.equal(releases, cancel ? 0 : sections.length);
        if (cancel) assert.equal(next.pageRecord(0), null);
    }
    owner.retire();
}
console.log(
    'PASS a pending page answers no point, range, stop or press, its exact neighbour as before',
);
const directory = temporaryDirectory('litryn-packet-');
try {
    const [raw, answers, html] = ['raw', 'answers', 'html'].map((n) => path.join(directory, n));
    execFileSync(
        process.argv[2]?.endsWith('litryn_editor_worker')
            ? path.join(path.dirname(process.argv[2]), 'litryn_native_paint_tests')
            : process.argv[2] || 'build-editor-prose-native/litryn_native_paint_tests',
        ['--wrapped-packet', raw, answers, html],
    );
    const expected = await fs.readFile(raw),
        markup = await fs.readFile(html, 'utf8'),
        data = JSON.parse(markup.match(/<script[^>]*id="snapshot"[^>]*>([\s\S]*?)<\/script>/)[1]);
    assert.deepEqual(packetOracle(data.native), expected);
    assert.deepEqual(Buffer.from(flatPacket(decode(data.native))), expected);
    canonicalSvg(markup);
    assert(data.native.packet.length < expected.length * 2);
    console.log(
        JSON.stringify({
            test: 'native packet wrapper',
            rawBytes: expected.length,
            hexBytes: expected.length * 2,
            encodedBytes: data.native.packet.length,
            aggregateBytes: Buffer.byteLength(markup),
            allocationBeforeValidation: false,
            packetVersion: expected[3],
        }),
    );
} finally {
    await fs.rm(directory, { recursive: true, force: true });
}
