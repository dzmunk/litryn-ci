// Actual native break effects, separate overflow objective, source receipts and Undo.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
const worker = new EditorWorker(path.resolve(process.argv[2]), [
    '--evaluate',
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`tests/fonts/tinos/Tinos-${n}.ttf`),
    ),
]);
try {
    const original = await fs.readFile('examples/editor-hyphenation.litryn');
    await worker.request(1, 1, 0, 0, original);
    await worker.request(8, 1, 1, 1);
    let revision = '1',
        sequence = 1;
    const render = async () => {
        const r = await worker.request(6, 1, 0, revision);
        assert.equal(r.renderStatus, 0);
        return r;
    };
    const before = await render();
    assert.equal(before.usage.automaticBreaks, 3);
    assert.equal(before.usage.lines, 6);
    const setting = (field, value) => {
        const b = Buffer.alloc(16);
        b.writeBigUInt64BE(BigInt(field));
        b.writeBigUInt64BE(BigInt(value), 8);
        return b;
    };
    const penalty = setting(18, 20000); // auto-hyphen-penalty
    let r = await worker.request(16, 1, ++sequence, revision, penalty);
    assert.equal(r.status, 0);
    assert(r.committed);
    const changed = r.source;
    const replay = await worker.request(16, 1, sequence, revision, penalty);
    assert(replay.replayed);
    assert.equal(replay.source, changed);
    const refused = await worker.request(16, 1, sequence, revision, setting(18, 20001));
    assert.notEqual(refused.status, 0);
    assert.equal(refused.source, changed);
    revision = r.revision;
    r = await worker.request(15, 1, 0, revision);
    assert.equal(r.composition.scoring[1], 20000);
    const origin = r.composition.origins[18];
    assert.equal(r.projection.slice(origin.from, origin.to), '20000');
    const score = await render();
    assert.equal(score.usage.automaticBreaks, 0);
    assert.equal(score.usage.lines, 3);
    assert.equal(score.usage.overfull, 3);
    const token = Buffer.alloc(8);
    token.writeBigUInt64BE(BigInt(score.publication));
    const blocked = await worker.request(45, 1, 0, revision, token);
    assert.equal(blocked.status, 0);
    assert(blocked.preflight.blocked > 0);
    r = await worker.request(16, 1, ++sequence, revision, setting(0, 2));
    assert.equal(r.status, 0);
    revision = r.revision;
    const fit = await render();
    assert.equal(fit.usage.automaticBreaks, 0);
    assert.equal(fit.usage.lines, 6);
    assert.equal(fit.usage.overfull, 0);
    r = await worker.request(4, 1, ++sequence, revision);
    revision = r.revision;
    assert.equal(r.source, changed);
    r = await worker.request(4, 1, ++sequence, revision);
    revision = r.revision;
    assert.equal(r.source, original.toString('base64'));
    const restored = await render();
    assert.equal(restored.usage.automaticBreaks, 3);
    assert.equal(restored.usage.lines, 6);
    console.log(
        JSON.stringify({
            before: { hyphens: 3, lines: 6 },
            scoreOnly: { hyphens: 0, lines: 3, overfull: 3, proofBlocked: true },
            fitFirst: { hyphens: 0, lines: 6, overfull: 0 },
            penalty: 20000,
            exactUndo: true,
            replay: true,
            changedPayloadRefused: true,
        }),
    );
} finally {
    worker.close();
}
