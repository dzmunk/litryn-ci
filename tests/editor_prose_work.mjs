// Cold worker/session per sample. Run Release measurements without other load.
import assert from 'node:assert/strict';
import path from 'node:path';
import { performance } from 'node:perf_hooks';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { fixtures } from './editor_prose_fixtures.mjs';
const executable = path.resolve(
    process.argv[2] || 'build-editor-prose-native/litryn_editor_worker',
);
const policy = Number(process.env.LITRYN_PROSE_POLICY || 2),
    samples = Number(process.env.LITRYN_PROSE_SAMPLES || 3);
const filter = process.env.LITRYN_PROSE_CASE || '';
assert([1, 2].includes(policy) && Number.isInteger(samples) && samples > 0 && samples <= 20);
const rows = fixtures(policy).filter((r) => !filter || r.name.includes(filter));
assert(rows.length > 0, 'No native work fixtures selected');
for (const row of rows)
    for (let sample = 0; sample < samples; sample++) {
        const worker = new EditorWorker(executable, [
            '--evaluate',
            'Tinos',
            ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
            ),
        ]);
        try {
            let start = performance.now();
            let r = await worker.request(1, 1, 0, 0, Buffer.from(row.source));
            const openMs = performance.now() - start;
            assert.equal(r.status, 0);
            assert.equal(r.projection, row.source);
            r = await worker.request(8, 1, 1, 1);
            assert.equal(r.status, 0);
            start = performance.now();
            r = await worker.request(6, 1, 0, 1);
            const renderMs = performance.now() - start;
            assert.equal(Buffer.from(r.source, 'base64').toString(), row.source);
            assert.equal(r.steps, 0);
            const usage = { ...r.usage };
            delete usage.lineDetails;
            console.log(
                JSON.stringify({
                    ...row,
                    source: undefined,
                    body: undefined,
                    policy,
                    sample,
                    openMs,
                    renderMs,
                    status: r.renderStatus,
                    phase: r.phase,
                    diagnostic: r.diagnostic,
                    usage,
                    artifactBytes: Buffer.byteLength(r.html),
                    liveBytes: r.liveBytes,
                    peakBytes: r.peakBytes,
                    sourceExact: true,
                }),
            );
        } finally {
            worker.close();
        }
    }
