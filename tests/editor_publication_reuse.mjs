// Warm page reuse against cold recomputation of the same edits. Identical request
// sequences drive three workers: all reuse off (the oracle), reuse on, and reuse on with the
// worker's own cold serialization check. Every publication's sections, hit tests and
// source mappings must equal the oracle's, while a one-character edit in the 14-page
// report keeps every other page's bytes, and an edit moving every later line stays exact.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { sections, sectionUnits, sectionsDelta } from '../apps/editor/host/sections.mjs';
import os from 'node:os';
import zlib from 'node:zlib';
import { createHash } from 'node:crypto';
import { flatPacket, pageUnit, snapshotRows } from './native_packet_oracle.mjs';
import { OP } from '../apps/editor/host/protocol_constants.mjs';
import { readerModule } from './inspection_reader.mjs';
import vm from 'node:vm';
import { temporaryDirectory } from './temporary_directory.mjs';
// A name on the wire: its u64 byte length, then its bytes zero padded to a multiple of eight.
const nameBytes = (name) => {
    const bytes = Buffer.from(name);
    const b = Buffer.alloc(8 + Math.ceil(bytes.length / 8) * 8);
    b.writeBigUInt64BE(BigInt(bytes.length));
    bytes.copy(b, 8);
    return b;
};
const snapshotWindow = {};
for (const name of ['same_ends', 'snapshot'])
    vm.runInNewContext(fs.readFileSync(`app/native_${name}.js`, 'utf8'), {
        window: snapshotWindow,
    });
