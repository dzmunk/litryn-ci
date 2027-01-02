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

// What a page reads of a snapshot: each story's rows summed from its start, and nothing more.
const snapshotWindow = {};
const snapshotReader = async (window) => {
    for (const name of ['same_ends', 'snapshot', 'snapshot_parts'])
        vm.runInNewContext(await fs.readFile(`app/native_${name}.js`, 'utf8'), { window });
    return window;
};
await snapshotReader(snapshotWindow);
const { litrynSnapshot, litrynSnapshotParts, litrynInspection } = snapshotWindow;
const local = (value) => JSON.parse(JSON.stringify(value));
const named = {
    publication: '9',
    evaluation: '17',
    sourceId: '3',
    revision: '4',
    sourceLength: '2',
};
// Two texts: a paragraph with one target; one, whose source comes before the first's, with two and
// two calls, the second standing in for a problem; and an empty one. Then a page's footer, whose
// first paragraph shows only a stand-in of another file.
const edits = [
    [5, 12, [0, 5]],
    [3, -4, [1, 2, 3, 0], [0, 1, 0, 1, 1, 0], [1, 6, 9]],
    [0, 0],
    [4, 0, [], [0, 1, 0], [0, 0, 0]],
    [2, 0, [0, 2]],
    null,
];
const text = {
    id: '61',
    evaluation: '17',
    targets: 3,
    overset: false,
    rows: 3,
    bytes: 8,
    start: 100,
};
const footer = {
    id: '62',
    evaluation: '5',
    targets: 1,
    overset: true,
    margin: 'footer',
    rows: 2,
    bytes: 6,
    start: 40,
};
const head = {
    version: 8,
    ...named,
    native: { packet: 'unchanged', edits },
    stories: [text, footer],
};
{
    const written = JSON.stringify(head),
        { native, stories, texts } = litrynSnapshot(head);
    assert.equal(native, head.native, 'the packet and what else it says');
    assert.deepEqual(local(stories), [
        {
            id: '61',
            evaluation: '17',
            overset: false,
            margin: null,
            rows: 3,
            bytes: 8,
            firstTarget: 0,
            targetCount: 3,
            firstComponent: 0,
            componentCount: 2,
        },
        {
            id: '62',
            evaluation: '5',
            overset: true,
            margin: 'footer',
            rows: 2,
            bytes: 6,
            firstTarget: 3,
            targetCount: 1,
            firstComponent: 2,
            componentCount: 1,
        },
    ]);
    const places = [
        [0, 5],
        [6, 2],
        [8, 0],
        [4, 2],
    ];
    assert.equal(texts.targets, places.length);
    // In any order: each is found from the last one read or by itself.
    for (const order of [
        [0, 1, 2, 3],
        [3, 2, 1, 0],
        [2, 0, 3, 1, 1],
    ])
        for (const i of order) assert.deepEqual([...texts.target(i)], places[i], `target ${i}`);
    assert.deepEqual(
        [-1, 0, 2, 3, 4].map((i) => texts.story(i)?.id ?? null),
        [null, '61', '61', '62', null],
    );
    assert.equal(texts.components, 3);
    assert.equal(texts.standins, 2);
    assert.deepEqual(local([-1, 0, 1, 2, 3].map(texts.standin)), [
        null,
        null,
        [118, 9],
        [0, 0],
        null,
    ]);
    for (const none of [-1, 4, 0.5, undefined])
        for (const asked of ['target', 'outermost'])
            assert.throws(() => texts[asked](none), /Invalid publication snapshot/);
    assert.equal(JSON.stringify(head), written, 'it is read, never changed');
}
// A row's bytes say nothing of where it stands: with another text before it an edit's snapshot has
// the very row the last one had, and what it says stands further on.
{
    const units = edits
        .slice(0, -1)
        .map((row) => Object.freeze({ unit: true, text: `${JSON.stringify(row)},` }));
    const [before, after] = JSON.stringify({ ...head, native: { edits: ['here'] } }).split(
        '"here"',
    );
    const read = () => {
        const parts = [{ text: before }, ...units, { text: `null${after}` }],
            data = litrynSnapshotParts(parts);
        assert.deepEqual(local(data), JSON.parse(parts.map((p) => p.text).join('')));
        return data;
    };
    const last = read();
    units[0] = Object.freeze({ unit: true, text: '[9,15,[0,9]],' });
    const now = read();
    now.stories[0].bytes = 12;
    assert.notEqual(now.native.edits[0], last.native.edits[0]);
    for (const i of [1, 2, 3, 4]) assert.equal(now.native.edits[i], last.native.edits[i]);
    const was = litrynSnapshot(last).texts,
        moved = litrynSnapshot(now).texts;
    assert.deepEqual(local([1, 2, 3].map(moved.target)), [
        [10, 2],
        [12, 0],
        [4, 2],
    ]);
    assert.deepEqual(local(moved.standin(1)), [121, 9]);
    assert.deepEqual(local([was.target(1), was.standin(1)]), [
        [6, 2],
        [118, 9],
    ]);
    // A kept row was checked once, so nothing may change it.
    for (const of of [now.native.edits[1], now.native.edits[1][2]])
        assert.throws(() => {
            of[0] = 42;
        }, TypeError);
    units[1] = { unit: true, text: '[3,-4,[1,2,3,0],' };
    assert.throws(read, /JSON|unexpected/i);
}
// An edit's units are the last ones but for a few, and read after any others they say what they
// say read alone.
{
    let seed = 11;
    const below = (n) => (seed = (seed * 48271) % 2147483647) % n,
        row = () => {
            const bytes = 1 + below(9),
                calls = below(3);
            return [
                bytes,
                below(40) - 9,
                below(2) ? [0, bytes] : [],
                Array.from({ length: calls }, (_, i) => [i, 1, 0]).flat(),
                calls && below(2) ? [calls - 1, below(40), 3] : [],
            ].filter((of, i, all) => i < 2 || all.slice(i).some((rest) => rest.length));
        },
        unit = (of) => Object.freeze({ unit: true, text: `${JSON.stringify(of)},` }),
        sum = (rows, of) => rows.reduce((n, r) => n + of(r), 0);
    let rows = Array.from({ length: 30 }, () => {
        const of = row();
        return { of, unit: unit(of) };
    });
    const said = (read) => {
        const { texts, stories } = read;
        return JSON.stringify([
            stories,
            texts.targets,
            texts.components,
            texts.standins,
            Array.from({ length: texts.targets }, (_, i) => texts.target(i)),
            Array.from({ length: texts.components }, (_, i) => [
                texts.outermost(i),
                texts.standin(i),
            ]),
        ]);
    };
    for (let k = 0; k < 300; ++k) {
        for (let n = 1 + below(2); n; --n) {
            const made = below(3) ? [row()].map((of) => ({ of, unit: unit(of) })) : [];
            rows = rows.toSpliced(below(rows.length), rows.length > 20 ? below(3) : 0, ...made);
        }
        const cut = below(rows.length),
            stories = [rows.slice(0, cut), rows.slice(cut)].map((own, i) => ({
                ...text,
                id: `6${i}`,
                start: below(9),
                rows: own.length,
                bytes: sum(own, ({ of }) => of[0]),
                targets: sum(own, ({ of }) => (of[2]?.length ?? 0) / 2),
            }));
        const [before, after] = JSON.stringify({
            ...head,
            stories,
            native: { edits: ['here'] },
        }).split('"here"');
        const parts = [{ text: before }, ...rows.map((r) => r.unit), { text: `null${after}` }],
            data = litrynSnapshotParts(parts),
            alone = await snapshotReader({});
        assert.deepEqual(local(data), JSON.parse(parts.map((p) => p.text).join('')));
        assert.equal(said(litrynSnapshot(data)), said(alone.litrynSnapshot(local(data))), `${k}`);
    }
}
// The calls of a text and which belong to which, as its page finds them: the outermost about each,
// and all that shows it, its notes' set apart from it too. Against the plain reading of the whole
// tree: the one each belongs to and the end of those standing in it.
{
    let seed = 7;
    const random = (n) => (seed = (seed * 48271) % 2147483647) % n;
    const written = () => {
        const components = [],
            rows = [];
        // In another, some belonging to one before them that is over: a note's body after its mark.
        const grow = (parent, depth) => {
            const self = components.push([0, 0, parent, 0]) - 1;
            for (let n = depth < 4 ? random(4) : 0; n; --n) {
                const over = components.length - self - 1;
                grow(over && !random(3) ? self + 1 + random(over) : self, depth + 1);
            }
            components[self][3] = components.length;
        };
        for (let r = 1 + random(5); r; --r) {
            const first = components.length,
                calls = [];
            for (let n = random(4); n; --n)
                grow(components.length && !random(3) ? random(components.length) : null, 0);
            for (let i = first; i < components.length; ++i) {
                const [, , parent, end] = components[i];
                if (parent === null || parent < first || components[parent][3] <= i)
                    calls.push(i - first, end - i, parent === null ? 0 : i - parent);
            }
            rows.push(calls.length ? [1, 0, [], calls] : [1, 0]);
        }
        return { components, rows };
    };
    let apart = 0,
        asked = 0;
    for (let k = 0; k < 300; ++k) {
        const each = [written(), written()],
            { texts, stories } = litrynSnapshot({
                version: 8,
                ...named,
                native: { edits: [...each.flatMap(({ rows }) => rows), null] },
                stories: each.map(({ rows }, i) => ({
                    id: `6${i}`,
                    evaluation: '1',
                    targets: 0,
                    overset: false,
                    rows: rows.length,
                    bytes: rows.length,
                    start: 0,
                })),
            });
        each.forEach(({ components }, s) => {
            const { firstComponent, componentCount } = stories[s];
            assert.equal(componentCount, components.length);
            components.forEach(([, , , end], i) => {
                let of = i;
                while (components[of][2] !== null) of = components[of][2];
                assert.deepEqual(
                    local(texts.outermost(firstComponent + i)),
                    [of, components[of][3]].map((n) => firstComponent + n),
                );
                const its = new Set();
                components.forEach(([, , parent], c) => {
                    if ((c >= i && c < end) || its.has(parent)) its.add(c);
                });
                const shows = local(texts.shows(firstComponent + i, firstComponent + end));
                assert.deepEqual(
                    shows.flatMap(([from, to]) =>
                        Array.from({ length: to - from }, (_, n) => from + n - firstComponent),
                    ),
                    [...its],
                );
                apart += shows.length > 1;
                ++asked;
            });
        });
    }
    assert(asked > 3000 && apart > 300, `${asked} calls, ${apart} with some set apart`);
}
const mutated = (from, change) => {
    const data = structuredClone(from);
    change(data);
    return data;
};
for (const change of [
    (d) => (d.version = 7),
    (d) => delete d.stories,
    (d) => delete d.native,
    (d) => delete d.native.edits,
    (d) => (d.native.edits = null),
    (d) => (d.native.selected = true),
    (d) => d.native.edits.pop(),
    (d) => d.native.edits.unshift([0, 0]),
    (d) => (d.native.edits[0] = null),
    (d) => (d.native.edits[0] = [5]),
    (d) => (d.native.edits[0][0] = 6),
    (d) => (d.native.edits[0][0] = -5),
    (d) => (d.native.edits[0][1] = 0.5),
    (d) => (d.native.edits[0][1] = Number.MAX_SAFE_INTEGER),
    (d) => (d.native.edits[0][2] = 5),
    (d) => (d.native.edits[0][2] = []),
    (d) => (d.native.edits[0][2] = [0]),
    (d) => (d.native.edits[0][2] = [0, 6]),
    (d) => (d.native.edits[0][2] = [-1, 5]),
    (d) => (d.native.edits[0][2] = [Number.MAX_SAFE_INTEGER, 5]),
    (d) => d.native.edits[0].push([]),
    (d) => d.native.edits[0].push([0]),
    // Calls: not three numbers each; one too few for the stand-in; none; not in order; not one
    // after another; past those of the one it stands in, or in it and belonging to none; belonging
    // to one after it, or before its text's first.
    (d) => (d.native.edits[1][3] = [2]),
    (d) => (d.native.edits[1][3] = [0, 1, 0, 1, 1]),
    (d) => (d.native.edits[1][3] = [0, 1, 0]),
    (d) => (d.native.edits[1][3] = [0, 0, 0, 0, 2, 0]),
    (d) => (d.native.edits[1][3] = [1, 1, 0, 0, 1, 0]),
    (d) => (d.native.edits[1][3] = [0, 1, 0, 2, 1, 0]),
    (d) => (d.native.edits[1][3] = [1, 2, 0]),
    (d) => (d.native.edits[1][3] = [0, 2, 0, 1, 2, 1]),
    (d) => (d.native.edits[1][3] = [0, 2, 0, 1, 1, 0]),
    (d) => (d.native.edits[1][3] = [0, 1, 0, 1, 1, -1]),
    (d) => (d.native.edits[1][3] = [0, 1, 0, 1, 1, 2]),
    (d) => (d.native.edits[1][3] = [0, 1, 0, 1, 1, 0.5]),
    (d) => (d.native.edits[3][3] = [0, 1, 1]),
    (d) => (d.native.edits[1][4] = [1, 6]),
    (d) => (d.native.edits[1][4] = [1, 6, -9]),
    (d) => (d.native.edits[1][4] = [1, 6, 9, 0, 6, 9]),
    (d) => (d.native.edits[1][4] = [1, null, 9]),
    (d) => d.native.edits[1].push([0]),
    (d) => (d.stories[0].rows = 2),
    (d) => (d.stories[1].rows = 3),
    (d) => (d.stories[1].rows = -1),
    (d) => (d.stories[1].bytes = 5),
    (d) => (d.stories[1].start = '40'),
    (d) => (d.stories[1].targets = 2),
    (d) => (d.stories[1].targets = 0),
    (d) => (d.stories[1].id = '61'),
    (d) => (d.stories[1].id = 'xz'),
    (d) => (d.stories[1].id = ''),
    (d) => (d.stories[1].evaluation = '18446744073709551616'),
    (d) => (d.stories[1].evaluation = '0'),
    (d) => (d.stories[1].margin = 'gutter'),
    (d) => delete d.stories[1].overset,
]) {
    const bad = mutated(head, change),
        before = JSON.stringify(bad);
    assert.throws(() => litrynSnapshot(bad), /Invalid publication snapshot/, `${change}`);
    assert.equal(JSON.stringify(bad), before);
}
// One text's own page may have no name for it, and nothing in it to edit.
{
    const alone = {
        version: 8,
        native: { selected: true, edits: null },
        stories: [{ ...text, id: '', targets: 0, rows: 0, bytes: 0, start: 0 }],
    };
    assert.equal(litrynSnapshot(alone).texts.targets, 0);
    alone.native.edits = [...edits.slice(0, 3), null];
    alone.stories = [{ ...text, id: '' }];
    assert.equal(litrynSnapshot(alone).texts.targets, 3);
}
// What a publication answers is of the publication read, and refused if it is of another, or of
// other texts: a component is known by its number in its text.
{
    const mapping = {
        start: 0,
        length: 1,
        component: 1,
        context: 0,
        referenceCall: 1,
        occurrence: 1,
        source: ['0', '1'],
    };
    const told = {
        version: 8,
        ...named,
        source: '7b7d',
        stories: [
            {
                id: '61',
                evaluation: '17',
                text: '41'.repeat(8),
                paragraphs: [
                    [0, 5, 0, 1, 0, 1],
                    [5, 3, 1, 0, 1, 1],
                ],
                items: [[0, 1, 0, 0]],
                contexts: [{ suppliers: [[0, 0, 0, null]] }, { suppliers: [[0, 0, 0, 0]] }],
                components: [
                    [0, 0, null, 2],
                    [1, 0, 0, 2],
                ],
                calls: [{ route: [{ name: '61' }] }, { route: [{ name: '62' }] }],
                mappings: [mapping, { ...mapping, start: 5, length: 3, component: null }],
            },
            {
                id: '62',
                evaluation: '5',
                text: '42'.repeat(6),
                paragraphs: [],
                items: [],
                contexts: [],
                components: [[0, 0, null, 1]],
                calls: [{ route: [{ name: '61' }] }],
                mappings: [],
            },
        ],
    };
    const read = litrynSnapshot(head);
    assert.equal(litrynInspection(read, told), told);
    for (const change of [
        (d) => (d.publication = '10'),
        (d) => (d.evaluation = '18'),
        (d) => (d.sourceId = '5'),
        (d) => (d.revision = '5'),
        (d) => (d.sourceLength = '3'),
        (d) => (d.version = 3),
        (d) => delete d.stories,
        (d) => d.stories.pop(),
        (d) => d.stories.reverse(),
        (d) => (d.stories = { ...d.stories, length: d.stories.length }),
        (d) => (d.stories[0].evaluation = '18'),
        (d) => (d.stories[0].text += '41'),
        (d) => (d.stories[0].components = []),
        (d) => delete d.stories[0].components,
    ])
        assert.throws(
            () => litrynInspection(read, mutated(told, change)),
            /about another publication/,
            `${change}`,
        );
    assert.throws(() => litrynInspection(read, null), /about another publication/);
    assert.throws(
        () =>
            litrynInspection(
                read,
                mutated(told, (d) => (d.source = '7b')),
            ),
        /Source length mismatch/,
    );
    for (const change of [
        (s) => (s.text = 'x'.repeat(16)),
        (s) => delete s.calls,
        (s) => (s.paragraphs[1][0] = 6),
        (s) => (s.paragraphs[1][4] = 0),
        (s) => (s.paragraphs[1][5] = 2),
        (s) => (s.paragraphs[0][3] = 2),
        (s) => s.paragraphs.push([...s.paragraphs[0]]),
        (s) => (s.items[0][2] = 2),
        (s) => (s.mappings[0].component = 2),
        (s) => (s.mappings[0].context = 2),
        (s) => (s.mappings[0].referenceCall = 2),
        (s) => (s.mappings[0].length = 6),
        (s) => (s.components[1][0] = 2),
        (s) => (s.components[1][1] = null),
        (s) => (s.components[1][2] = 1),
        (s) => (s.components[1][3] = 1),
        (s) => (s.components[1][3] = 3),
        (s) => s.components[1].push(0),
        (s) => (s.contexts[0].suppliers[0][3] = 2),
    ])
        assert.throws(
            () =>
                litrynInspection(
                    read,
                    mutated(told, (d) => change(d.stories[0])),
                ),
            /Invalid publication snapshot/,
            `${change}`,
        );
}
console.log(
    'PASS snapshot rows: targets, components and stand-ins where their texts put them, kept rows, malformed rows and answers refused',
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
    const observed = litrynSnapshot(serialized),
        told = litrynInspection(observed, serialized);
    assert.equal(observed.stories.length, 4);
    assert.deepEqual(
        Array.from(observed.stories, (s) => Buffer.from(s.id, 'hex').toString()),
        ['a', 'b', 'c', 'd'],
    );
    assert.equal(observed.stories[3].overset, true);
    assert.equal(
        Buffer.from(told.stories.map((s) => s.text).join(''), 'hex').toString(),
        'A\nBD forwarded C read onlyread onlyUnplaced C sourceSecond paragraph.',
    );
    // What the page's inspector says of a call's implementation is told by the record written: of
    // each call here, and of one as a library's and as a problem's stand-in are written.
    const account = source.indexOf('    const implementation = (call) =>');
    assert(account >= 0, "the inspector's account of an implementation");
    const implementation = vm.runInNewContext(
        `${source.slice(account, source.indexOf('    const clearInspection', account))};implementation`,
    );
    const calls = told.stories.flatMap((s) => s.calls);
    assert(calls.length > 0);
    assert.equal(observed.setup, null, 'no \\lua in the scene');
    for (const call of calls) assert.equal(implementation(call), "this document's Lua definition");
    const [call] = calls;
    assert.equal(implementation({ ...call, library: true }), "a library's Lua definition");
    assert.equal(
        implementation({ ...call, problem: true }),
        "a problem's stand-in; no command runs",
    );
    const { packetOracle } = await import('./native_packet_oracle.mjs');
    const packet = packetOracle(serialized.native);
    assert.equal(packet[3], 18, 'Actual current native packet version');
    // Independent field offsets, never generated from the producer schema.
    assert.equal(Number(packet.readBigUInt64LE(88)), observed.texts.components);
    assert.equal(Number(packet.readBigUInt64LE(112)), observed.texts.targets);
    assert.equal(BigInt(observed.publication), packet.readBigUInt64LE(16));
    assert.equal(BigInt(observed.evaluation), packet.readBigUInt64LE(32));
    // Each component's outermost call, numbered over all the texts, is the one the inspector's list
    // comes to, one belonging to the other.
    told.stories.forEach(({ components }, k) => {
        const { firstComponent } = observed.stories[k];
        for (let i = 0; i < components.length; ++i) {
            let of = i;
            while (components[of][2] !== null) {
                assert(components[of][2] < of);
                of = components[of][2];
            }
            assert.deepEqual(
                local(observed.texts.outermost(firstComponent + i)),
                [of, components[of][3]].map((n) => firstComponent + n),
            );
        }
    });
    assert(
        observed.stories.filter((s) => s.componentCount > 0).length >= 2,
        'Actual independent semantic owners with components',
    );
    console.log(
        `PASS real native four-story snapshot: ${observed.texts.components} components, ${observed.texts.targets} targets, ${packet.length} packet bytes; ${filename}`,
    );
    if (temporary) await fs.rm(temporary, { recursive: true });
}
