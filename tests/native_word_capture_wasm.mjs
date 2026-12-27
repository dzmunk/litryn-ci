import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { pathToFileURL } from 'node:url';
import { readerModule } from './inspection_reader.mjs';
import { inspectionAbi } from '../tools/inspection_abi.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const directory = temporaryDirectory('litryn-word-capture-');
try {
    const packet = path.join(directory, 'frame.bin');
    const answers = path.join(directory, 'answers.txt');
    const native = spawnSync(
        process.argv[2],
        [process.argv[4] || '--word-packet', packet, answers],
        { encoding: 'utf8' },
    );
    assert.equal(native.status, 0, native.stdout + native.stderr);
    const bytes = await fs.readFile(packet);
    assert.equal(bytes[3], 16);
    const rows = (await fs.readFile(answers, 'utf8'))
        .trim()
        .split('\n')
        .map((row) => row.split(' ').map(BigInt));
    const { default: createModule } = await import(
        pathToFileURL(path.resolve(process.argv[3], 'litryn_inspection.mjs'))
    );
    const create = async (...options) => readerModule(await createModule(...options));
    const modules = [await create(), await create()];
    const load = (module, data) => {
        const pointer = module._malloc(data.length);
        module.HEAPU8.set(data, pointer);
        const result = module._litryn_inspection_load(pointer, data.length);
        module._free(pointer);
        return result;
    };
    const geometry = process.argv[4]?.startsWith('--page-')
        ? (await fs.readFile(answers + '.geometry', 'utf8'))
              .trim()
              .split('\n')
              .map((row) => row.split(' '))
        : [];
    const compare = (module) => {
        for (const [kind, ...fields] of geometry) {
            const v = fields.map(BigInt);
            if (kind === 'P') {
                const [page, x, y, outcome, destination, visits] = v;
                assert.equal(
                    module._litryn_edit_point(
                        Number(page),
                        Number(x) / 4294967296,
                        Number(y) / 4294967296,
                    ),
                    0,
                );
                assert.equal(BigInt(module._litryn_edit_outcome()), outcome);
                assert.equal(BigInt(module._litryn_inspection_visits()), visits);
                if (outcome === 1n) assert.equal(BigInt(module._litryn_edit_stop()), destination);
            } else if (kind === 'M') {
                const [stop, direction, x, outcome, destination, visits] = v;
                assert.equal(module._litryn_edit_move(Number(stop), Number(direction), x), 0);
                assert.equal(BigInt(module._litryn_edit_outcome()), outcome);
                assert.equal(BigInt(module._litryn_inspection_visits()), visits);
                if (outcome === 1n) assert.equal(BigInt(module._litryn_edit_stop()), destination);
            } else {
                const [a, b, status, count, visits, ...cells] = v;
                assert.equal(BigInt(module._litryn_edit_range(Number(a), Number(b))), status);
                if (status === 0n) {
                    assert.equal(BigInt(module._litryn_inspection_count()), count);
                    assert.equal(BigInt(module._litryn_inspection_visits()), visits);
                    assert.deepEqual(
                        Array.from({ length: Number(count) }, (_, i) =>
                            BigInt(module._litryn_inspection_value(i)),
                        ),
                        cells,
                    );
                }
            }
        }
        for (const [
            stop,
            direction,
            outcome,
            destination,
            target,
            page,
            line,
            x,
            logical,
            after,
            visits,
        ] of rows) {
            assert.equal(module._litryn_edit_word_move(Number(stop), Number(direction)), 0);
            assert.equal(BigInt(module._litryn_edit_outcome()), outcome);
            assert.equal(BigInt(module._litryn_inspection_visits()), visits);
            if (outcome === 1n) {
                assert.equal(BigInt(module._litryn_edit_stop()), destination);
                assert.deepEqual(
                    [0, 1, 2, 4, 7, 8].map((field) =>
                        module._litryn_edit_stop_field(Number(destination), field),
                    ),
                    [target, page, line, x, logical, after],
                );
            }
        }
    };
    for (const module of modules) {
        assert.equal(module._litryn_inspection_abi_version(), inspectionAbi());
        assert.equal(load(module, bytes), 0);
        const pages = Number(bytes.readBigUInt64LE(64));
        for (let p = 0; p < pages; ++p)
            for (let field = 0; field < 8; ++field)
                assert.equal(
                    module._litryn_inspection_page_box_field(p, field),
                    bytes.readBigUInt64LE(136 + p * 64 + field * 8),
                );
        compare(module);
    }
    const memory = modules[1].HEAPU8.buffer;
    const growth = modules[1]._malloc(80 * 1024 * 1024);
    assert(growth);
    assert.notEqual(modules[1].HEAPU8.buffer, memory);
    modules[1]._free(growth);
    compare(modules[1]);
    modules[0]._litryn_inspection_retire();
    assert.notEqual(modules[0]._litryn_edit_word_move(Number(rows[0][0]), 1), 0);
    compare(modules[1]);
    const old = Buffer.from(bytes);
    old[3] = 7;
    assert.notEqual(load(modules[1], old), 0);
    compare(modules[1]); // Atomic refused import preserves the previous live slot.
    for (const [offset, value] of [
        [136, 0n],
        [144, 1n],
        [152, 18446744073709551615n],
        [168, 0n],
        [176, 0n],
        [184, 0n],
        [192, 8n],
    ]) {
        const corrupt = Buffer.from(bytes);
        corrupt.writeBigUInt64LE(value, offset);
        assert.notEqual(load(modules[1], corrupt), 0);
        compare(modules[1]);
    }
    if (process.argv[4] === '--page-packet') {
        // Each isolated page remains valid, but uniform source-page metadata disagrees.
        const inconsistent = Buffer.from(bytes);
        inconsistent.writeBigUInt64LE(inconsistent.readBigUInt64LE(200) + 1n, 200);
        assert.notEqual(load(modules[1], inconsistent), 0);
        compare(modules[1]);
    }
    const flags =
        136 +
        Number(bytes.readBigUInt64LE(64)) * 64 +
        Number(bytes.readBigUInt64LE(88)) * 16 +
        Number(bytes.readBigUInt64LE(96)) * 104 +
        Number(bytes.readBigUInt64LE(104)) * 8 +
        80;
    const reserved = Buffer.from(bytes);
    reserved.writeBigUInt64LE(reserved.readBigUInt64LE(flags) | 512n, flags);
    assert.notEqual(load(modules[1], reserved), 0);
    compare(modules[1]);
    modules[1]._litryn_inspection_retire();
    console.log(
        JSON.stringify({
            realFrameWordMoves: rows.length,
            paperGeometryQueries: geometry.length,
            parityPasses: 6,
            abi: inspectionAbi(),
            packet: 14,
            native: native.stdout.trim(),
        }),
    );
    if (process.argv[4] === '--page-packet') {
        const gap = spawnSync(
            process.execPath,
            [process.argv[1], process.argv[2], process.argv[3], '--page-gap-packet'],
            { encoding: 'utf8' },
        );
        assert.equal(gap.status, 0, gap.stdout + gap.stderr);
        process.stdout.write(gap.stdout);
    }
} finally {
    await fs.rm(directory, { recursive: true, force: true });
}
