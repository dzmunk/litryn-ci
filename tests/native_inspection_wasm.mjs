import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { spawnSync } from 'node:child_process';
import { readerModule } from './inspection_reader.mjs';
import { inspectionAbi } from '../tools/inspection_abi.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

export async function inspectionParity(executable, assets) {
    const directory = temporaryDirectory('litryn-inspection-parity-');
    try {
        const filename = path.join(directory, 'inspection.bin');
        const result = spawnSync(executable, ['--packet', filename], { encoding: 'utf8' });
        assert.equal(result.status, 0, result.stderr);
        const bytes = await fs.readFile(filename),
            { default: createModule } = await import(
                pathToFileURL(path.resolve(assets, 'litryn_inspection.mjs'))
            );
        const create = async (...options) => readerModule(await createModule(...options));
        const engine = await create(),
            pointer = engine._malloc(bytes.length);
        // One interface version: the reader returns cli/inspection_abi.h's, and its assets record it.
        assert.equal(engine._litryn_inspection_abi_version(), inspectionAbi());
        const recorded = JSON.parse(
            await fs.readFile(path.resolve(assets, 'litryn_inspection.json'), 'utf8'),
        );
        assert.equal(recorded.abi, inspectionAbi());
        assert(!('bridge' in recorded));
        assert(pointer);
        engine.HEAPU8.set(bytes, pointer);
        assert.equal(engine._litryn_inspection_load(pointer, bytes.length), 0);
        engine._free(pointer);
        assert.equal(
            BigInt.asUintN(64, engine._litryn_inspection_identity_field(0)),
            (1n << 64n) - 1n,
        );
        let points = 0;
        // Independent exhaustive oracle, shared known geometry with native test.
        const rectangles = [
            [-10, 0, 0, 10, 0, [], true],
            [0, 0, 10, 10, 0, [0], false],
            [10, 0, 20, 10, 0, [0], false],
            [20, 0, 30, 10, 0, [3], false],
            [8, -2, 12, 3, 0, [0, 3], false],
            [0, 12, 10, 20, 0, [0], true],
            [0, 0, 10, 10, 1, [], true],
        ];
        for (let page = 0; page < 2; ++page)
            for (let y = -4; y < 23; ++y)
                for (let x = -12; x < 33; ++x) {
                    const hits = rectangles.filter(
                        (r) => r[4] === page && x >= r[0] && x < r[2] && y >= r[1] && y < r[3],
                    );
                    const ids = [...new Set(hits.flatMap((r) => r[5]))].sort((a, b) => a - b),
                        ordinary = hits.some((r) => r[6]);
                    const kind = !hits.length
                        ? 0
                        : !ids.length
                          ? 1
                          : ids.length === 1 && !ordinary
                            ? 2
                            : 3;
                    assert.equal(
                        engine._litryn_inspection_point(page, x / 4294967296, y / 4294967296),
                        0,
                    );
                    assert.equal(engine._litryn_inspection_hit_kind(), kind);
                    const editable =
                        hits.length === 1 &&
                        (hits[0] === rectangles[1] || hits[0] === rectangles[2]);
                    assert.equal(engine._litryn_inspection_hit_field(4) === 1, editable);
                    if (editable)
                        assert.equal(
                            engine._litryn_inspection_hit_field(5),
                            hits[0] === rectangles[1] ? 0 : 1,
                        );
                    assert.deepEqual(
                        Array.from({ length: engine._litryn_inspection_count() }, (_, i) =>
                            engine._litryn_inspection_value(i),
                        ),
                        ids,
                    );
                    ++points;
                }
        assert.equal(engine._litryn_inspection_select(1), 0);
        assert.equal(engine._litryn_inspection_count(), 1);
        assert.equal(engine._litryn_inspection_value(0), 1);
        assert.equal(engine._litryn_inspection_select(2), 0);
        assert.equal(engine._litryn_inspection_value(0), 2);
        assert.equal(engine._litryn_inspection_select(4), 0);
        assert.equal(engine._litryn_inspection_count(), 0);
        const second = await create(),
            p = second._malloc(bytes.length);
        second.HEAPU8.set(bytes, p);
        assert.equal(second._litryn_inspection_load(p, bytes.length - 1), 1);
        for (let length = 0; length < bytes.length; ++length)
            assert.notEqual(second._litryn_inspection_load(p, length), 0);
        for (const offset of [
            0, 4, 8, 16, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184,
            192, 264, 272, 368, 376, 384, 392, 400, 408, 416, 424, 432, 440,
        ]) {
            const changed = Buffer.from(bytes);
            changed.fill(
                offset === 16 || offset === 136 || offset === 264 ? 0 : 255,
                offset,
                offset + 8,
            );
            second.HEAPU8.set(changed, p);
            assert.notEqual(
                second._litryn_inspection_load(p, changed.length),
                0,
                'mutated field ' + offset,
            );
        }
        second.HEAPU8.set(bytes, p);
        assert.equal(second._litryn_inspection_load(p, bytes.length), 0);
        second._free(p);
        const memoryBefore = second.HEAPU8.buffer.byteLength,
            big = second._malloc(40 * 1024 * 1024);
        assert(big);
        assert(second.HEAPU8.buffer.byteLength > memoryBefore);
        second._free(big);
        assert.equal(second._litryn_inspection_point(0, 9 / 4294967296, 1 / 4294967296), 0);
        assert.equal(second._litryn_inspection_hit_kind(), 3);
        engine._litryn_inspection_retire();
        assert.notEqual(engine._litryn_inspection_select(0), 0);
        assert.equal(second._litryn_inspection_select(0), 0);
        assert.notEqual(engine._litryn_inspection_load(0, 0), 0);
        assert(
            !Object.keys(engine).some((k) =>
                /^_litryn_(?:source|wasm_demo|document|font|live|luajit)/.test(k),
            ),
        );
        second._litryn_inspection_retire();
        // Generations in one module: each load is a new number, live ones answer independently,
        // a retired, failed or never issued number refuses, and at most four are live at once.
        const shared = await createModule(),
            at = shared._malloc(bytes.length);
        shared.HEAPU8.set(bytes, at);
        const generations = [];
        for (let k = 0; k < 4; ++k) {
            assert.equal(shared._litryn_inspection_load(at, bytes.length), 0);
            generations.push(shared._litryn_inspection_generation());
        }
        assert.deepEqual(generations, [1, 2, 3, 4]);
        assert.notEqual(shared._litryn_inspection_load(at, bytes.length), 0, 'five live refuse');
        assert.equal(shared._litryn_inspection_generation(), 4);
        const point = (g) => shared._litryn_inspection_point(g, 0, 9 / 4294967296, 1 / 4294967296);
        for (const g of generations) {
            assert.equal(point(g), 0);
            assert.equal(shared._litryn_inspection_hit_kind(g), 3);
        }
        shared._litryn_inspection_retire(2);
        assert.notEqual(point(2), 0, 'retired');
        assert.equal(shared._litryn_inspection_hit_kind(2), -1);
        assert.equal(point(1), 0, 'other generations keep answering');
        assert.equal(point(3), 0);
        for (const never of [0, 5, 4294967295]) assert.notEqual(point(never), 0, 'never issued');
        const corrupt = Buffer.from(bytes);
        corrupt[64] ^= 1;
        shared.HEAPU8.set(corrupt, at);
        assert.notEqual(shared._litryn_inspection_load(at, bytes.length), 0, 'refused load');
        assert.equal(shared._litryn_inspection_generation(), 4, 'a refused load makes none');
        assert.notEqual(point(5), 0);
        shared.HEAPU8.set(bytes, at);
        assert.equal(shared._litryn_inspection_load(at, bytes.length), 0);
        assert.equal(shared._litryn_inspection_generation(), 5, 'numbers never repeat');
        assert.notEqual(point(2), 0, 'a retired number stays retired');
        assert.equal(point(5), 0);
        shared._free(at);
        for (const g of [1, 3, 4, 5]) shared._litryn_inspection_retire(g);
        return {
            points,
            identity: '18446744073709551615',
            packetBytes: bytes.length,
            instances: 2,
        };
    } finally {
        await fs.rm(directory, { recursive: true, force: true });
    }
}
if (
    process.argv[1] &&
    path.resolve(process.argv[1]) === path.resolve(new URL(import.meta.url).pathname)
)
    console.log(JSON.stringify(await inspectionParity(process.argv[2], process.argv[3])));