vm.runInNewContext(fs.readFileSync('app/native_snapshot_parts.js', 'utf8'), {
    window: snapshotWindow,
});
const paintWindow = {};
vm.runInNewContext(fs.readFileSync('app/native_same_ends.js', 'utf8'), { window: paintWindow });
vm.runInNewContext(fs.readFileSync('app/native_presentation_reuse.js', 'utf8'), {
    window: paintWindow,
});
// The page reader's partition from the body's units (litrynPaintUnits) equals its partition of
// the whole body (litrynPaintParts): the same definitions, pages and text around them, and each
// page keyed by its paint's units (its lead, lines and the rest after each), whose texts in order
// are its svg element.
function paintFromUnits(sectionsBytes) {
    const bytes = Buffer.from(sectionsBytes),
        body = sections(bytes).body.toString(),
        end = 48 + sections(bytes).body.length;
    const units = sectionUnits(sectionsBytes)
        .filter((u) => u.end > u.start && u.end <= end)
        .map((u) => {
            const text = bytes.subarray(u.start, u.end).toString();
            return { key: createHash('sha256').update(text).digest('hex'), text, kind: u.kind };
        });
    const fromUnits = paintWindow.litrynPaintUnits(units);
    assert(fromUnits, 'Body units have the page layout');
    const begin = body.indexOf('<article id="document"'),
        content = body.indexOf('>', begin) + 1,
        close = body.indexOf('</article>', content);
    const whole = paintWindow.litrynPaintParts(body.slice(content, close));
    assert.equal(fromUnits.head, body.slice(0, content));
    assert.equal(fromUnits.tail, body.slice(close));
    assert.equal(fromUnits.definitions, whole.definitions);
    // Compared as text: the partitions are the script's own objects, of another realm.
    assert.equal(
        JSON.stringify(fromUnits.pages.map(({ before, paint, after }) => [before, paint, after])),
        JSON.stringify(whole.pages.map(({ before, paint, after }) => [before, paint, after])),
    );
    let next = 0;
    fromUnits.pages.forEach((page, i) => {
        const at = units.findIndex((u, k) => k >= next && u.text.startsWith('<svg class="page" '));
        const own = units.slice(at, at + page.keys.length);
        assert.deepEqual(
            own.map((u) => u.key),
            [...page.keys],
        );
        const w = whole.pages[i];
        assert.equal(
            own.map((u) => u.text).join(''),
            w.before.slice(w.before.indexOf('<svg class="page" ')) +
                w.paint +
                w.after.slice(0, w.after.indexOf('</svg>') + 6),
        );
        next = at + own.length;
    });
}
// What a publication answers for the parts its sections leave out of its snapshot, as JSON.
async function answered(w, r) {
    const publication = Buffer.alloc(8);
    publication.writeBigUInt64BE(BigInt(r.publication));
    const reply = await w.request(OP.inspection, 1, 0, r.revision, publication);
    assert.equal(reply.status, 0, 'The shown publication answers');
    return reply.json;
}
// The editor's snapshot from its units (litrynSnapshotParts) equals the one parsed at once. What the
// page reads of its rows is their sums from each story's start, and what its publication answers is
// of the same texts: as many components, each in the same outermost call, and the same of them
// standing in for problems, written in the same places.
function snapshotFromParts(sectionsBytes, answer) {
    const bytes = Buffer.from(sectionsBytes),
        part = sections(bytes),
        start = 48 + part.body.length,
        end = start + part.snapshot.length;
    const parts = sectionUnits(sectionsBytes)
        .filter((u) => u.start >= start && u.end <= end && u.end > u.start)
        .map((u) => ({ text: bytes.subarray(u.start, u.end).toString(), unit: u.kind === 3 }));
    assert.equal(parts.map((p) => p.text).join(''), part.snapshot.toString());
    const data = snapshotWindow.litrynSnapshotParts(parts),
        asWritten = JSON.stringify(JSON.parse(part.snapshot.toString()));
    assert.equal(JSON.stringify(data), asWritten, 'Snapshot from units');
    const read = snapshotWindow.litrynSnapshot(data),
        told = snapshotWindow.litrynInspection(read, JSON.parse(answer)),
        rows = snapshotRows(data);
    assert.deepEqual(
        rows.targets.map((_, i) => [...read.texts.target(i)]),
        rows.targets,
        'Where each target stands',
    );
    assert.deepEqual(
        [read.texts.targets, read.texts.components, read.texts.standins],
        [rows.targets.length, rows.components, rows.standins.length],
    );
    assert.deepEqual(
        rows.standins.map(([i]) => [i, ...read.texts.standin(i)]),
        rows.standins,
    );
    let first = 0;
    const listed = new Map(rows.calls.map(([self, ...of]) => [self, of]));
    const written = told.stories.flatMap(({ components, calls }) => {
        const base = first,
            outermost = [];
        first += components.length;
        for (const [i, [, , parent, end]] of components.entries()) {
            // One that belongs to none, or to one that is over before it, is told by itself.
            if (parent === null || components[parent][3] <= i)
                assert.deepEqual(listed.get(base + i), [
                    base + end,
                    parent === null ? null : base + parent,
                ]);
            outermost.push(parent === null ? [base + i, base + end] : outermost[parent]);
            assert.deepEqual([...read.texts.outermost(base + i)], outermost[i]);
        }
        return components.flatMap(([call], i) => {
            const [start, length] = calls[call].invocation.map(Number);
            return calls[call].problem ? [[base + i, length ? start : 0, length]] : [];
        });
    });
    assert.equal(first, rows.components);
    assert.deepEqual(rows.standins, written, 'The calls standing in for problems');
    // Admitting it leaves it as it was: the editor reads it again for the inspector.
    assert.equal(JSON.stringify(data), asWritten);
}
const executable = path.resolve(process.argv[2]),
    inspection = path.resolve(process.argv[3]);
