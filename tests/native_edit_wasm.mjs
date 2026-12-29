import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { pathToFileURL } from 'node:url';
import { highlight, highlightNumbers, readerModule, uprightPatch } from './inspection_reader.mjs';
import { inspectionAbi } from '../tools/inspection_abi.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
const dir = temporaryDirectory('litryn-edit-parity-');
try {
    const file = path.join(dir, 'packet.bin'),
        r = spawnSync(process.argv[2], ['--packet', file], { encoding: 'utf8' });
    assert.equal(r.status, 0, r.stderr);
    const bytes = await fs.readFile(file),
        { default: createModule } = await import(
            pathToFileURL(path.resolve(process.argv[3], 'litryn_inspection.mjs'))
        );
    const create = async (...options) => readerModule(await createModule(...options));
    const e = await create(),
        p = e._malloc(bytes.length);
    e.HEAPU8.set(bytes, p);
    assert.equal(e._litryn_inspection_load(p, bytes.length), 0);
    e._free(p);
    assert.equal(e._litryn_inspection_abi_version(), inspectionAbi());
    // Independently authored reversed reading/paint order, imported from the real
    // native encoder. Current geometry survives growth and another reader's retirement.
    const frameFile = path.join(dir, 'frames.bin');
    const frameNative = spawnSync(process.argv[2], ['--frame-packet', frameFile], {
        encoding: 'utf8',
    });
    assert.equal(frameNative.status, 0, frameNative.stderr);
    const frameBytes = await fs.readFile(frameFile);
    assert.equal(frameBytes[3], 16);
    assert.equal(frameBytes.readBigUInt64LE(128), 1n);
    assert.equal(frameBytes.length, 136 + 128 + 224 + 416 + 384);
    // Home and End against a reference read from the stops alone: the least logical position of
    // the stop's physical line (every placement on its page and line, an inline picture's
    // target among them), its start affinity preferred, and the greatest, its end affinity
    // preferred.
    let lineEdges = 0;
    const lineEdgeParity = (engine) => {
        const stops = [];
        for (let id = 0; id < engine._litryn_edit_stop_count(); id++) {
            if (BigInt.asUintN(64, engine._litryn_edit_stop_field(id, 0)) === 18446744073709551615n)
                continue;
            stops.push({
                id,
                target: engine._litryn_edit_stop_field(id, 0),
                page: engine._litryn_edit_stop_field(id, 1),
                line: engine._litryn_edit_stop_field(id, 2),
                logical: engine._litryn_edit_stop_field(id, 7),
                after: engine._litryn_edit_stop_field(id, 8),
            });
        }
        assert(stops.length > 2);
        // Each place in the text finds a stop standing there, on its own side.
        for (const s of stops) {
            const placed = [Number(s.target), Number(s.logical), Number(s.after)];
            assert.equal(engine._litryn_edit_target_place(...placed), 0);
            assert.equal(engine._litryn_edit_outcome(), 1);
            const found = engine._litryn_edit_stop();
            assert.deepEqual(
                [0, 7, 8].map((f) => Number(engine._litryn_edit_stop_field(found, f))),
                placed,
            );
            // Carrying a stop between exact pages requires the same page and side.
            assert.equal(engine._litryn_edit_stop_find(...placed, Number(s.page)), 0);
            assert.equal(engine._litryn_edit_outcome(), 1);
            const exact = engine._litryn_edit_stop();
            assert.deepEqual(
                [0, 7, 8, 1].map((f) => Number(engine._litryn_edit_stop_field(exact, f))),
                [...placed, Number(s.page)],
            );
            assert.equal(engine._litryn_edit_stop_find(...placed, 0xffffffff), 0);
            assert.equal(engine._litryn_edit_outcome(), 0);
            assert.equal(engine._litryn_edit_target_place(placed[0], 2 ** 31, 0), 0);
            assert.equal(engine._litryn_edit_outcome(), 0);
        }
        for (const s of stops)
            for (const end of [0, 1]) {
                const line = stops.filter((o) => o.page === s.page && o.line === s.line);
                const best = line.reduce((b, o) =>
                    (end ? o.logical > b.logical : o.logical < b.logical) ||
                    (o.logical === b.logical && o.after !== b.after && (o.after === 1n) === !!end)
                        ? o
                        : b,
                );
                assert.equal(engine._litryn_edit_line_edge(s.id, end), 0);
                assert.equal(engine._litryn_edit_outcome(), 1);
                const got = engine._litryn_edit_stop();
                assert.deepEqual(
                    [2, 7, 8].map((f) => engine._litryn_edit_stop_field(got, f)),
                    [best.line, best.logical, best.after],
                );
                ++lineEdges;
            }
        assert.notEqual(engine._litryn_edit_line_edge(stops[0].id, 2), 0);
    };
    const frameEngines = [await create(), await create()];
    const frameParity = (engine) => {
        for (const [from, direction, x, line, logical] of [
            [4, 3, 100n, 3n, 1n],
            [6, 3, 50n, 0n, 2n],
            [0, 2, 100n, 3n, 1n],
        ]) {
            assert.equal(engine._litryn_edit_move(from, direction, x), 0);
            assert.equal(engine._litryn_edit_outcome(), 1);
            const stop = engine._litryn_edit_stop();
            assert.equal(engine._litryn_edit_stop_field(stop, 2), line);
            assert.equal(engine._litryn_edit_stop_field(stop, 7), logical);
        }
        assert.equal(engine._litryn_edit_move(1, 1, 0n), 0);
        assert.equal(engine._litryn_edit_stop(), 2);
        assert.equal(engine._litryn_edit_point(0, 70 / 4294967296, 25 / 4294967296), 0);
        assert.equal(engine._litryn_edit_outcome(), 1);
        assert.equal(engine._litryn_edit_stop_field(engine._litryn_edit_stop(), 4), 50n);
        assert.equal(engine._litryn_edit_range(4, 1), 0);
        assert.deepEqual(
            highlight(engine, 4, 1, 2).map((page) => page.patches),
            [
                [uprightPatch(0, 50, 10, 60, 20)],
                [uprightPatch(1, 100, 10, 110, 20), uprightPatch(1, 100, 20, 110, 30)],
            ],
        );
    };
    for (const engine of frameEngines) {
        const pointer = engine._malloc(frameBytes.length);
        engine.HEAPU8.set(frameBytes, pointer);
        assert.equal(engine._litryn_inspection_load(pointer, frameBytes.length), 0);
        engine._free(pointer);
        frameParity(engine);
        lineEdgeParity(engine);
    }
    const frameMemory = frameEngines[1].HEAPU8.buffer,
        frameGrowth = frameEngines[1]._malloc(80 * 1024 * 1024);
    assert(frameGrowth);
    assert.notEqual(frameMemory, frameEngines[1].HEAPU8.buffer);
    frameEngines[1]._free(frameGrowth);
    frameParity(frameEngines[1]);
    for (const [offset, value] of [
        [128, 2n],
        [264, 76n],
        [272, 15n],
        [280, 50n],
        [288, 15n],
        [296, 2n],
        [304, 4n],
        [3, 9n],
    ]) {
        const copy = Buffer.from(frameBytes);
        if (offset === 3) copy[3] = Number(value);
        else copy.writeBigUInt64LE(value, offset);
        const engine = frameEngines[1],
            pointer = engine._malloc(copy.length);
        engine.HEAPU8.set(copy, pointer);
        assert.notEqual(engine._litryn_inspection_load(pointer, copy.length), 0);
        engine._free(pointer);
        frameParity(engine);
    }
    frameEngines[0]._litryn_inspection_retire();
    assert.notEqual(frameEngines[0]._litryn_edit_move(4, 3, 100n), 0);
    frameParity(frameEngines[1]);
    frameEngines[1]._litryn_inspection_retire();
    console.log(
        JSON.stringify({
            framedReadingParity: true,
            packet: frameBytes[3],
            instances: 2,
            corruptions: 8,
            native: frameNative.stdout.trim(),
        }),
    );
    const wordFile = path.join(dir, 'word.bin'),
        wordAnswers = path.join(dir, 'word.txt');
    const wordNative = spawnSync(process.argv[2], ['--word', wordFile, wordAnswers], {
        encoding: 'utf8',
    });
    assert.equal(wordNative.status, 0, wordNative.stderr);
    const wordBytes = await fs.readFile(wordFile),
        wordRows = (await fs.readFile(wordAnswers, 'utf8'))
            .trim()
            .split('\n')
            .map((r) => r.split(' ').map(BigInt));
    assert.equal(wordBytes[3], 16);
    const wordEngines = [await create(), await create()];
    const wordParity = (engine) => {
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
        ] of wordRows) {
            assert.equal(engine._litryn_edit_word_move(Number(stop), Number(direction)), 0);
            assert.equal(BigInt(engine._litryn_edit_outcome()), outcome);
            assert.equal(BigInt(engine._litryn_inspection_visits()), visits);
            if (outcome === 1n) {
                assert.equal(BigInt(engine._litryn_edit_stop()), destination);
                assert.deepEqual(
                    [0, 1, 2, 4, 7, 8].map((f) =>
                        engine._litryn_edit_stop_field(Number(destination), f),
                    ),
                    [target, page, line, x, logical, after],
                );
            }
        }
    };
    for (const engine of wordEngines) {
        const p = engine._malloc(wordBytes.length);
        engine.HEAPU8.set(wordBytes, p);
        assert.equal(engine._litryn_inspection_load(p, wordBytes.length), 0);
        engine._free(p);
        wordParity(engine);
        lineEdgeParity(engine);
    }
    const oldWordMemory = wordEngines[1].HEAPU8.buffer,
        wordGrowth = wordEngines[1]._malloc(80 * 1024 * 1024);
    assert(wordGrowth);
    assert.notEqual(oldWordMemory, wordEngines[1].HEAPU8.buffer);
    wordEngines[1]._free(wordGrowth);
    wordParity(wordEngines[1]);
    wordEngines[0]._litryn_inspection_retire();
    assert.notEqual(wordEngines[0]._litryn_edit_word_move(0, 1), 0);
    wordParity(wordEngines[1]);
    const wordCell =
        136 +
        Number(wordBytes.readBigUInt64LE(64)) * 64 +
        Number(wordBytes.readBigUInt64LE(88)) * 16 +
        Number(wordBytes.readBigUInt64LE(96)) * 104 +
        Number(wordBytes.readBigUInt64LE(104)) * 8;
    for (const [offset, value] of [
        [3, 8n],
        [wordCell + 80, 512n],
        [wordCell + 7 * 96 + 80, 34n],
        [wordCell + 9 * 96 + 80, 36n],
        [wordCell + 10 * 96 + 80, 40n],
    ]) {
        const engine = await create(),
            copy = Buffer.from(wordBytes);
        if (offset === 3) copy[3] = Number(value);
        else copy.writeBigUInt64LE(value, offset);
        const p = engine._malloc(copy.length);
        engine.HEAPU8.set(copy, p);
        assert.notEqual(engine._litryn_inspection_load(p, copy.length), 0);
        assert.notEqual(engine._litryn_edit_word_move(0, 1), 0);
        engine._free(p);
    }
    // Linguistically different, structurally valid bits are producer metadata, not corruption.
    const alternate = await create(),
        copy = Buffer.from(wordBytes);
    copy.writeBigUInt64LE(0n, wordCell + 80);
    const wp = alternate._malloc(copy.length);
    alternate.HEAPU8.set(copy, wp);
    assert.equal(alternate._litryn_inspection_load(wp, copy.length), 0);
    alternate._free(wp);
    alternate._litryn_inspection_retire();
    wordEngines[1]._litryn_inspection_retire();
    console.log(
        JSON.stringify({
            wordMoves: wordRows.length,
            lineEdges,
            parityPasses: 4,
            abi: inspectionAbi(),
            packet: wordBytes[3],
            native: wordNative.stdout.trim(),
        }),
    );
    const cells = [
        [0, 0, 0, 2, -20, -10, 0, 10, false],
        [0, 0, 4, 2, 0, -10, 20, 10, true],
        [0, 0, 2, 2, 20, -10, 40, 10, true],
        [0, 1, 6, 2, 0, 0, 20, 20, false],
        [1, 1, 8, 2, 0, 20, 0, 40, false],
    ];
    let points = 0;
    for (let page = 0; page < 2; ++page)
        for (let y = -12; y < 42; ++y)
            for (let x = -22; x < 42; ++x) {
                let outcome = 0,
                    stop = 0;
                for (const [i, c] of cells.entries()) {
                    if (
                        c[1] !== page ||
                        y < c[5] ||
                        y >= c[7] ||
                        x < c[4] ||
                        x > c[6] ||
                        (x === c[6] && c[4] !== c[6])
                    )
                        continue;
                    const left = x - c[4],
                        right = c[6] - x;
                    if (left === right) outcome = 2;
                    else {
                        outcome = 1;
                        stop = 2 * i + (left > right ? 1 : 0);
                    }
                }
                assert.equal(e._litryn_edit_point(page, x / 4294967296, y / 4294967296), 0);
                assert.equal(e._litryn_edit_outcome(), outcome);
                if (outcome === 1) assert.equal(e._litryn_edit_stop(), stop);
                ++points;
            }
    // The three cells of page 0's line touch, whatever their order in the text: one patch.
    const line = [uprightPatch(-1, -20, -10, 40, 10)],
        painted = (...pair) => highlight(e, ...pair, 2).map((page) => page.patches);
    for (const pair of [
        [0, 7],
        [7, 0],
    ]) {
        assert.equal(e._litryn_edit_range(...pair), 0);
        assert.deepEqual(painted(...pair), [line, [uprightPatch(-1, 0, 0, 20, 20)]]);
    }
    assert.equal(e._litryn_edit_adjacent(1, 1), 0);
    assert.equal(e._litryn_edit_stop_field(e._litryn_edit_stop(), 7), 4n);
    assert.equal(e._litryn_edit_stop_field(2, 7), 6n);
    assert.equal(e._litryn_edit_stop_field(2, 8), 1n);
    assert.equal(e._litryn_edit_stop_field(6, 7), 6n);
    assert.equal(e._litryn_edit_stop_field(6, 8), 0n);
    // A focus in another text takes the nearest place of the anchor's own on that page, here the
    // start of its line above.
    assert.equal(e._litryn_edit_range(0, 8), 0);
    assert.equal(e._litryn_edit_stop(), 6);
    assert.deepEqual(painted(0, 6), [line, []]);
    assert.notEqual(e._litryn_edit_highlight(0, 8, 0), 0, 'stops of two texts');
    assert.equal(e._litryn_edit_patch_count(), 0);
    assert.notEqual(e._litryn_edit_highlight(0, 6, 2), 0, 'no such page');
    // So does a pointer over that text's place. With no selection begun the place answers itself,
    // here a tie of its two stops at one x.
    assert.equal(e._litryn_edit_pointer(-1, 1, 0, 30 / 4294967296, 0), 0);
    assert.equal(e._litryn_edit_outcome(), 1);
    assert.equal(e._litryn_edit_stop(), 6);
    assert.equal(e._litryn_edit_pointer(-1, 1, 0, 30 / 4294967296, -1), 0);
    assert.equal(e._litryn_edit_outcome(), 2);
    assert.notEqual(e._litryn_edit_range(0, 999), 0);
    const bad = await create(),
        b = bad._malloc(bytes.length),
        cell = 136 + 2 * 64 + 16 + 5 * 104 + 5 * 8;
    for (let n = 0; n < bytes.length; ++n) {
        bad.HEAPU8.set(bytes, b);
        assert.notEqual(bad._litryn_inspection_load(b, n), 0);
    }
    for (const offset of [
        3,
        8,
        120,
        cell,
        cell + 8,
        cell + 16,
        cell + 24,
        cell + 32,
        cell + 40,
        cell + 48,
        cell + 56,
        cell + 64,
        cell + 72,
        cell + 80,
    ]) {
        const copy = Buffer.from(bytes);
        copy.fill(255, offset, offset + 8);
        bad.HEAPU8.set(copy, b);
        assert.notEqual(bad._litryn_inspection_load(b, copy.length), 0, 'corrupt ' + offset);
    }
    assert.notEqual(
        bad._litryn_edit_move(0, 1, 0n),
        0,
        'failed packet load publishes no editable slot',
    );
    const suppressed = Buffer.from(bytes);
    suppressed.writeBigUInt64LE(2n, cell + 80);
    bad.HEAPU8.set(suppressed, b);
    assert.notEqual(
        bad._litryn_inspection_load(b, suppressed.length),
        0,
        'suppressed cell contradicts inspection regions',
    );
    bad.HEAPU8.set(bytes, b);
    assert.equal(bad._litryn_inspection_load(b, bytes.length), 0);
    bad._free(b);
    const big = bad._malloc(40 * 1024 * 1024);
    assert(big);
    bad._free(big);
    assert.equal(bad._litryn_edit_range(0, 7), 0);
    e._litryn_inspection_retire();
    assert.notEqual(e._litryn_edit_range(0, 7), 0);
    assert.equal(bad._litryn_edit_range(0, 7), 0);
    bad._litryn_inspection_retire();
    const navFile = path.join(dir, 'navigation.bin'),
        movesFile = path.join(dir, 'moves.txt');
    const native = spawnSync(process.argv[4], [navFile, movesFile], { encoding: 'utf8' });
    assert.equal(native.status, 0, native.stderr);
    const navBytes = await fs.readFile(navFile),
        rows = (await fs.readFile(movesFile, 'utf8'))
            .trim()
            .split('\n')
            .map((row) => row.split(' ').map(BigInt));
    const engines = [await create(), await create()];
    for (const engine of engines) {
        const p = engine._malloc(navBytes.length);
        engine.HEAPU8.set(navBytes, p);
        assert.equal(engine._litryn_inspection_load(p, navBytes.length), 0);
        engine._free(p);
        assert.equal(engine._litryn_inspection_abi_version(), inspectionAbi());
    }
    const parity = (engine, expectedRows = rows) => {
        for (const [
            stop,
            direction,
            x,
            outcome,
            destination,
            target,
            page,
            line,
            dx,
            logical,
            after,
            visits,
        ] of expectedRows) {
            assert.equal(engine._litryn_edit_move(Number(stop), Number(direction), x), 0);
            assert.equal(engine._litryn_edit_outcome(), Number(outcome));
            assert.equal(engine._litryn_edit_stop(), Number(destination));
            assert.equal(engine._litryn_inspection_visits(), Number(visits));
            if (outcome === 1n) {
                const field = (n) => engine._litryn_edit_stop_field(Number(destination), n);
                assert.deepEqual(
                    [field(0), field(1), field(2), BigInt.asIntN(64, field(4)), field(7), field(8)],
                    [target, page, line, dx, logical, after],
                );
            }
        }
    };
    for (const engine of engines) parity(engine);
    const preserved = [
        engines[0]._litryn_edit_outcome(),
        engines[0]._litryn_edit_stop(),
        engines[0]._litryn_inspection_visits(),
    ];
    for (const [stop, direction] of [
        [999, 0],
        [0, 99],
        [34, 1],
    ]) {
        assert.notEqual(engines[0]._litryn_edit_move(stop, direction, 0n), 0);
        assert.deepEqual(
            [
                engines[0]._litryn_edit_outcome(),
                engines[0]._litryn_edit_stop(),
                engines[0]._litryn_inspection_visits(),
            ],
            preserved,
        );
    }

    const memory = engines[1].HEAPU8.buffer,
        growth = engines[1]._malloc(80 * 1024 * 1024);
    assert(growth);
    assert.notEqual(engines[1].HEAPU8.buffer, memory);
    engines[1]._free(growth);
    parity(engines[1]);
    engines[0]._litryn_inspection_retire();
    assert.notEqual(engines[0]._litryn_edit_move(0, 1, 0n), 0);
    parity(engines[1]);
    engines[1]._litryn_inspection_retire();
    console.log(
        JSON.stringify({
            navigationMoves: rows.length,
            parityPasses: 4,
            abi: inspectionAbi(),
            native: native.stdout.trim(),
        }),
    );
    const crossFile = path.join(dir, 'cross.bin'),
        crossMoves = path.join(dir, 'cross.txt');
    const crossNative = spawnSync(process.argv[4], ['--blank-navigation', crossFile, crossMoves], {
        encoding: 'utf8',
    });
    assert.equal(crossNative.status, 0, crossNative.stderr);
    const crossBytes = await fs.readFile(crossFile),
        crossRows = (await fs.readFile(crossMoves, 'utf8'))
            .trim()
            .split('\n')
            .map((row) => row.split(' ').map(BigInt));
    assert.equal(crossBytes[3], 16);
    const crossEngines = [await create(), await create()];
    for (const engine of crossEngines) {
        assert.equal(engine._litryn_inspection_abi_version(), inspectionAbi());
        const pointer = engine._malloc(crossBytes.length);
        engine.HEAPU8.set(crossBytes, pointer);
        assert.equal(engine._litryn_inspection_load(pointer, crossBytes.length), 0);
        engine._free(pointer);
        parity(engine, crossRows);
    }
    const crossMemory = crossEngines[1].HEAPU8.buffer,
        crossGrowth = crossEngines[1]._malloc(80 * 1024 * 1024);
    assert(crossGrowth);
    assert.notEqual(crossEngines[1].HEAPU8.buffer, crossMemory);
    crossEngines[1]._free(crossGrowth);
    parity(crossEngines[1], crossRows);
    crossEngines[0]._litryn_inspection_retire();
    assert.notEqual(crossEngines[0]._litryn_edit_move(3, 1, 50n), 0);
    parity(crossEngines[1], crossRows);
    const crossCell =
        136 +
        Number(crossBytes.readBigUInt64LE(64)) * 64 +
        Number(crossBytes.readBigUInt64LE(88)) * 16 +
        Number(crossBytes.readBigUInt64LE(96)) * 104 +
        Number(crossBytes.readBigUInt64LE(104)) * 8;
    const crossBad = await create(),
        crossPointer = crossBad._malloc(crossBytes.length);
    for (const [offset, value, width] of [
        [3, 6n, 1],
        [crossCell + 88, (1n << 64n) - 1n, 8],
        [crossCell + 96 + 88, 1n, 8],
    ]) {
        const copy = Buffer.from(crossBytes);
        if (width === 1) copy[offset] = Number(value);
        else copy.writeBigUInt64LE(value, offset);
        crossBad.HEAPU8.set(copy, crossPointer);
        assert.notEqual(crossBad._litryn_inspection_load(crossPointer, copy.length), 0);
        assert.notEqual(crossBad._litryn_edit_move(3, 1, 50n), 0);
    }
    crossBad.HEAPU8.set(crossBytes, crossPointer);
    for (let length = crossCell; length < crossBytes.length; length += 96)
        assert.notEqual(crossBad._litryn_inspection_load(crossPointer, length), 0);
    assert.notEqual(crossBad._litryn_inspection_load(crossPointer, crossBytes.length - 1), 0);
    crossBad._free(crossPointer);
    crossEngines[1]._litryn_inspection_retire();
    console.log(
        JSON.stringify({
            blankNavigationMoves: crossRows.length,
            parityPasses: 4,
            abi: inspectionAbi(),
            packet: crossBytes[3],
            native: crossNative.stdout.trim(),
        }),
    );
    const blankFile = path.join(dir, 'blanks.bin');
    const blankNative = spawnSync(process.argv[2], ['--blank-packet', blankFile], {
        encoding: 'utf8',
    });
    assert.equal(blankNative.status, 0, blankNative.stderr);
    const blankBytes = await fs.readFile(blankFile),
        blanks = [await create(), await create()];
    for (const engine of blanks) {
        const p = engine._malloc(blankBytes.length);
        engine.HEAPU8.set(blankBytes, p);
        assert.equal(engine._litryn_inspection_load(p, blankBytes.length), 0);
        engine._free(p);
    }
    const blankParity = (engine) => {
        for (let i = 0; i < 3; ++i) {
            for (let x = 0; x < 100; ++x) {
                assert.equal(
                    engine._litryn_edit_point(
                        Math.floor(i / 2),
                        x / 4294967296,
                        ((i % 2) * 20 + 1) / 4294967296,
                    ),
                    0,
                );
                assert.equal(engine._litryn_edit_outcome(), 1);
                assert.equal(engine._litryn_edit_stop(), 2 * i);
            }
            assert.equal(
                BigInt.asUintN(64, engine._litryn_edit_stop_field(2 * i, 3)),
                18446744073709551615n,
            );
            assert.equal(
                BigInt.asUintN(64, engine._litryn_edit_stop_field(2 * i + 1, 0)),
                18446744073709551615n,
            );
            assert.equal(engine._litryn_edit_range(2 * i, 2 * i), 0);
            assert(highlight(engine, 2 * i, 2 * i, 2).every((page) => !page.patches.length));
            // Toward another text's place this one's only stop on that page, an empty range; a page
            // this text is not on has none.
            const other = (i + 1) % 3,
                beside = Math.floor(i / 2) === Math.floor(other / 2);
            assert.equal(engine._litryn_edit_range(2 * i, 2 * other) === 0, beside);
            if (beside) assert.equal(engine._litryn_edit_stop(), 2 * i);
            for (let d = 0; d < 4; ++d) {
                assert.equal(engine._litryn_edit_move(2 * i, d, 0n), 0);
                assert.equal(engine._litryn_edit_outcome(), 0);
            }
            for (const next of [0, 1]) {
                assert.equal(engine._litryn_edit_adjacent(2 * i, next), 0);
                assert.equal(engine._litryn_edit_outcome(), 0);
            }
        }
        for (let i = 3; i < 5; ++i) {
            assert.equal(
                engine._litryn_edit_point(
                    Math.floor(i / 2),
                    1 / 4294967296,
                    ((i % 2) * 20 + 1) / 4294967296,
                ),
                0,
            );
            assert.equal(engine._litryn_edit_outcome(), 0);
        }
    };
    for (const engine of blanks) blankParity(engine);
    const blankMemory = blanks[1].HEAPU8.buffer,
        blankGrowth = blanks[1]._malloc(80 * 1024 * 1024);
    assert(blankGrowth);
    assert.notEqual(blankMemory, blanks[1].HEAPU8.buffer);
    blanks[1]._free(blankGrowth);
    blankParity(blanks[1]);
    blanks[0]._litryn_inspection_retire();
    assert.notEqual(blanks[0]._litryn_edit_move(0, 0, 0n), 0);
    blankParity(blanks[1]);
    const corruptBlank = await create(),
        blankPointer = corruptBlank._malloc(blankBytes.length),
        blankCell = 136 + 3 * 64 + 16 + 5 * 104 + 5 * 8;
    for (const offset of [
        3,
        152 + 48,
        152 + 72,
        blankCell,
        blankCell + 8,
        blankCell + 16,
        blankCell + 24,
        blankCell + 40,
        // A blank cell's left is its line's origin, anywhere in the line; its right is the line's.
        blankCell + 64,
        blankCell + 80,
    ]) {
        const copy = Buffer.from(blankBytes);
        copy[offset] ^= 1;
        corruptBlank.HEAPU8.set(copy, blankPointer);
        assert.notEqual(corruptBlank._litryn_inspection_load(blankPointer, copy.length), 0);
        assert.notEqual(corruptBlank._litryn_edit_move(0, 0, 0n), 0);
    }
    const oldPacket = Buffer.from(blankBytes);
    oldPacket[3] = 8;
    corruptBlank.HEAPU8.set(oldPacket, blankPointer);
    assert.notEqual(corruptBlank._litryn_inspection_load(blankPointer, oldPacket.length), 0);
    corruptBlank._free(blankPointer);
    blanks[1]._litryn_inspection_retire();
    console.log(
        JSON.stringify({
            blankPoints: 300,
            blankMoves: 12,
            blankParityPasses: 4,
            blankCorruptions: 11,
            native: blankNative.stdout.trim(),
        }),
    );
    const gapFile = path.join(dir, 'gaps.bin'),
        gapNative = spawnSync(process.argv[2], ['--gap-packet', gapFile], { encoding: 'utf8' });
    assert.equal(gapNative.status, 0, gapNative.stderr);
    const gapBytes = await fs.readFile(gapFile),
        gaps = [await create(), await create()];
    assert.equal(gapBytes[3], 16);
    for (const engine of gaps) {
        assert.equal(engine._litryn_inspection_abi_version(), inspectionAbi());
        const p = engine._malloc(gapBytes.length);
        engine.HEAPU8.set(gapBytes, p);
        assert.equal(engine._litryn_inspection_load(p, gapBytes.length), 0);
        engine._free(p);
    }
    const max = (1n << 64n) - 1n,
        gapStops = [0, 3, 4, 6];
    const gapParity = (engine) => {
        for (let i = 0; i < 4; ++i) {
            const stop = gapStops[i],
                field = (n) => BigInt.asUintN(64, engine._litryn_edit_stop_field(stop, n));
            assert.deepEqual(
                [field(0), field(1), field(2), field(3), field(4), field(7), field(8)],
                [BigInt(i), BigInt(Math.floor(i / 2)), BigInt(i), max, 20n, 10n, 0n],
            );
            assert.equal(BigInt.asUintN(64, engine._litryn_edit_stop_field(stop ^ 1, 0)), max);
            for (let x = i === 1 ? 0 : 20; x < (i === 1 ? 20 : i === 2 ? 21 : 100); ++x) {
                assert.equal(
                    engine._litryn_edit_point(
                        Math.floor(i / 2),
                        x / 4294967296,
                        ((i % 2) * 20 + 5) / 4294967296,
                    ),
                    0,
                );
                assert.equal(engine._litryn_edit_outcome(), i === 2 ? 0 : 1);
                if (i !== 2) assert.equal(engine._litryn_edit_stop(), stop);
            }
            // A drag toward another text stays in the anchor's text. Only its
            // own page has the gap, and the relocation-only gap has no hit region.
            for (const [j, focus] of gapStops.entries()) {
                const result = engine._litryn_edit_range(stop, focus);
                if (i === j || (i !== 2 && Math.floor(i / 2) === Math.floor(j / 2))) {
                    assert.equal(result, 0);
                    assert.equal(engine._litryn_edit_outcome(), 1);
                    assert.equal(engine._litryn_edit_stop(), stop);
                    assert(highlight(engine, stop, stop, 2).every((page) => !page.patches.length));
                } else {
                    assert.notEqual(result, 0);
                }
            }
            for (const next of [0, 1]) {
                assert.equal(engine._litryn_edit_adjacent(stop, next), 0);
                assert.equal(engine._litryn_edit_outcome(), 0);
            }
            for (let direction = 0; direction < 4; ++direction) {
                assert.equal(engine._litryn_edit_move(stop, direction, -9223372036854775808n), 0);
                assert.equal(engine._litryn_edit_outcome(), 0);
            }
        }
    };
    for (const engine of gaps) gapParity(engine);
    const gapMemory = gaps[1].HEAPU8.buffer,
        gapGrowth = gaps[1]._malloc(80 * 1024 * 1024);
    assert(gapGrowth);
    assert.notEqual(gaps[1].HEAPU8.buffer, gapMemory);
    gaps[1]._free(gapGrowth);
    gapParity(gaps[1]);
    gaps[0]._litryn_inspection_retire();
    assert.notEqual(gaps[0]._litryn_edit_move(0, 0, 0n), 0);
    gapParity(gaps[1]);
    const gapCell = 136 + 2 * 64 + 16 + 4 * 104 + 4 * 8,
        gapRegion = 152 + 2 * 64,
        gapBad = await create(),
        gapPointer = gapBad._malloc(gapBytes.length);
    const mutations = [
        [3, 6n, 1],
        [gapRegion + 72, 5n],
        [gapRegion + 48, 0n],
        [gapRegion + 16, 20n],
        [gapRegion + 88, 0n],
        [gapRegion + 96, 99n],
        [gapCell + 80, 12n],
        [gapCell + 80, 9n],
        [gapCell + 80, 10n],
        [gapCell + 80, 32n],
        [gapCell + 80, 24n],
        [gapCell + 40, 1n],
        [gapCell + 24, 0n],
        [gapCell + 8, 1n],
        [gapCell + 16, 1n],
        [gapCell + 56, 1n],
    ];
    for (const [offset, value, width = 8] of mutations) {
        const copy = Buffer.from(gapBytes);
        if (width === 1) copy[offset] = Number(value);
        else copy.writeBigUInt64LE(value, offset);
        gapBad.HEAPU8.set(copy, gapPointer);
        assert.notEqual(
            gapBad._litryn_inspection_load(gapPointer, copy.length),
            0,
            'GAP corruption ' + offset + ':' + value,
        );
        assert.notEqual(gapBad._litryn_edit_move(0, 0, 0n), 0);
    }
    gapBad._free(gapPointer);
    gaps[1]._litryn_inspection_retire();
    console.log(
        JSON.stringify({
            gapParityPasses: 4,
            gapStops: 4,
            gapCorruptions: mutations.length,
            abi: inspectionAbi(),
            packet: gapBytes[3],
            native: gapNative.stdout.trim(),
        }),
    );
    const rangePacket = path.join(dir, 'ranges.bin'),
        rangeAnswers = path.join(dir, 'ranges.txt');
    const rangeNative = spawnSync(process.argv[2], ['--cross-range', rangePacket, rangeAnswers], {
        encoding: 'utf8',
    });
    assert.equal(rangeNative.status, 0, rangeNative.stderr);
    const rangeBytes = await fs.readFile(rangePacket),
        rangeRows = (await fs.readFile(rangeAnswers, 'utf8'))
            .trim()
            .split('\n')
            .map((r) => r.split(' ').map(BigInt));
    const rangeEngines = [await create(), await create()];
    const rangeParity = (engine) => {
        for (const [a, b, status, stop, visits, ...painted] of rangeRows) {
            assert.equal(BigInt(engine._litryn_edit_range(Number(a), Number(b))), status);
            if (status === 0n) {
                assert.equal(BigInt(engine._litryn_edit_stop()), stop);
                assert.equal(BigInt(engine._litryn_inspection_visits()), visits);
                assert.deepEqual(
                    highlightNumbers(highlight(engine, Number(a), Number(stop), 3)),
                    painted,
                );
            }
        }
    };
    for (const engine of rangeEngines) {
        assert.equal(engine._litryn_inspection_abi_version(), inspectionAbi());
        const p = engine._malloc(rangeBytes.length);
        engine.HEAPU8.set(rangeBytes, p);
        assert.equal(engine._litryn_inspection_load(p, rangeBytes.length), 0);
        engine._free(p);
        rangeParity(engine);
    }
    const rangeMemory = rangeEngines[1].HEAPU8.buffer,
        rangeGrowth = rangeEngines[1]._malloc(80 * 1024 * 1024);
    assert(rangeGrowth);
    assert.notEqual(rangeMemory, rangeEngines[1].HEAPU8.buffer);
    rangeEngines[1]._free(rangeGrowth);
    rangeParity(rangeEngines[1]);
    rangeEngines[0]._litryn_inspection_retire();
    assert.notEqual(rangeEngines[0]._litryn_edit_range(0, 21), 0);
    rangeParity(rangeEngines[1]);
    rangeEngines[1]._litryn_inspection_retire();
    console.log(
        JSON.stringify({
            crossTargetRanges: rangeRows.length,
            parityPasses: 4,
            native: rangeNative.stdout.trim(),
        }),
    );
    assert(
        !Object.keys(e).some((k) =>
            /^_litryn_(?:source|document|font|live|luajit|authored)/.test(k),
        ),
    );
    console.log(
        JSON.stringify({ points, packet: bytes.length, ranges: 2, instances: 2, corruptions: 16 }),
    );
} finally {
    await fs.rm(dir, { recursive: true, force: true });
}
