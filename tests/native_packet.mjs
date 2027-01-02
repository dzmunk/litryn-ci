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
    const head = Buffer.alloc(168);
    head.writeBigUInt64LE(3n, 64);
    // A page's own unit: its runs by how many lines each has, after `copies` copies' entries.
    const page = (copies, ...runs) => {
        const at = 76 + 20 * copies,
            bytes = Buffer.alloc(at + 72 * runs.length);
        [runs.length, copies].forEach((n, i) => bytes.writeUInt32LE(n, 68 + 4 * i));
        runs.forEach((lines, k) => bytes.writeUInt32LE(lines, at + 72 * k + 8));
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
        [84, 0],
        [84, 2],
        [84, 0xffffffff],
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
// A publication of one text, one row of it, as its page reads it.
const snapshotWindow = {};
for (const name of ['same_ends', 'snapshot'])
    vm.runInNewContext(await fs.readFile(`app/native_${name}.js`, 'utf8'), {
        window: snapshotWindow,
    });
const publication = (row) =>
    snapshotWindow.litrynSnapshot({
        version: 8,
        publication: '1',
        evaluation: '1',
        sourceId: '1',
        revision: '1',
        sourceLength: '1',
        native: { ...valid, resources: '1', edits: [row, null] },
        stories: [
            {
                id: '61',
                evaluation: '1',
                targets: (row[2] ?? []).length / 2,
                overset: false,
                rows: 1,
                bytes: row[0],
                start: 0,
            },
        ],
    });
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
        mallocs = 0,
        loads = 0,
        oldHeap;
    const expected = Buffer.from([0, 0, 65, 66, 0]),
        pointer = 32;
    const engine = {
        HEAPU8: new Uint8Array(memory.buffer),
        _litryn_edit_pointer: () => 0,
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
    const data = publication([0, 0]);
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
// The DOM as the geometry owner uses it: elements that keep their attributes and children, and
// fragments that give theirs away. A page's paint is untransformed: its screen matrix and its
// points are the identity's.
const element = (tag) => ({
    tag,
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
        for (const node of nodes)
            this.children.push(...(node.tag === '#fragment' ? node.children.splice(0) : [node]));
    },
    replaceChildren(...nodes) {
        this.children = [];
        this.append(...nodes);
    },
    querySelector() {
        return null;
    },
});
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
const pageSections = (count) =>
    Array.from({ length: count }, (_, i) => {
        const section = element('section'),
            svg = element('svg');
        section.setAttribute('data-page', i);
        section.setAttribute('data-resource', '1');
        section.querySelector = () => svg;
        svg.closest = () => svg;
        svg.getScreenCTM = () => new DOMMatrix();
        return section;
    });
// The geometry owner's window over an engine of its own.
const geometryWindow = (engine) => {
    const ownerWindow = {
        parent: { litrynEditorFrame: { createInspectionEngine: async () => engine } },
    };
    vm.runInNewContext(source, {
        LITRYN_INSPECTION_ABI: inspectionAbi(),
        window: ownerWindow,
        document: {
            documentElement: { dataset: { litrynEditor: 'true' } },
            createElementNS: (_, tag) => element(tag),
            createDocumentFragment: () => element('#fragment'),
        },
        performance: { mark() {} },
        atob,
        Uint8Array,
        getComputedStyle: () => ({ perspective: 'none', transform: 'none' }),
        DOMMatrix,
        DOMMatrixReadOnly: DOMMatrix,
        DOMPoint,
    });
    return ownerWindow;
};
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
        // The range keeps its focus (one text): litryn_edit_stop answers it.
        _litryn_edit_range: (anchor, focus) => (calls.range++, (calls.focus = focus), 0),
        _litryn_edit_stop: () => calls.focus,
        _litryn_inspection_visits: () => 0,
        _litryn_inspection_retire() {},
        // A press on the exact page meets no text taking a caret.
        _litryn_inspection_count: () => 0,
        _litryn_inspection_hit_field: () => 0,
        _litryn_edit_outcome: () => 0,
    };
    const sections = pageSections(2),
        svgs = sections.map((section) => section.querySelector()),
        ownerWindow = geometryWindow(engine);
    const owner = await ownerWindow.litrynNativeGeometry(
        publication([1, 0, [0, 1]]),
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
            publication([1, 0, [0, 1]]),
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
// A highlight (EDITOR_APP "Browser app structure") over forty pages, one of them pending: the
// reader is asked for the pages near the view and those of the range's two ends alone, for each
// page once as it comes near, for the selection and for Find's matches alike, and a new one leaves
// nothing of the last behind.
{
    const pageCount = 40,
        pending = 21,
        one = 4294967296,
        none = 18446744073709551615n;
    let view = [20, 22],
        asked = [];
    const engine = {
        HEAPU8: new Uint8Array(64),
        _litryn_edit_pointer: () => 0,
        _litryn_inspection_abi_version: () => inspectionAbi(),
        _litryn_inspection_generation: () => 1,
        _malloc: () => 32,
        _free() {},
        _litryn_inspection_load: () => 0,
        _litryn_inspection_identity_field: () => 1n,
        _litryn_inspection_count_field: (generation, field) =>
            field === 0 ? pageCount : field === 5 ? 1 : 0,
        _litryn_inspection_page_box_field: () => 100n,
        _litryn_inspection_page_field: () => 0n,
        _litryn_inspection_visits: () => 0,
        _litryn_inspection_retire() {},
        // One text from page 0 to page 39, two stops and a line a page.
        _litryn_edit_stop_count: () => 2 * pageCount,
        _litryn_edit_stop_field: (generation, id, field) =>
            ({ 1: BigInt(id >> 1), 2: BigInt(id >> 1), 7: BigInt(id), 9: none })[field] ?? 0n,
        _litryn_edit_range: (generation, anchor, focus) => ((engine.focus = focus), 0),
        _litryn_edit_stop: () => engine.focus,
        // Two patches a page, the second a turned letter's.
        _litryn_edit_highlight: (generation, anchor, focus, page) => (
            asked.push([anchor, focus, page].join()),
            0
        ),
        _litryn_edit_patch_count: () => 2,
        _litryn_edit_patch_field: (generation, i, field) =>
            field === 8
                ? none
                : field === 9
                  ? BigInt(i)
                  : BigInt([1, 2, 5, 2, 5, 3, 1, 3][field] * one),
    };
    const sections = pageSections(pageCount),
        ownerWindow = geometryWindow(engine);
    ownerWindow.litrynViewport = () => view;
    const owner = await ownerWindow.litrynNativeGeometry(
        publication([1, 0, [0, 1]]),
        { querySelectorAll: () => sections },
        () => {},
        { retired: false, pendingPages: sections.map((_, i) => i === pending) },
    );
    const drawn = (overlay, kind) =>
        sections.flatMap((_, i) => {
            const shapes = owner
                .pageRecord(i)
                [overlay].children.filter((shape) => shape.dataset.nativeEdit === kind);
            return shapes.length ? [[i, shapes.map((shape) => shape.tag).join()]] : [];
        });
    const taken = () => asked.splice(0);
    owner.editRange(0, 79);
    assert.deepEqual(taken(), ['0,79,39', '0,79,0', '0,79,19', '0,79,20', '0,79,22']);
    const near = (...pages) => pages.map((page) => [page, 'rect,polygon']);
    assert.deepEqual(drawn('editOverlay', 'range'), near(0, 19, 20, 22, 39));
    const [rect, polygon] = owner.pageRecord(20).editOverlay.children;
    assert.deepEqual(
        ['x', 'y', 'width', 'height'].map((name) => rect.getAttribute(name)),
        ['1', '2', '4', '1'],
    );
    assert.equal(polygon.getAttribute('points'), '1 2 5 2 5 3 1 3');
    assert.deepEqual(drawn('editOverlay', 'caret'), [[39, 'line']]);
    assert.deepEqual(drawn('editOverlay', 'anchor'), [[0, 'line']]);
    owner.drawNear();
    assert.deepEqual(taken(), [], 'a page drawn is not asked for again');
    view = [23, 25];
    owner.drawNear();
    assert.deepEqual(taken(), ['0,79,23', '0,79,24', '0,79,25']);
    assert.deepEqual(drawn('editOverlay', 'range'), near(0, 22, 23, 24, 25, 39));
    // Keep only the two ends and the pages still near the view. Returning draws those left
    // behind again without asking twice for a neighbouring page that stayed in view.
    view = [20, 22];
    owner.drawNear();
    assert.deepEqual(taken(), ['0,79,19', '0,79,20']);
    assert.deepEqual(drawn('editOverlay', 'range'), near(0, 19, 20, 22, 39));
    view = [23, 25];
    owner.editRange(0, 78);
    assert.deepEqual(
        taken(),
        [39, 0, 22, 23, 24, 25].map((page) => `0,78,${page}`),
    );
    assert.deepEqual(drawn('editOverlay', 'range'), near(0, 22, 23, 24, 25, 39));
    // Collapsed or not to be painted, a range asks for none; a caret leaves none behind.
    owner.editRange(0, 79, false);
    assert.deepEqual(drawn('editOverlay', 'range'), near(0, 22, 23, 24, 25, 39));
    owner.editRange(5, 5);
    assert.deepEqual(taken(), []);
    assert.deepEqual(drawn('editOverlay', 'range'), []);
    // A match on one line is on its page alone; one on two lines may be on any.
    owner.findRanges([
        [2, 3],
        [46, 47],
        [48, 51],
    ]);
    assert.deepEqual(taken(), ['48,51,22', '46,47,23', '48,51,23', '48,51,24', '48,51,25']);
    assert.equal(drawn('findOverlay', 'found').length, 4);
    view = [0, 1];
    owner.drawNear();
    assert.deepEqual(taken(), ['48,51,0', '2,3,1', '48,51,1']);
    assert.deepEqual(drawn('findOverlay', 'found'), [
        [0, 'rect,polygon'],
        [1, 'rect,polygon,rect,polygon'],
    ]);
    owner.findRanges([]);
    assert.deepEqual([taken(), drawn('findOverlay', 'found')], [[], []]);
    // A page with a refused frame is asked for wherever it is: the range may enter that frame.
    owner.setFrames([{ page: 30, state: 'refused', matrix: [1n, 0n, 0n, 1n, 0n, 0n] }]);
    owner.editRange(0, 79);
    assert.deepEqual(taken(), ['0,79,30', '0,79,39', '0,79,0', '0,79,1']);
    owner.retire();
}
console.log('PASS a highlight is asked for and drawn near the view, page by page');
// Where a call shows and the marks of problems, over the same forty pages, one pending: the reader
// is asked page by page, near the view alone, and past that only for the first page a call is on.
{
    const pageCount = 40,
        pending = 21,
        many = 250000,
        one = 4294967296;
    let view = [20, 22],
        asked = [],
        answer = { length: 0 },
        valueReads = 0;
    // A call on every page; its note's, set apart from it, on two; one that shows nothing; and one
    // that stands in for a problem, on the first of its pages in very many regions.
    const shown = (component, page) =>
        [true, page === 24 || page === 39, false, [2, 22, 24, 30].includes(page)][component]
            ? component === 3 && page === 2
                ? many
                : 1
            : 0;
    const engine = {
        HEAPU8: new Uint8Array(64),
        _litryn_edit_pointer: () => 0,
        _litryn_inspection_abi_version: () => inspectionAbi(),
        _litryn_inspection_generation: () => 1,
        _malloc: () => 32,
        _free() {},
        _litryn_inspection_load: () => 0,
        _litryn_inspection_identity_field: () => 1n,
        _litryn_inspection_count_field: (generation, field) =>
            ({ 0: pageCount, 3: 4, 5: 1 })[field] ?? 0,
        _litryn_inspection_page_box_field: () => 100n,
        _litryn_inspection_page_field: () => 0n,
        _litryn_inspection_visits: () => 0,
        _litryn_inspection_retire() {},
        _litryn_edit_stop_count: () => 0,
        // A region is its page and its component.
        _litryn_inspection_select(generation, component, end, page, pageEnd) {
            asked.push([component, end, page].join());
            assert.equal(pageEnd, page + 1, 'one page at a time');
            assert.equal(end, component + 1);
            answer = { length: shown(component, page), value: 4 * page + component };
            return 0;
        },
        _litryn_inspection_page_components(generation, page) {
            asked.push(`all,${page}`);
            const there = [0, 1, 2, 3].filter((component) => shown(component, page));
            answer = { length: there.length, there };
            return 0;
        },
        // Bytes that are no text stand where component 3 shows on page 19.
        _litryn_inspection_page_stand_ins(generation, page) {
            asked.push(`bytes,${page}`);
            answer = page === 19 ? { length: 1, value: 4 * page + 3 } : { length: 0 };
            return 0;
        },
        _litryn_inspection_count: () => answer.length,
        _litryn_inspection_value: (generation, i) => (
            ++valueReads,
            answer.there ? answer.there[i] : answer.value
        ),
        // Its page across, its component down, two wide and one high.
        _litryn_inspection_region_field: (generation, region, field) =>
            field === 9
                ? -1n
                : field === 8
                  ? 0n
                  : BigInt(
                        [region >> 2, region % 4, (region >> 2) + 2, (region % 4) + 1][field] * one,
                    ),
    };
    const sections = pageSections(pageCount),
        ownerWindow = geometryWindow(engine);
    ownerWindow.litrynViewport = () => view;
    const data = publication([1, 0, [0, 1], [0, 1, 0, 1, 1, 1, 2, 1, 0, 3, 1, 0], [3, 7, 5]]);
    const owner = await ownerWindow.litrynNativeGeometry(
        data,
        { querySelectorAll: () => sections },
        () => {},
        { retired: false, pendingPages: sections.map((_, i) => i === pending) },
    );
    const drawn = (overlay) =>
        sections.flatMap((_, i) => {
            const shapes = owner.pageRecord(i)[overlay].children;
            return shapes.length
                ? [[i, shapes.map((shape) => shape.getAttribute('y')).join(' ')]]
                : [];
        });
    const taken = () => asked.splice(0),
        call = JSON.parse(JSON.stringify(data.texts.shows(0, 1)));
    assert.deepEqual(call, [
        [0, 1],
        [1, 2],
    ]);
    // The first page shows it. A page shows what is of the call itself and of its note.
    assert.equal(owner.select(call), true);
    const both = (...pages) => pages.flatMap((page) => [`0,1,${page}`, `1,2,${page}`]);
    assert.deepEqual(taken(), both(0, 19, 20, 22));
    assert.deepEqual(drawn('overlay'), [
        [19, '0'],
        [20, '0'],
        [22, '0'],
    ]);
    const [rect] = owner.pageRecord(20).overlay.children;
    assert.deepEqual(
        ['x', 'y', 'width', 'height', 'class'].map((name) => rect.getAttribute(name)),
        ['20', '0', '2', '1', 'native-highlight'],
    );
    owner.drawNear();
    assert.deepEqual(taken(), [], 'a page drawn is not asked for again');
    view = [23, 25];
    owner.drawNear();
    assert.deepEqual(taken(), both(23, 24, 25));
    assert.deepEqual(drawn('overlay'), [
        [22, '0'],
        [23, '0'],
        [24, '0 1'],
        [25, '0'],
    ]);
    // One that first shows further on is asked for up to there, and its answer read whole, however
    // long; one shown nowhere, on every page; and neither leaves the last behind.
    valueReads = 0;
    view = [10, 11];
    assert.equal(owner.select([[3, 4]]), true);
    assert.deepEqual(
        taken(),
        [0, 1, 2, 9, 10, 11].map((page) => `3,4,${page}`),
    );
    assert.equal(valueReads, many);
    assert.deepEqual(drawn('overlay'), []);
    view = [20, 22];
    owner.drawNear();
    assert.deepEqual(drawn('overlay'), [[22, '3']]);
    assert.equal(owner.select([[2, 3]]), false);
    assert.deepEqual(
        taken().slice(-pageCount),
        sections.map((_, page) => `2,3,${page}`),
    );
    assert.deepEqual(drawn('overlay'), []);
    owner.select(call);
    owner.clear();
    taken();
    owner.drawNear();
    assert.deepEqual([taken(), drawn('overlay')], [[], []]);
    // The marks: of each page near the view where bytes that are no text stand, the components on it
    // and where those show that stand in for a problem; then the boxes of that page. What is held is
    // not drawn, but bytes that are no text, which nobody types, are never held.
    const box = (page, left, invocation) => ({
        page,
        frame: null,
        box: [left, 5, left + 1, 6],
        invocation,
    });
    const boxes = [box(20, 1, [3, 4]), box(24, 2, [9, 1]), box(pending, 3, [0, 1])];
    let held = [];
    const mark = (hold) => {
        held = [];
        owner.marks((component, page, at) => {
            held.push([component, page, Array.from(at, ([...b]) => b.map((n) => Number(n) / one))]);
            return hold;
        }, boxes);
    };
    mark(false);
    const each = (...pages) => pages.flatMap((page) => [`bytes,${page}`, `all,${page}`]);
    assert.deepEqual(taken(), [...each(19, 20, 22), '3,4,22']);
    assert.deepEqual(held, [[3, 22, [[22, 3, 24, 4]]]]);
    assert.deepEqual(drawn('problemOverlay'), [
        [19, '3'],
        [20, '5'],
        [22, '3'],
    ]);
    assert(
        owner
            .pageRecord(22)
            .problemOverlay.children.every((r) => r.getAttribute('class') === 'native-problem'),
    );
    view = [23, 24];
    owner.drawNear();
    assert.deepEqual(taken(), [...each(23, 24), '3,4,24']);
    assert.deepEqual(drawn('problemOverlay'), [
        [22, '3'],
        [24, '5 3'],
    ]);
    mark(true);
    assert.deepEqual(
        held.map(([component, page]) => [component, page]),
        [
            [3, 22],
            [3, 24],
        ],
    );
    assert.deepEqual(drawn('problemOverlay'), [[24, '5']]);
    view = [19, 20];
    owner.drawNear();
    assert.deepEqual(drawn('problemOverlay'), [
        [19, '3'],
        [20, '5'],
    ]);
    // Retired, a page's paint keeps no mark of the inspector's or of a problem.
    owner.select([[0, 1]]);
    assert.equal(drawn('overlay').length, 3);
    owner.retire();
    assert.deepEqual([drawn('overlay'), drawn('problemOverlay')], [[], []]);
}
console.log('PASS an inspected call and problem marks are asked for and drawn near the view');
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
