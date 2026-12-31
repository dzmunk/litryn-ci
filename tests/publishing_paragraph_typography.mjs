import assert from 'node:assert/strict';
import path from 'node:path';
import fs from 'node:fs/promises';
import { createHash } from 'node:crypto';
import { createNativePublishing, nextCommand } from '../apps/publishing/native.mjs';
import { sourceDifference } from '../apps/publishing/automation.mjs';
import { typographyJourney, typographySource } from './typography_journey.mjs';
const [worker, assets = process.env.LITRYN_EDITOR_ASSETS, output] = process.argv.slice(2);
const options = {
    worker,
    assets,
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
};
const engine = await createNativePublishing(options),
    other = await createNativePublishing(options);
try {
    const result = await typographyJourney(engine, typographySource);
    let s = await other.snapshot();
    s = await other.openSource(nextCommand(s), new Uint8Array(result.source));
    s = await other.mutate(nextCommand(s), { kind: 'trust' });
    s = await other.compose({ document: s.document, revision: s.revision });
    assert(s.layout.publication);
    const token = { document: s.document, revision: s.revision },
        publication = s.layout.publication.publication;
    assert.deepEqual(Array.from((await other.facts(token, publication)).bytes), result.facts);
    assert.deepEqual(
        Array.from((await other.proof(token, publication, { format: 'pdf' })).bytes),
        result.proof,
    );
    const report = {
        ...result,
        changes: result.changes.map(({ command, before, after }) => ({
            command,
            difference: sourceDifference(new Uint8Array(before), new Uint8Array(after)),
        })),
        facts: createHash('sha256').update(new Uint8Array(result.facts)).digest('hex'),
        proof: createHash('sha256').update(new Uint8Array(result.proof)).digest('hex'),
        source: new TextDecoder().decode(new Uint8Array(result.source)),
        independentHost: true,
    };
    if (output) {
        await fs.mkdir(output, { recursive: true });
        await fs.writeFile(path.join(output, 'report.json'), JSON.stringify(report, null, 2));
        await fs.writeFile(path.join(output, 'after.litryn'), new Uint8Array(result.source));
        await fs.writeFile(path.join(output, 'proof.pdf'), new Uint8Array(result.proof));
    }
    console.log(
        JSON.stringify({
            exactUndo: true,
            exactRedo: true,
            independentHost: true,
            canonical: report.facts,
            proof: report.proof,
            transactions: result.changes.length,
            preflight: result.preflight,
        }),
    );
} finally {
    engine.close();
    other.close();
}
