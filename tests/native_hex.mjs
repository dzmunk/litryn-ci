// Independent byte oracle for native frame transport, including packet-sized data.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import vm from 'node:vm';
import { temporaryDirectory } from './temporary_directory.mjs';
const source = await fs.readFile('app/evaluated_preview.js', 'utf8');
const begin = source.indexOf('    const unhex = (s) => {');
const end = source.indexOf('    const decoder', begin);
assert(begin >= 0 && end > begin);
const decode = vm.runInNewContext(`${source.slice(begin, end)};unhex`, {
    Uint8Array,
});
for (const length of [0, 1, 256, 65536, 16777216]) {
    const expected = Buffer.alloc(length);
    for (let i = 0; i < length; i++) expected[i] = i % 256;
    assert.deepEqual(Buffer.from(decode(expected.toString('hex'))), expected);
}
for (const bad of [null, 4, '0', 'gg', '0G', 'aF', ' 0', '0\n', 'é0'])
    assert.throws(() => decode(bad), /Invalid byte data/);
console.log(
    'PASS native hex transport: exact 0/1/256/64KiB/16MiB bytes; invalid refusal, no size ceiling',
);

// Independent scoped-metadata expectations. These offsets describe only the
// read-only transcript; native target ranges and the packet are never rebased.
const snapshotWindow = {};
vm.runInNewContext(await fs.readFile('app/native_snapshot.js', 'utf8'), { window: snapshotWindow });
vm.runInNewContext(await fs.readFile('app/native_snapshot_parts.js', 'utf8'), {
    window: snapshotWindow,
});
const normalize = snapshotWindow.litrynSnapshot;
const plain = { version: 2 };
assert.equal(normalize(plain), plain);
const story = (id, text) => ({
    id,
    text,
    evaluation: '17',
    overset: false,
    targets: 1,
    paragraphs: [[0, 1, 0, 1, 0, 1]],
    items: [[0, 1, 0, 0]],
    contexts: [{ suppliers: [[0, 0, 0, 0]] }],
    components: [
        [0, 0],
        [1, 1],
    ],
    calls: [{ route: [{ name: '61' }] }, { route: [{ name: '62' }] }],
    mappings: [
        {
            start: 0,
            length: 1,
            component: 1,
            context: 0,
            referenceCall: 1,
            occurrence: 1,
            source: ['0', '1'],
        },
    ],
});
const scoped = {
    version: 3,
    source: '7b7d',
    native: {
        packet: 'unchanged',
        edits: [
            [0, 1, 0, '626f6479'],
            [0, 1, 2, '626f6479'],
        ],
    },
    stories: [story('61', '41'), story('62', '42')],
};
const original = JSON.stringify(scoped),
    flat = normalize(scoped);
const local = (value) => JSON.parse(JSON.stringify(value));
assert.equal(JSON.stringify(scoped), original, 'Immutable transport input');
// A retained row's bytes and parse do not depend on the preceding rows.
// Change the text and input prefixes, then rebind a forwarded target to a
// component in the current story. A backward reference must stay signed.
{
    const first = { unit: true, text: '[5,1,[0,5,null]],' };
    const tail = { unit: true, text: '[3,0,[1,2,null],[-5,4,-1]],' };
    const parts = [
        { text: '{"version":7,"stories":[],"native":{"edits":[' },
        first,
        tail,
        { text: 'null]}}' },
    ];
    const read = () => {
        const data = snapshotWindow.litrynSnapshotParts(parts);
        assert.deepEqual(local(data), JSON.parse(parts.map((p) => p.text).join('')));
        return data.native.edits;
    };
    const previous = read();
    const before = [
        {
            rows: 2,
            targets: 3,
            bytes: 8,
            owners: [
                [null, '61'],
                [0, '62'],
            ],
            components: [[]],
        },
    ];
    const after = [
        {
            rows: 2,
            targets: 3,
            bytes: 12,
            owners: [
                [null, '61'],
                [0, '62'],
                [1, '63'],
            ],
            components: [[], []],
        },
    ];
    const absolute = snapshotWindow.litrynSnapshotEdits;
    assert.deepEqual(local(absolute(previous, before)), [
        [0, 5, null, '61'],
        [6, 2, null, '61'],
        [0, 4, 0, '62'],
    ]);
    assert.throws(() => {
        previous[1][2][0] = 42;
    }, TypeError);
    first.text = '[9,2,[0,9,null]],';
    const current = read();
    assert.equal(current[1], previous[1]);
    assert.notEqual(current[0], previous[0]);
    const moved = absolute(current, after);
    assert.deepEqual(local(moved), [
        [0, 9, null, '61'],
        [10, 2, null, '61'],
        [4, 4, 1, '63'],
    ]);
    moved[1][0] = 77;
    assert.equal(absolute(current, after)[1][0], 10);
    assert.equal(absolute(previous, before)[1][0], 6);
    tail.text = '[3,0,[1,2,null],';
    assert.throws(read, /JSON|unexpected/i);
    assert.throws(() => absolute(current, before), /Invalid publication snapshot/);
    assert.throws(() => absolute(previous, after), /Invalid publication snapshot/);
    assert.throws(() => absolute([[], null], before), /Invalid publication snapshot/);
}