const fonts = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
);
const worker = (reuse, plans) => {
    const names = { LITRYN_PUBLICATION_REUSE: reuse, LITRYN_NATIVE_PLAN_REUSE: plans };
    const saved = Object.keys(names).map((name) => [name, process.env[name]]);
    Object.assign(process.env, names);
    const w = new EditorWorker(executable, ['Tinos', ...fonts]);
    for (const [name, value] of saved)
        if (value === undefined) delete process.env[name];
        else process.env[name] = value;
    return w;
};
const { default: createModule } = await import(
    pathToFileURL(path.join(inspection, 'litryn_inspection.mjs'))
);
const create = async (...options) => readerModule(await createModule(...options));
// Everything but the diagnostic reuse counters, which differ by design. A row that shows nothing of
// the source stands anywhere in it: of where the rows' sources start only what they say with it is
// compared, where each call that stands in for a problem is written.
function snapshotFacts(snapshot) {
    const data = JSON.parse(snapshot.toString());
    data.standins = snapshotRows(data).standins;
    data.native.edits = data.native.edits.map((row) => row && row.toSpliced(1, 1));
    for (const story of data.stories) delete story.start;
    delete data.planReuse;
    delete data.shapeReuse;
    delete data.storyReuse;
    delete data.pageReuse;
    delete data.paragraphEdits;
    delete data.optimizerCpu;
    return data;
}
async function pointQueries(wire, flat) {
    const results = [];
    for (const packet of [wire, flat]) {
        const e = await create(),
            at = e._malloc(packet.length);
        e.HEAPU8.set(packet, at);
        assert.equal(e._litryn_inspection_load(at, packet.length), 0, 'Reader import');
        e._free(at);
        const answers = [],
            pages = e._litryn_inspection_count_field(0);
        for (let page = 0; page < pages; page += 1 + (pages >> 3)) {
            const width = Number(e._litryn_inspection_page_box_field(page, 0)) / 2 ** 32,
                height = Number(e._litryn_inspection_page_box_field(page, 1)) / 2 ** 32;
            for (let i = 1; i < 12; i++)
                for (let j = 1; j < 12; j++) {
                    const status = e._litryn_edit_pointer(
                        -1,
                        page,
                        (width * i) / 12,
                        (height * j) / 12,
                        -1,
                    );
                    answers.push(status, status ? -1 : e._litryn_edit_outcome());
                    if (!status && e._litryn_edit_outcome()) {
                        const stop = e._litryn_edit_stop();
                        answers.push(stop, e._litryn_edit_stop_field(stop, 0));
                        answers.push(e._litryn_edit_stop_field(stop, 7));
                    }
                }
        }
        e._litryn_inspection_retire();
        results.push(answers);
    }
    assert.deepEqual(results[0], results[1], 'Rebound and flat readers answer identically');
    return results[0];
}
// Where each run of lines' units are in a publication packet: after two, per page its own unit, and
// per run its own and one per line.
const packetRuns = (units) => {
    const runs = [];
    let unit = 2;
    for (let i = Number(units[0].readBigUInt64LE(64)); i--; ) {
        const { length, lines } = pageUnit(units[unit]);
        assert.equal(units[unit++].length, length, "A page's own unit");
        for (const count of lines) {
            const start = unit;
            unit += 1 + count;
            runs.push({ start, end: unit });
        }
    }
    assert.equal(unit, units.length, 'Packet units laid out by page, run and line');
    return runs;
};
// What a generation answers a pointer: on a grid of each page, the page-wide query, the
// frame-narrowed one the editor sends on a page with a transformed frame, for the first frames,
// and the one of a selection begun at the first stop or the last, kept to its text. A changed-run
// load must answer as the complete load does.
function pointerAnswers(module, generation) {
    const answers = [],
        pages = module._litryn_inspection_count_field(generation, 0),
        frames = [0, 1, 2, 3, 4, 5],
        ends = [0, module._litryn_edit_stop_count(generation) - 1];
    const read = (status) => {
        answers.push(status, status ? -1 : module._litryn_edit_outcome(generation));
        if (!status && module._litryn_edit_outcome(generation)) {
            const stop = module._litryn_edit_stop(generation);
            answers.push(stop, module._litryn_edit_stop_field(generation, stop, 0));
            answers.push(module._litryn_edit_stop_field(generation, stop, 7));
        }
    };
    for (let page = 0; page < pages; page++) {
        const width =
                Number(module._litryn_inspection_page_box_field(generation, page, 0)) / 2 ** 32,
            height =
                Number(module._litryn_inspection_page_box_field(generation, page, 1)) / 2 ** 32;
        for (let i = 1; i < 8; i++)
            for (let j = 1; j < 8; j++) {
                const x = (width * i) / 8,
                    y = (height * j) / 8;
                for (const frame of [-1, ...frames])
                    read(module._litryn_edit_pointer(generation, frame, page, x, y, -1));
                for (const end of ends)
                    read(module._litryn_edit_pointer(generation, -1, page, x, y, end));
            }
    }
    return answers;
}
// The frame's own matching of runs to the base's (app/native_packet.js).
const geometry = {};
{
    const source = fs.readFileSync('app/native_packet.js', 'utf8');
    vm.runInNewContext(source, {
        window: geometry,
    });
}
// One reader module across a scenario's publications, as the editor keeps it: each publication
// loads completely and by its changed runs of lines from the last one, and both must hold the same
// records. How many runs' units the second read.
function changedRunReader(module) {
    let base = null;
    const put = (parts) => {
        const size = parts.reduce((n, part) => n + part.length, 0),
            at = module._malloc(size);
        let cursor = at;
        for (const part of parts) {
            module.HEAPU8.set(part, cursor);
            cursor += part.length;
        }
        return [at, size];
    };
    return (sectionsBytes) => {
        const bytes = Buffer.from(sectionsBytes),
            units = sectionUnits(sectionsBytes)
                .filter((u) => u.kind === 2)
                .map((u) => bytes.subarray(u.start, u.end)),
            runs = packetRuns(units),
            packet = geometry.litrynDecodedPages({
                packetLength: units.reduce((total, u) => total + u.length, 0),
                packetUnits: units.map((bytes) => ({
                    bytes,
                    key: createHash('sha256').update(bytes).digest('hex'),
                })),
            }),
            layout = packet.layout;
        assert.deepEqual(
            [...layout.starts].map((start, i) => ({ start, end: layout.ends[i] })),
            runs,
        );
        let [at, size] = put(units);
        assert.equal(module._litryn_inspection_load(at, size, 0, 0, 0), 0, 'Complete reader load');
        module._free(at);
        const complete = module._litryn_inspection_generation();
        if (!base) {
            base = { generation: complete, layout, units };
            return runs.length;
        }
        const { units: sent, taken } = geometry.litrynChangedPacket(packet, base.layout);
        // What is left out is what the base has, unit for unit.
        const was = packetRuns(base.units),
            left = new Set();
        let read = 0;
        runs.forEach(({ start, end }, i) => {
            if (taken[i] === 0xffffffff) return void ++read;
            const from = was[taken[i]];
            assert.equal(from.end - from.start, end - start);
            for (let k = 0; k < end - start; ++k) {
                assert(units[start + k].equals(base.units[from.start + k]), 'A run taken unproved');
                left.add(start + k);
            }
        });
        assert.deepEqual(
            [...sent],
            units.filter((_, i) => !left.has(i)),
        );
        // As the editor does once an edit commits: the shown publication retires before the next
        // one loads, answering no query, and stays only as the base of that load.
        module._litryn_inspection_retire(base.generation);
        assert.notEqual(
            module._litryn_inspection_point(base.generation, 0, 0, 0),
            0,
            'A retired generation answers no query',
        );
        [at, size] = put(sent);
        const map = module._malloc(taken.length * 4 || 4);
        new Uint32Array(module.HEAPU8.buffer, map, taken.length).set(taken);
        const changedLoad = () =>
            module._litryn_inspection_load(at, size, base.generation, map, taken.length);
        const status = changedLoad();
        assert.equal(status, 0, 'Changed-run reader load from the retired base');
        const changed = module._litryn_inspection_generation();
        assert.notEqual(changedLoad(), 0, 'A base serves one load: the new generation is next');
        module._free(at);
        module._free(map);
        assert.equal(
            module._litryn_inspection_same(changed, complete),
            1,
            "A changed-run load holds the complete packet's records",
        );
        assert.deepEqual(
            pointerAnswers(module, changed),
            pointerAnswers(module, complete),
            'A changed-run load answers pointers as the complete load does',
        );
        module._litryn_inspection_retire(complete);
        base = { generation: changed, layout, units };
        return read;
    };
}
// A publication's complete file has the snapshot of its sections with what it answers for the rest,
// but for which publication and evaluation it is.
async function completeFile(w, file, revision) {
    const r = await w.request(OP.prepare_sections, 1, 0, revision),
        answer = JSON.parse(await answered(w, r)),
        complete = await w.request(OP.prepare, 1, 0, revision);
    assert.equal(complete.renderStatus, 0, complete.diagnostic);
    const facts = (snapshot, told) => {
        const data = snapshotFacts(snapshot);
        if (told) {
            data.source = told.source;
            data.stories.forEach((story, i) => Object.assign(story, told.stories[i]));
        }
        for (const owner of [data, ...data.stories]) delete owner.evaluation;
        delete data.publication;
        delete data.native.packet;
        return data;
    };
    const written = complete.html.match(
        /<script type="application\/json" id="snapshot">([\s\S]*?)<\/script>/,
    )[1];
    assert.deepEqual(
        facts(written),
        facts(sections(r.sections).snapshot, answer),
        `${file}: the complete file's snapshot is its sections' with their answer`,
    );
}
// `files` are the project paths its images name, read beside the example.
async function scenario(file, edits, files = []) {
    const source = fs.readFileSync(file, 'utf8');
    const workers = [worker('off', 'off'), worker('on', 'on'), worker('verify', 'on')];
    const totals = [];
    const load = changedRunReader(await createModule());
    try {
        let revision = 1,
            sequence = 1;
        for (const w of workers) {
            const bytes = Buffer.from(source);
            const opened = await w.request(OP.open, 1, 0, 0, bytes);
            assert.equal(opened.status, 0);
            for (const name of files) {
                const at = Buffer.from(name),
                    head = Buffer.alloc(8);
                head.writeBigUInt64BE(BigInt(at.length));
                const png = fs.readFileSync(path.join(path.dirname(file), name));
                const supplied = await w.request(
                    OP.library_supply,
                    1,
                    0,
                    1,
                    Buffer.concat([head, at, png]),
                );
                assert.equal(supplied.status, 0);
            }
            assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        }
        const publish = async (label, check) => {
            const replies = [];
            for (const w of workers) {
                const r = await w.request(19, 1, 0, revision);
                assert.equal(r.renderStatus, 0, `${file} ${label} ${r.diagnostic}`);
                r.inspection = await answered(w, r);
                replies.push(r);
            }
            const [cold, warm, checked] = replies;
            // Units a response refers to in order from one earlier response stay one view, so
            // the views grow with the changed ranges and are never joined for their count.
            const views = warm.sectionView.parts;
            assert(
                !views.some(
                    (p, i) =>
                        i &&
                        views[i - 1].bytes.buffer === p.bytes.buffer &&
                        views[i - 1].bytes.byteOffset + views[i - 1].bytes.length ===
                            p.bytes.byteOffset,
                ),
                `${file} ${label}: contiguous views are one`,
            );
            for (const r of [warm, checked]) {
                const a = sections(cold.sections),
                    b = sections(r.sections);
                assert(a.body.equals(b.body), `${file} ${label}: paint equals cold`);
                assert(a.packet.equals(b.packet), `${file} ${label}: packet equals cold`);
                const reusable = (sectionsBytes) =>
                    sectionUnits(sectionsBytes)
                        .filter((u) => u.kind === 1 || u.kind === 2 || u.kind === 5)
                        .map((u) => [u.kind, u.end - u.start]);
                assert.deepEqual(
                    reusable(r.sections),
                    reusable(cold.sections),
                    `${file} ${label}: directory equals cold`,
                );
                assert.deepEqual(
                    snapshotFacts(b.snapshot),
                    snapshotFacts(a.snapshot),
                    `${file} ${label}: snapshot equals cold`,
                );
                assert.equal(
                    r.inspection,
                    cold.inspection,
                    `${file} ${label}: text, source mappings and contexts equal cold`,
                );
                assert.equal(r.source, cold.source);
                // A warm edit may skip the sizing pass when its counts prove exact; only the
                // pass count differs. Everything published equals cold.
                assert.deepEqual({ ...r.flow, passes: 0 }, { ...cold.flow, passes: 0 });
            }
            snapshotFromParts(warm.sections, warm.inspection);
            paintFromUnits(warm.sections);
            const wire = sections(warm.sections).packet,
                flat = Buffer.from(flatPacket(wire));
            await pointQueries(wire, flat);
            const loadedRuns = load(warm.sections);
            const bytes = sectionUnits(warm.sections).reduce((n, u) => n + u.end - u.start, 0);
            // Pages whose paint changed: each page's svg is its units, from the one opening it
            // through its lines (kind 5) and the rest after each (kind 1).
            const paint = (r) => {
                const whole = Buffer.from(r.sections),
                    pages = [];
                let page = null;
                for (const u of sectionUnits(r.sections)) {
                    const unit = whole.subarray(u.start, u.end);
                    if (u.kind === 1 && unit.toString('latin1', 0, 18) === '<svg class="page" ')
                        pages.push((page = [unit]));
                    else if (page && (u.kind === 1 || u.kind === 5)) page.push(unit);
                    else page = null;
                }
                return pages.map((units) => Buffer.concat(units));
            };
            const now = paint(warm);
            const changed = now.flatMap((unit, i) =>
                previousPaint?.[i]?.equals(unit) ? [] : [i + 1],
            );
            check?.(warm, changed);
            previousPaint = now;
            totals.push({
                label,
                bytes,
                reused: warm.sectionReusedBytes,
                changedPages: changed.length,
                loadedRuns,
                // An image scenario's sections, for the wire's size against its files'.
                sections: files.length ? Buffer.from(warm.sections) : null,
            });
            return warm;
        };
        let previousPaint = null;
        await publish('cold');
        for (const { label, at, text = '', remove = 0, undo = false, command, check } of edits) {
            for (const w of workers) {
                const r = undo
                    ? await w.request(4, 1, sequence + 1, revision)
                    : command
                      ? await w.request(command.op, 1, sequence + 1, revision, command.payload)
                      : await w.request(
                            2,
                            1,
                            sequence + 1,
                            revision,
                            encodeChanges([{ from: at(source), to: at(source) + remove, text }]),
                            1,
                        );
                assert.equal(r.status, 0, label);
            }
            sequence++;
            revision++;
            await publish(label, check);
        }
        await completeFile(workers[0], file, revision);
    } finally {
        for (const w of workers) w.close();
    }
    console.log(JSON.stringify({ file, totals }));
    return totals;
}
const start = (needle) => (source) => source.indexOf(needle);
const report = await scenario('tests/fixtures/flow/uniform-report.litryn', [
    { label: 'one-character', at: start('Continuation places'), text: 'Z' },
    { label: 'undo', undo: true },
    { label: 'placement', at: start('Continuation places'), text: '\\blankline\n\n' },
    { label: 'undo-placement', undo: true },
    {
        label: 'line-added',
        at: start('Continuation places'),
        text: 'with enough inserted words to lengthen this paragraph by a whole line ',
    },
]);
const row = (label) => report.find((r) => r.label === label);
assert(
    row('one-character').reused > row('one-character').bytes * 0.8,
    'A one-character edit keeps every other page',
);
assert(row('undo').reused > row('undo').bytes * 0.8, 'Undo returns to retained bytes');
// Several stories on a page, images, figures, generated pages, rules and headings.
const prose = (source) => {
    const lines = source.split('\n').filter((line) => !line.startsWith('--'));
    const phrase = lines.join('\n').match(/[A-Z][a-z]+ [a-z]+ [a-z]+ [a-z]+/)[0];
    return source.indexOf(phrase);
};
const end = { label: 'one-character', at: prose, text: 'Z' };
for (const file of ['typography-styles', 'publishing-keeps', 'continuation', 'technical-article'])
    await scenario(`examples/${file}.litryn`, [end, { label: 'undo', undo: true }]);
