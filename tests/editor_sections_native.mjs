// Two fresh native workers give identical publication identities. Compare exact
// reconstructed full bytes, not a normalized answer from the new decoder.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { sections, shell, fullPublication, verifySections } from '../apps/editor/host/sections.mjs';
import { fixtures } from './editor_prose_fixtures.mjs';
import { archive } from './editor_archive_fixture.mjs';
const executable = process.argv[2];
const incompatible = new EditorWorker(executable, [
    '--evaluate',
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) => `tests/fonts/tinos/Tinos-${f}.ttf`),
]);
// Deliberately send the previous wire version; the native worker must refuse it.
incompatible.protocol = 5;
try {
    await assert.rejects(
        incompatible.request(1, 1, 0, 0, Buffer.from('Hello.')),
        /Contradictory|disconnected/,
    );
} finally {
    incompatible.close();
}
const rows = [
    ...fixtures().filter(
        (r) =>
            /prose-(1|100)(-tracking)?$/.test(r.name) ||
            ['english-book', 'danish-original', 'mixed-authority-control'].includes(r.name),
    ),
    archive,
];
for (const row of rows) {
    const workers = [0, 1].map(
        () =>
            new EditorWorker(executable, [
                '--evaluate',
                'Tinos',
                ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
                    (f) => `tests/fonts/tinos/Tinos-${f}.ttf`,
                ),
            ]),
    );
    try {
        for (const w of workers) {
            assert.equal((await w.request(1, 1, 0, 0, Buffer.from(row.source))).status, 0);
            assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        }
        const full = await workers[0].request(6, 1, 0, 1),
            update = await workers[1].request(19, 1, 0, 1);
        assert.equal(full.renderStatus, 0);
        assert.equal(update.renderStatus, 0);
        assert(update.sections);
        assert.equal(update.html, '');
        const template = shell(full.html);
        verifySections(update.sections, template);
        assert.equal(fullPublication(update.sections, template), full.html);
        const parts = sections(update.sections);
        const data = JSON.parse(
            full.html.match(
                /<script type="application\/json" id="snapshot">([\s\S]*?)<\/script>/,
            )[1],
        );
        assert.deepEqual(parts.packet, Buffer.from(data.native.packet, 'base64'));
        assert.equal(update.source, full.source);
        assert.equal(update.steps, full.steps);
        assert.equal(update.usage.totalOverflow, full.usage.totalOverflow);
        const retryFull = await workers[0].request(6, 1, 0, 1),
            retry = await workers[1].request(19, 1, 0, 1);
        assert.equal(fullPublication(retry.sections, shell(retryFull.html)), retryFull.html);
        assert.equal(retry.revision, '1');
        assert.equal(retry.steps, update.steps);
        assert.equal(retry.source, full.source);
        const stale = await workers[1].request(19, 1, 0, 2);
        assert.notEqual(stale.status, 0);
        assert.equal(stale.sections, null);
        console.log(
            JSON.stringify({
                case: row.name,
                sha256: row.sha256,
                fullBytes: Buffer.byteLength(full.html),
                sectionBytes: update.sections.length,
                packetBytes: parts.packet.length,
                exactFull: true,
                warmExactFull: true,
                retrySameRevision: true,
            }),
        );
    } finally {
        workers.forEach((w) => w.close());
    }
}
