// Actual worker observation and deterministic publication parity, then collector
// negative controls based on those actual records (not invented timing samples).
import assert from 'node:assert/strict';
import path from 'node:path';
import fs from 'node:fs/promises';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import {
    serializationRecord,
    serializationPrefix,
    currentSerialization,
} from './editor_serialization_observation.mjs';
import { fixtures } from './editor_prose_fixtures.mjs';
import { storySource } from './story_fixture.mjs';
const [binary, parentBinary, evidence] = process.argv.slice(2);
assert(binary);
async function run(enabled, row, executable = binary, label = enabled ? 'on' : 'off') {
    if (enabled) process.env.LITRYN_SERIALIZATION_PROFILE = '1';
    else delete process.env.LITRYN_SERIALIZATION_PROFILE;
    const w = new EditorWorker(path.resolve(executable), [
        '--evaluate',
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
            path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
        ),
    ]);
    const raw = [];
    let rawBytes = 0;
    if (evidence)
        w.child.stdout.on('data', (b) => {
            rawBytes += b.length;
            assert(rawBytes < 134217728);
            raw.push(b);
        });
    let text = '';
    w.child.stderr.on('data', (b) => {
        text += b;
        assert(text.length < 262144);
    });
    const responses = [];
    try {
        const req = async (...args) => {
            const r = await w.request(...args);
            responses.push(r);
            return r;
        };
        assert.equal((await req(1, 1, 0, 0, Buffer.from(row.source))).status, 0);
        await req(8, 1, 1, 1);
        // Section updates of the one publication: initial, edited, undone and repeated.
        await req(19, 1, 0, 1);
        const at = row.source.indexOf('\n\n') + 2;
        await req(2, 1, 2, 1, encodeChanges([{ from: at, to: at, text: 'Z' }]), 1);
        await req(19, 1, 0, 2);
        await req(4, 1, 3, 2);
        await req(19, 1, 0, 3);
        await req(19, 1, 0, 3);
    } finally {
        const closed = new Promise((resolve) => w.child.once('close', resolve));
        w.close();
        await closed;
    }
    if (evidence) {
        await fs.writeFile(
            path.join(evidence, row.name + '-' + label + '.bin'),
            Buffer.concat(raw),
            { flag: 'wx' },
        );
        await fs.writeFile(path.join(evidence, row.name + '-' + label + '.stderr'), text, {
            flag: 'wx',
        });
    }
    const records = text
        .split('\n')
        .filter((l) => l.startsWith(serializationPrefix))
        .map(serializationRecord);
    if (enabled) assert(records.length > 0);
    else assert.equal(records.length, 0);
    return { responses, records };
}
function stable(r) {
    // These exact existing fields carry time; all other response fields and the
    // sections payload remain literal. This is NOT whole-wire-frame equality.
    const copy = structuredClone(r);
    delete copy.commandCpuUs;
    if (copy.usage) delete copy.usage.cpuUs;
    return copy;
}
for (const name of ['varied-prose-1', 'varied-prose-100', 'repeated-words-128-off']) {
    const row = fixtures().find((r) => r.name === name);
    const off = await run(false, row),
        on = await run(true, row);
    assert.deepEqual(
        on.responses.map(stable),
        off.responses.map(stable),
        name + ' OFF/ON output equality',
    );
    if (parentBinary) {
        const parent = await run(false, row, parentBinary, 'parent');
        assert.deepEqual(
            off.responses.map(stable),
            parent.responses.map(stable),
            name + ' parent/OFF output equality',
        );
    }
    // A refused composition is observed without entering serialization stages.
    for (const failed of on.records.filter((r) => r.result !== 0)) {
        assert.equal(failed.entered, 0);
        assert.equal(failed.valid, 0);
        assert.equal(failed.parentUs, 0);
    }
    const r = on.records.find((r) => r.entered === 62 && r.result === 0);
    const expected = {
        document: r.document,
        revision: r.revision,
        previousPublication: '0',
        artifact: { publication: r.publication },
    };
    currentSerialization([r], expected, 'native', r.parentUs);
    assert.throws(() =>
        currentSerialization(
            [r],
            { ...expected, previousPublication: r.publication },
            'native',
            r.parentUs,
        ),
    );
    for (const invalid of [
        [],
        [r, r],
        [{ ...r, op: 6 }],
        [{ ...r, document: '999' }],
        [{ ...r, revision: '999' }],
        [{ ...r, publication: '999' }],
        [{ ...r, valid: 0 }],
        [{ ...r, result: 1 }],
        [{ ...r, clock: 'emscripten-elapsed' }],
        [{ ...r, us: [r.parentUs + 1, 0, 0, 0, 0, 0] }],
    ])
        assert.throws(() => currentSerialization(invalid, expected, 'native', r.parentUs));
    assert.throws(() =>
        serializationRecord(serializationPrefix + JSON.stringify({ ...r, unit: 'ms' })),
    );
    console.log(
        'PASS serialization observer, identity/clock negative controls and literal payload parity: ' +
            name,
    );
}
// Exhaust the real per-worker capture budget, continuing native edits afterward.
process.env.LITRYN_SERIALIZATION_PROFILE = '1';
const capped = new EditorWorker(path.resolve(binary), [
    '--evaluate',
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
    ),
]);
let capture = '';
capped.child.stderr.on('data', (b) => {
    capture += b;
    assert(capture.length < 262144);
});
try {
    const cappedSource = storySource('', 'Text');
    const cappedAt = cappedSource.indexOf('Text');
    await capped.request(1, 1, 0, 0, Buffer.from(cappedSource));
    await capped.request(8, 1, 1, 1);
    let revision = 1,
        sequence = 1;
    for (let i = 0; i < 258; i++) {
        const r = await capped.request(19, 1, 0, revision);
        assert.equal(r.renderStatus, 0);
        const e = await capped.request(
            2,
            1,
            ++sequence,
            revision,
            encodeChanges([{ from: cappedAt, to: cappedAt + 1, text: i % 2 ? 'T' : 'A' }]),
            1,
        );
        assert.equal(e.status, 0);
        revision = Number(e.revision);
    }
} finally {
    const closed = new Promise((resolve) => capped.child.once('close', resolve));
    capped.close();
    await closed;
}
const bounded = capture
    .split('\n')
    .filter((l) => l.startsWith(serializationPrefix))
    .map(serializationRecord);
assert.equal(bounded.length, 256);
assert(bounded.every((r, i) => !i || BigInt(r.request) > BigInt(bounded[i - 1].request)));
console.log('PASS actual 256-record cap; subsequent edits/renders remain successful');