const fieldNotes = await scenario(
    'examples/field-notes.litryn',
    [
        { label: 'one-character', at: start('The river begins here'), text: 'Z' },
        { label: 'undo', undo: true },
        { label: 'placement', at: start('The river begins here'), text: '\\blankline\n\n' },
        { label: 'undo-placement', undo: true },
        { label: 'later-character', at: start('The pale strip makes'), text: 'Z' },
        { label: 'undo-later', undo: true },
    ],
    ['resources/river.png'],
);
// A file's picture travels once (PUBLISHING "Update transport"): placed on three pages it
// is one definition, before the pages, that each placement refers to by its digest, and a
// keystroke sends it on neither wire, worker to host nor host to browser.
{
    // 600 by 400 pixels of noise, stored: its base64 can hide in no other unit.
    const width = 600,
        height = 400,
        rows = Buffer.alloc((width * 3 + 1) * height);
    let seed = 12345;
    for (let i = 0; i < rows.length; i++) {
        seed = (seed * 1103515245 + 12345) >>> 0;
        rows[i] = i % (width * 3 + 1) ? seed >>> 24 : 0;
    }
    const chunk = (type, data) => {
        const head = Buffer.alloc(8),
            crc = Buffer.alloc(4);
        head.writeUInt32BE(data.length);
        head.write(type, 4, 'latin1');
        crc.writeUInt32BE(zlib.crc32(Buffer.concat([head.subarray(4), data])));
        return Buffer.concat([head, data, crc]);
    };
    const ihdr = Buffer.alloc(13);
    ihdr.writeUInt32BE(width);
    ihdr.writeUInt32BE(height, 4);
    ihdr.set([8, 2, 0, 0, 0], 8);
    const png = Buffer.concat([
        Buffer.from('89504e470d0a1a0a', 'hex'),
        chunk('IHDR', ihdr),
        chunk('IDAT', zlib.deflateSync(rows, { level: 0 })),
        chunk('IEND', Buffer.alloc(0)),
    ]);
    const directory = temporaryDirectory('litryn-image-transport-');
    const file = path.join(directory, 'transport.litryn');
    const place = (name) =>
        `\\page(${name}, width: 6in, height: 8in){\n \\image("noise.png", x: 1in, y: 1in, width: 4in)\n${
            name === 'one' ? ' \\frame(text, x: 1in, y: 5in, width: 4in, height: 2in)\n' : ''
        }}\n`;
    fs.writeFileSync(path.join(directory, 'noise.png'), png);
    fs.writeFileSync(
        file,
        '\\style(note, font-size: 10pt, leading: 13pt)\n' +
            '\\story(notes, through: [text]){\\block(note){\nThe river begins here, under noise.\n}}\n' +
            ['one', 'two', 'three'].map(place).join(''),
    );
    let transport;
    try {
        transport = await scenario(
            file,
            [
                { label: 'one-character', at: start('The river begins here'), text: 'Z' },
                { label: 'undo', undo: true },
            ],
            ['noise.png'],
        );
    } finally {
        fs.rmSync(directory, { recursive: true, force: true });
    }
    const encoded = png.toString('base64'),
        digest = createHash('sha256').update(png).digest('hex');
    const count = (text, needle) => text.split(needle).length - 1;
    const body = (bytes) => sections(bytes).body.toString('latin1');
    const cold = transport[0];
    assert.equal(count(body(cold.sections), encoded), 1, 'one definition of the file');
    assert.equal(count(body(cold.sections), `href="#litryn-image-${digest}"`), 3);
    assert.equal(count(body(cold.sections), `<symbol id="litryn-image-${digest}"`), 1);
    for (let k = 1; k < transport.length; k++) {
        const { label, bytes, reused, sections: now } = transport[k];
        const worker = bytes - reused,
            browser = sectionsDelta(transport[k - 1].sections, 1, now).bytes.length;
        console.log(JSON.stringify({ label, png: png.length, worker, browser }));
        assert(worker < png.length / 4, `${label}: the worker sends ${worker} bytes`);
        assert(browser < png.length / 4, `${label}: the browser receives ${browser} bytes`);
    }
}
// The page box Properties writes (LANGUAGE §5, §7): the paper's colour, which only the
// preview paints, the slug and one bleed edge of a paginate, each a command, warm equal to cold.
const identity = (field, value) => {
    const head = Buffer.alloc(8);
    head.writeBigUInt64BE(BigInt(field));
    return { op: OP.document_identity, payload: Buffer.concat([head, Buffer.from(value)]) };
};
const bleedEdge = (flow, edge, numerator, denominator) => {
    const tail = Buffer.alloc(32);
    tail.writeBigUInt64BE(BigInt(9 + edge));
    tail.writeBigUInt64BE(BigInt(numerator), 8);
    tail.writeBigUInt64BE(BigInt(denominator), 16);
    return { op: OP.flow_set, payload: Buffer.concat([nameBytes(flow), tail]) };
};
// The essay uses the document's aligned footer on its second page. The notes have
// their own list on two pages. Editing either definition and Undo change only its copies.
const footers =
    (pages, word = 'Notes') =>
    (r, changed) => {
        assert.deepEqual(r.problems, []);
        assert.deepEqual(changed, pages);
        const stories = JSON.parse(r.inspection).stories.map((s) =>
            Buffer.from(s.text, 'hex').toString(),
        );
        assert.deepEqual(
            stories.filter((s) => /^(Page |•)/.test(s)),
            ['Page 2', `•${word}, page 4`, `•${word}, page 5`],
        );
    };
