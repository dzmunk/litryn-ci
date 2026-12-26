// Replays real-font point, word and range queries on one exported packet through two independent
// inspection reader modules, and compares every answer with the native writer's.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { pathToFileURL } from 'node:url';
import { readerModule } from './inspection_reader.mjs';
import { inspectionAbi } from '../tools/inspection_abi.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
const directory = temporaryDirectory('litryn-packet-replay-');
try {
    const file = path.join(directory, 'root.bin'),
        answers = path.join(directory, 'answers.txt');
    const run = spawnSync(process.argv[2], [process.argv[4] || '--root-packet', file, answers], {
        encoding: 'utf8',
    });
    assert.equal(run.status, 0, run.stdout + run.stderr);
    const bytes = await fs.readFile(file),
        rows = (await fs.readFile(answers, 'utf8'))
            .trim()
            .split('\n')
            .map((row) => {
                const [kind, ...values] = row.split(' ');
                return { kind, v: values.map(BigInt) };
            });
    const { default: createModule } = await import(
        pathToFileURL(path.resolve(process.argv[3], 'litryn_inspection.mjs'))
    );
    const create = async (...options) => readerModule(await createModule(...options));
    const engines = [await create(), await create()];
    const load = (e, b) => {
        const p = e._malloc(b.length);
        assert(p);
        e.HEAPU8.set(b, p);
        const result = e._litryn_inspection_load(p, b.length);
        e._free(p);
        return result;
    };
    const parity = (e) => {
        for (const { kind, v } of rows) {
            if (kind === 'p') {
                const [page, x, y, state, target, outcome, stop, visits] = v;
                assert.equal(
                    e._litryn_edit_point(Number(page), Number(x) / 2 ** 32, Number(y) / 2 ** 32),
                    0,
                );
                assert.equal(BigInt(e._litryn_inspection_hit_field(4)), state);
                assert.equal(BigInt(e._litryn_inspection_hit_field(5)), target);
                assert.equal(BigInt(e._litryn_edit_outcome()), outcome);
                if (outcome === 1n) assert.equal(BigInt(e._litryn_edit_stop()), stop);
                assert.equal(BigInt(e._litryn_inspection_visits()), visits);
            } else if (kind === 'r') {
                const [anchor, focus, count, visits, ...ids] = v;
                assert.equal(e._litryn_edit_range(Number(anchor), Number(focus)), 0);
                assert.equal(BigInt(e._litryn_inspection_count()), count);
                assert.equal(BigInt(e._litryn_inspection_visits()), visits);
                assert.deepEqual(
                    Array.from({ length: Number(count) }, (_, i) =>
                        BigInt(e._litryn_inspection_value(i)),
                    ),
                    ids,
                );
            } else {
                const [stop, direction, status, outcome, destination, visits] = v;
                assert.equal(
                    BigInt(e._litryn_edit_word_move(Number(stop), Number(direction))),
                    status,
                );
                if (status === 0n) {
                    assert.equal(BigInt(e._litryn_edit_outcome()), outcome);
                    if (outcome === 1n) assert.equal(BigInt(e._litryn_edit_stop()), destination);
                    assert.equal(BigInt(e._litryn_inspection_visits()), visits);
                }
            }
        }
    };
    for (const e of engines) {
        assert.equal(e._litryn_inspection_abi_version(), inspectionAbi());
        assert.equal(load(e, bytes), 0);
        parity(e);
    }
    const memory = engines[1].HEAPU8.buffer,
        p = engines[1]._malloc(80 * 1024 * 1024);
    assert(p);
    assert.notEqual(memory, engines[1].HEAPU8.buffer);
    engines[1]._free(p);
    parity(engines[1]);
    engines[0]._litryn_inspection_retire();
    assert.notEqual(engines[0]._litryn_edit_word_move(0, 1), 0);
    parity(engines[1]);
    const regions =
        136 +
        Number(bytes.readBigUInt64LE(64)) * 64 +
        (bytes.readBigUInt64LE(128) ? Number(bytes.readBigUInt64LE(72)) * 56 : 0) +
        Number(bytes.readBigUInt64LE(88)) * 16;
    // Direct story authority is bit 2 at region +80; no component contributor is fabricated.
    assert.equal(bytes.readBigUInt64LE(88), 0n);
    assert.equal(bytes.readBigUInt64LE(regions + 80), 5n);
    for (const flags of [1n, 4n, 7n, 8n]) {
        const copy = Buffer.from(bytes);
        copy.writeBigUInt64LE(flags, regions + 80);
        const e = await create();
        assert.notEqual(load(e, copy), 0);
        assert.notEqual(e._litryn_edit_point(0, 0, 0), 0);
    }
    const old = Buffer.from(bytes);
    old[3] = 8;
    assert.notEqual(load(await create(), old), 0);
    console.log(
        `PASS real root packet v12 / two reader modules: ${rows.length} point/word/range queries per replay, margin/blank cells, growth, retirement, root flags, old-v8 refusal`,
    );
} finally {
    await fs.rm(directory, { recursive: true, force: true });
}
