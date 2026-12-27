// Optional caret-query JSONL schema/oracle-work check and median report.
import fs from 'node:fs';
import assert from 'node:assert/strict';
assert.equal(
    process.argv.length,
    3,
    'usage: node benchmarks/summarize_caret_queries.mjs FILE.jsonl',
);
const rows = fs.readFileSync(process.argv[2], 'utf8').trim().split('\n').map(JSON.parse);
const groups = new Map();
const families = [
    'ascii',
    'mixed',
    'nul',
    'invalid_early',
    'invalid_middle',
    'invalid_late',
    'truncated',
];
const sizes = [...new Set(rows.map((r) => r.bytes))];
assert.deepEqual(sizes, sizes.length === 2 ? [32, 1024] : [32, 1024, 16384, 131072, 1048576]);
for (const row of rows) {
    assert(families.includes(row.family));
    assert(['query', 'dense'].includes(row.kind));
    assert(Number.isSafeInteger(row.sample) && row.sample >= 1 && row.sample <= 9);
    for (const [name, value] of Object.entries(row)) {
        if (typeof value === 'number') assert(Number.isFinite(value) && value >= 0, name);
    }
    const invalid = row.family.startsWith('invalid') || row.family === 'truncated';
    const inspected =
        row.family === 'invalid_early'
            ? 2
            : row.family === 'invalid_middle'
              ? row.bytes / 2 + 1
              : row.family === 'invalid_late'
                ? row.bytes - 1
                : row.bytes;
    assert.equal(row.inspected, row.kind === 'dense' && !invalid ? 2 * inspected : inspected);
    if (row.kind === 'dense') {
        const scalars =
            row.family === 'mixed' ? Math.floor(row.bytes / 12) * 5 + (row.bytes % 12) : row.bytes;
        assert.equal(row.stops, invalid ? 0 : scalars + 1);
        assert.equal(row.allocations, invalid ? 1 : 2);
        assert.equal(row.live, row.requested);
    } else {
        if (row.implementation === 'production') {
            assert.equal(row.allocations, 0);
            assert.equal(row.requested, 0);
            assert.equal(row.passes, 1);
            assert.equal(row.candidates, row.found ? 1 : 0);
            assert.equal(row.source_status, row.offset > row.bytes ? 1 : 0);
        }
        assert.equal(row.reason, invalid ? 1 : 0);
        if (invalid) assert.equal(row.found, false); // Even offset zero with invalid distant suffix.
        if (!invalid && row.family !== 'mixed') assert.equal(row.found, row.offset <= row.bytes);
        assert(
            [0, 1, 2, 3, row.bytes / 2, row.bytes - 1, row.bytes, row.bytes + 1].includes(
                row.offset,
            ),
        );
    }
    const key = JSON.stringify([row.kind, row.family, row.bytes, row.offset ?? null]);
    if (!groups.has(key)) groups.set(key, []);
    groups.get(key).push(row);
}
const samples = Math.max(...rows.map((r) => r.sample));
assert([1, 9].includes(samples));
assert.equal(groups.size, sizes.length * families.length * 9);
assert.equal(rows.length, groups.size * samples);
const report = [];
for (const [key, values] of groups) {
    assert.equal(values.length, samples);
    assert.equal(new Set(values.map((r) => r.sample)).size, samples);
    const summary = { key: JSON.parse(key), samples };
    for (const field of Object.keys(values[0])) {
        if (field.endsWith('_ms')) {
            const numbers = values.map((r) => r[field]).sort((a, b) => a - b);
            summary[field] = numbers[Math.floor(numbers.length / 2)];
        }
    }
    report.push(summary);
}
console.log(JSON.stringify({ rows: rows.length, report }, null, 2));