await scenario('examples/page-settings.litryn', [
    {
        label: 'align-footer',
        at: start('end){Page'),
        remove: 3,
        text: 'start',
        check: footers([2]),
    },
    { label: 'undo-align-footer', undo: true, check: footers([2]) },
    {
        label: 'edit-footer-list',
        at: start('Notes, page'),
        remove: 5,
        text: 'Draft',
        check: footers([4, 5], 'Draft'),
    },
    { label: 'undo-footer-list', undo: true, check: footers([4, 5]) },
    { label: 'paper', command: identity(7, 'white') },
    { label: 'paper-none', command: identity(7, '') },
    { label: 'undo-paper', undo: true },
    { label: 'one-character', at: start('This essay says'), text: 'Z' },
    { label: 'slug', command: identity(8, '0.25') },
    { label: 'bleed-edge', command: bleedEdge('essay', 1, 1, 8) },
    { label: 'undo-bleed', undo: true },
]);
// A side break (LANGUAGE §7): removing the second chapter's heading removes the blank page
// before it, and undo brings it back; the pages a break opens take first:. Warm equals cold.
const heading = '\\heading{Spreads}\n\n';
await scenario('examples/facing-pages.litryn', [
    { label: 'one-character', at: start('Inside and outside'), text: 'Z' },
    { label: 'undo', undo: true },
    { label: 'no-break', at: start(heading), remove: heading.length },
    { label: 'undo-break', undo: true },
    // The final block fits its hanging punctuation against the opposite edge.
    {
        label: 'change-side',
        at: start('right, space-before: 30mm'),
        remove: 'right'.length,
        text: 'page',
    },
    { label: 'undo-side', undo: true },
]);
// A written page before side breaks: lengthening the text before it moves it, and so the sides
// of every page after it, which sizing settles; warm equals cold through the edit and its undo.
await scenario('tests/fixtures/side-settling.litryn', [
    {
        label: 'written-page-moves',
        at: start('One.'),
        text: 'More words fill the first page until it runs on. '.repeat(30),
    },
    { label: 'undo-move', undo: true },
    { label: 'one-character', at: start('Four.'), text: 'Z' },
]);
await scenario('tests/fixtures/spread-settling.litryn', [
    {
        label: 'spread-moves',
        at: start('One.'),
        text: 'More words fill the first page until it runs on. '.repeat(30),
    },
    { label: 'undo-spread-move', undo: true },
    { label: 'spread-character', at: start('Three.'), text: 'Z' },
]);
// A page break after a written page, with a binding: the pass that settles the written page's
// place fits all the text and keeps its pages, before and after the text before it grows.
await scenario('tests/fixtures/break-settling.litryn', [
    { label: 'break-character', at: start('Third.'), text: 'Z' },
    {
        label: 'break-moves',
        at: start('First paragraph.'),
        text: 'More words fill the first page until it runs on. '.repeat(30),
    },
    { label: 'undo-break-move', undo: true },
]);
// Page producers without ids are @paginateN and @pageN in source order: a paginate written before
// them renumbers every one, and warm equals cold through it, typing and both undos.
await scenario('tests/fixtures/idless-producers.litryn', [
    { label: 'paginate-before', at: start('\\paginate{\nOne.'), text: '\\paginate{Zero.}\n' },
    // Offsets are the fixture's: the paginate written before shifts the text after it.
    {
        label: 'idless-character',
        at: (source) => source.indexOf('Three.') + '\\paginate{Zero.}\n'.length,
        text: 'Z',
    },
    { label: 'undo-character', undo: true },
    { label: 'undo-paginate', undo: true },
]);
// Any number of stories: 4100 in one publication, each placed in a frame of the one page, its
// snapshot read from units equal to the whole and admitted.
{
    const w = worker('on', 'on');
    try {
        const count = 4100;
        let frames = '',
            stories = '';
        for (let k = 0; k < count; ++k) {
            frames += `\\frame(f${k}, x: 1pt, y: 1pt, width: 20pt, height: 20pt)`;
            stories += `\\story(s${k}, through: [f${k}]){x}\n`;
        }
        const bytes = Buffer.from(`\\page(p, size: a6){${frames}}\n${stories}`);
        assert.equal((await w.request(OP.open, 1, 0, 0, bytes)).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        const r = await w.request(19, 1, 0, 1);
        assert.equal(r.renderStatus, 0, r.diagnostic);
        const shown = JSON.parse(sections(r.sections).snapshot.toString()).stories;
        assert.equal(shown.length, count);
        snapshotFromParts(r.sections, await answered(w, r));
    } finally {
        w.close();
    }
}
// The article's pages also paint furniture from other stories. Tuples are relative to each
// frame's own draws, and a run's records to what its text comes to before it, so an edit that
// moves no page break changes only the edited page, and the reader reads only its lines. The
// report's pages are alike: undone, the page is one the reader has.
for (const [rows, label, runs] of [
    [report, 'one-character', 1],
    [report, 'undo', 0],
    [fieldNotes, 'later-character', 1],
    [fieldNotes, 'undo-later', 1],
]) {
    const { changedPages, loadedRuns } = rows.find((r) => r.label === label);
    assert.equal(changedPages, 1, `${label}: only the edited page's paint changes`);
    assert.equal(loadedRuns, runs, `${label}: the runs of lines the reader reads`);
}
console.log('PASS warm page reuse equals cold recomputation: paint, packet, snapshot, hit tests');