assert.equal(flat.native, scoped.native, 'Native packet and target logical offsets untouched');
assert.equal(flat.source, scoped.source);
assert.equal(flat.text, '4142');
assert.deepEqual(local(flat.paragraphs), [
    [0, 1, 0, 1, 0, 1],
    [1, 1, 1, 1, 1, 1],
]);
assert.deepEqual(local(flat.items), [
    [0, 1, 0, 0],
    [1, 1, 1, 0],
]);
assert.deepEqual(local(flat.components), [
    [0, 0],
    [1, 1],
    [2, 0],
    [3, 1],
]);
assert.deepEqual(local(flat.contexts[1].suppliers), [[0, 0, 0, 1]]);
assert.deepEqual(local(flat.mappings[1]), {
    start: 1,
    length: 1,
    component: 3,
    context: 1,
    referenceCall: 3,
    occurrence: 1,
    source: ['0', '1'],
    story: 1,
    localStart: 0,
});
assert.equal(flat.calls[3].story, 1);
assert.deepEqual(local(flat.stories[1]), {
    id: '62',
    evaluation: '17',
    overset: false,
    firstParagraph: 1,
    paragraphCount: 1,
    firstComponent: 2,
    componentCount: 2,
    firstTarget: 1,
    targetCount: 1,
    transcriptBase: 1,
});
for (const mutate of [
    (d) => (d.version = 4),
    (d) => (d.stories = []),
    (d) => (d.stories = Array(129).fill(d.stories[0])),
    (d) => (d.stories[1].id = '61'),
    (d) => (d.stories[1].id = 'xz'),
    (d) => (d.stories[1].text = '4'),
    (d) => (d.stories[1].evaluation = '18446744073709551616'),
    (d) => (d.stories[1].evaluation = '0'),
    (d) => (d.stories[1].targets = 2),
    (d) => (d.stories[1].targets = 0),
    (d) => (d.native.edits[1][2] = 0),
    (d) => (d.native.edits[1][0] = 1),
    (d) => (d.stories[1].paragraphs[0][0] = 1),
    (d) => (d.stories[1].paragraphs[0][4] = 1),
    (d) => (d.stories[1].items[0][2] = 1),
    (d) => (d.stories[1].mappings[0].component = 2),
    (d) => (d.stories[1].mappings[0].context = 1),
    (d) => (d.stories[1].mappings[0].referenceCall = 2),
    (d) => (d.stories[1].components[1][0] = 2),
    (d) => (d.stories[1].components[1][1] = null),
    (d) => d.stories[1].components[1].push(0),
    (d) => (d.stories[1].contexts[0].suppliers[0][3] = 1),
    (d) => d.stories[1].paragraphs.push([...d.stories[1].paragraphs[0]]),
]) {
    const bad = JSON.parse(original);
    mutate(bad);
    const before = JSON.stringify(bad);
    assert.throws(() => normalize(bad), /Invalid publication snapshot/);
    assert.equal(JSON.stringify(bad), before);
}
// An edit's head with what its publication answers is that publication's whole snapshot. An answer
// about another one is refused, and so is a head whose lists of targets are not whole.
{
    const named = {
        publication: '9',
        evaluation: '17',
        sourceId: '3',
        revision: '4',
        sourceLength: '2',
    };
    const file = { ...JSON.parse(original), ...named },
        { source, stories, ...rest } = file;
    const head = {
        ...rest,
        version: 7,
        native: {
            packet: 'unchanged',
            edits: [[1, 1, [0, 1, 0]], [1, 1, [0, 1, 0]], null],
        },
        stories: stories.map(({ id, evaluation, overset, targets, components, calls }) => ({
            id,
            evaluation,
            overset,
            targets,
            components,
            calls,
            rows: 1,
            bytes: 1,
            owners: [null, [0, '626f6479']],
        })),
    };
    const answer = { version: 3, ...named, source, stories };
    const { litrynSnapshotHead: admit, litrynSnapshotWhole: whole } = snapshotWindow;
    assert.deepEqual(local(admit(head)), local(admit(file)));
    assert.deepEqual(local(normalize(whole(head, answer))), local(normalize(file)));
    for (const change of [
        { publication: '10' },
        { evaluation: '18' },
        { sourceId: '5' },
        { revision: '5' },
        { sourceLength: '3' },
        { version: 7 },
        { stories: undefined },
        { stories: stories.slice(1) },
        { stories: stories.toReversed() },
        { stories: { ...stories, length: stories.length } },
        { stories: [{ ...stories[0], evaluation: '18' }, stories[1]] },
        { stories: [{ ...stories[0], overset: true }, stories[1]] },
        { stories: [{ ...stories[0], targets: 2 }, stories[1]] },
        { stories: [{ ...stories[0], calls: [] }, stories[1]] },
        { stories: [{ ...stories[0], components: [] }, stories[1]] },
        {
            stories: [
                {
                    ...stories[0],
                    components: [
                        [1, 0],
                        [0, 1],
                    ],
                },
                stories[1],
            ],
        },
    ])
        assert.throws(() => whole(head, { ...answer, ...change }), /about another publication/);
    assert.throws(() => whole(head, null), /about another publication/);
    for (const mutate of [
        (d) => d.native.edits.pop(),
        (d) => d.native.edits.splice(0, 0, []),
        (d) => (d.native.edits[0][0] = [0]),
        (d) => (d.native.edits[0][0] = 2),
        (d) => (d.native.edits[0][1] = 0),
        (d) => (d.native.edits[0][2][0] = -1),
        (d) => (d.native.edits[0][2][1] = Number.MAX_SAFE_INTEGER),
        (d) => (d.native.edits[0][2][2] = null),
        (d) => (d.native.edits[0][2][2] = 1),
        (d) => (d.native.edits[0][2][2] = -1),
        (d) => (d.stories[0].rows = 2),
        (d) => (d.stories[0].owners[1][0] = 2),
        (d) => (d.stories[0].owners[1][1] = 'zz'),
        (d) => (d.stories[0].owners[1][0] = null),
        (d) => (d.version = 6),
        (d) => (d.stories[1].targets = 2),
        (d) => (d.stories[1].components[1][0] = 2),
    ]) {
        const bad = structuredClone(head);
        mutate(bad);
        assert.throws(() => admit(bad), /Invalid publication snapshot/);
    }
}
console.log(
    'PASS scoped publication transcript: independent offsets, untouched packet/targets, malformed scopes and aggregate bounds; heads with their own answers alone',
);

