// Actual native break effects, overflow first, source receipts and Undo.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { COMPOSITION_FIELD } from '../apps/editor/host/protocol_constants.mjs';
const worker = new EditorWorker(path.resolve(process.argv[2]), [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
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
    const automatic = COMPOSITION_FIELD['scoring.auto-hyphen-penalty'];
    const penalty = setting(automatic, 100000);
    let r = await worker.request(16, 1, ++sequence, revision, penalty);
    assert.equal(r.status, 0);
    assert(r.committed);
    const changed = r.source;
    const replay = await worker.request(16, 1, sequence, revision, penalty);
    assert(replay.replayed);
    assert.equal(replay.source, changed);
    const refused = await worker.request(16, 1, sequence, revision, setting(automatic, 100001));
    assert.notEqual(refused.status, 0);
    assert.equal(refused.source, changed);
    revision = r.revision;
    r = await worker.request(15, 1, 0, revision);
    assert.equal(r.composition.scoring[1], 100000);
    const origin = r.composition.origins[automatic];
    assert.equal(r.projection.slice(origin.from, origin.to), '100000');
    // The penalty, its square past a mostly empty line's demerits, removes every hyphen; overflow
    // comes first, so the lines still fit.
    const fit = await render();
    assert.equal(fit.usage.automaticBreaks, 0);
    assert.equal(fit.usage.lines, 6);
    assert.equal(fit.usage.overfull, 0);
    r = await worker.request(4, 1, ++sequence, revision);
    revision = r.revision;
    assert.equal(r.source, original.toString('base64'));
    const restored = await render();
    assert.equal(restored.usage.automaticBreaks, 3);
    assert.equal(restored.usage.lines, 6);
    console.log(
        JSON.stringify({
            before: { hyphens: 3, lines: 6 },
            penalized: { hyphens: 0, lines: 6, overfull: 0 },
            penalty: 100000,
            exactUndo: true,
            replay: true,
            changedPayloadRefused: true,
        }),
    );
} finally {
    worker.close();
}