const supplied = process.argv.find((a) => a.startsWith('--scene-html='))?.slice(13);
if (supplied || process.argv[2]) {
    let filename = supplied,
        temporary;
    if (!filename) {
        const path = await import('node:path'),
            os = await import('node:os'),
            { execFileSync } = await import('node:child_process');
        temporary = temporaryDirectory('litryn-scene-snapshot-');
        filename = path.join(temporary, 'scene.html');
        const producer = path.join(
            path.dirname(path.resolve(process.argv[2])),
            'litryn_native_paint_tests',
        );
        execFileSync(producer, ['--scene-html', filename], { stdio: 'inherit' });
    }
    const html = await fs.readFile(filename, 'utf8');
    const paintOwner = {};
    vm.runInNewContext(await fs.readFile('app/native_presentation_reuse.js', 'utf8'), {
        window: paintOwner,
    });
    const { body } = paintOwner.litrynPublicationBody(html);
    const article = body.indexOf('<article id="document"'),
        content = body.indexOf('>', article) + 1;
    assert(article >= 0 && content > article);
    const parts = paintOwner.litrynPaintParts(
        body.slice(content, body.indexOf('</article>', content)),
    );
    const outlines = paintOwner.litrynPaintResources(parts.definitions);
    const visuals = parts.pages.map((p) => paintOwner.litrynVisualPaint(p, outlines));
    assert.equal(
        parts.pages.reduce((n, p) => n + (p.paint.match(/data-graphic=/g) || []).length, 0),
        4,
    );
    assert(visuals.every((p) => p.draws.length > 0 && p.runs.length > 0));
    console.log(
        'PASS actual native mixed graphics/text preparation with exact resources and unchanged inspection authority',
    );
    const serialized = JSON.parse(
        html.match(/<script type="application\/json" id="snapshot">([\s\S]*?)<\/script>/)[1],
    );
    const observed = normalize(serialized);
    assert.equal(observed.version, 3);
    assert.equal(observed.stories.length, 4);
    assert.deepEqual(
        Array.from(observed.stories, (s) => Buffer.from(s.id, 'hex').toString()),
        ['a', 'b', 'c', 'd'],
    );
    assert.equal(observed.stories[3].overset, true);
    assert.equal(
        Buffer.from(observed.text, 'hex').toString(),
        'A\nBD forwarded C read onlyread onlyUnplaced C sourceSecond paragraph.',
    );
    // What the page's inspector says of a call's implementation is told by the record written: of
    // each call here, and of one as a library's and as a problem's stand-in are written.
    const told = source.indexOf('    const implementation = (call) =>');
    assert(told >= 0, "the inspector's account of an implementation");
    const implementation = vm.runInNewContext(
        `${source.slice(told, source.indexOf('    const clearInspection', told))};implementation`,
    );
    assert(observed.calls.length > 0);
    assert.equal(observed.setup, null, 'no \\lua in the scene');
    for (const call of observed.calls)
        assert.equal(implementation(call), "this document's Lua definition");
    const [call] = observed.calls;
    assert.equal(implementation({ ...call, library: true }), "a library's Lua definition");
    assert.equal(
        implementation({ ...call, problem: true }),
        "a problem's stand-in; no command runs",
    );
    const { packetOracle } = await import('./native_packet_oracle.mjs');
    const packet = packetOracle(serialized.native);
    assert.equal(packet[3], 16, 'Actual current native packet version');
    // Independent v12 field offsets, never generated from the producer schema.
    assert.equal(Number(packet.readBigUInt64LE(88)), observed.components.length);
    assert.equal(Number(packet.readBigUInt64LE(112)), observed.native.edits.length);
    assert.equal(BigInt(observed.publication), packet.readBigUInt64LE(16));
    assert.equal(BigInt(observed.evaluation), packet.readBigUInt64LE(32));
    const componentsAt =
        136 +
        Number(packet.readBigUInt64LE(64)) * 64 +
        (packet.readBigUInt64LE(128) ? Number(packet.readBigUInt64LE(72)) * 56 : 0);
    // The component tree is the packet's alone: each parent precedes its child, each preorder
    // subtree [i, end) nests in its parent's, the snapshot holding calls and occurrences.
    const n = BigInt(observed.components.length);
    for (let i = 0; i < observed.components.length; i++) {
        const parent = packet.readBigUInt64LE(componentsAt + i * 16),
            end = packet.readBigUInt64LE(componentsAt + i * 16 + 8);
        assert(end > BigInt(i) && end <= n, 'Component subtree within the components');
        if (parent !== 18446744073709551615n) {
            assert(parent < BigInt(i), 'Component parent before its child');
            assert(
                end <= packet.readBigUInt64LE(componentsAt + Number(parent) * 16 + 8),
                'Component subtree inside its parent',
            );
        }
    }
    assert(
        observed.stories.filter((s) => s.componentCount > 0).length >= 2,
        'Actual independent semantic owners with components',
    );
    console.log(
        `PASS real native four-story snapshot: ${observed.components.length} components, ${observed.native.edits.length} targets, ${packet.length} packet bytes; ${filename}`,
    );
    if (temporary) await fs.rm(temporary, { recursive: true });
}
