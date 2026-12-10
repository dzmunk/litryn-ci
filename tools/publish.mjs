// Headless experimental SDK host for checked batch edits through the native planners.
// `litryn compile` is the standalone compile command; this host adds automation.
// Inputs remain untouched; output must be a new directory. No shell execution,
// network, implicit evaluation or source migration.
import fs from 'node:fs/promises';
import path from 'node:path';
import { constants } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { createNativePublishing, nextCommand } from '../apps/publishing/native.mjs';
import { executeBatch } from '../apps/publishing/automation.mjs';
import { writeProjectFile, writeOutputFile } from './project.mjs';
const args = process.argv.slice(2),
    values = new Map();
let evaluate = false;
for (let i = 0; i < args.length; i++) {
    if (args[i] === '--evaluate') {
        if (evaluate) throw Error('Duplicate --evaluate');
        evaluate = true;
        continue;
    }
    if (
        !['--worker', '--assets', '--fonts', '--input', '--output', '--batch'].includes(args[i]) ||
        values.has(args[i]) ||
        !args[i + 1]
    )
        throw Error('Unknown/duplicate/missing option');
    values.set(args[i], args[++i]);
}
for (const name of ['--worker', '--assets', '--input', '--output'])
    if (!values.has(name)) throw Error('Required ' + name);
async function read(file, limit) {
    const handle = await fs.open(file, constants.O_RDONLY | constants.O_NONBLOCK);
    try {
        const stat = await handle.stat();
        if (!stat.isFile() || stat.size > limit) throw Error('Regular file input required');
        const out = Buffer.alloc(stat.size + 1);
        let at = 0;
        while (at < out.length) {
            const { bytesRead } = await handle.read(out, at, out.length - at, at);
            if (!bytesRead) break;
            at += bytesRead;
        }
        if (at !== stat.size) throw Error('Input changed while reading');
        return out.subarray(0, at);
    } finally {
        await handle.close();
    }
}
const engine = await createNativePublishing({
    worker: values.get('--worker'),
    assets: values.get('--assets'),
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.join(
            // The release's default family unless --fonts names another directory.
            values.get('--fonts') ??
                fileURLToPath(new URL('../dependencies/fonts/tinos', import.meta.url)),
            `Tinos-${f}.ttf`,
        ),
    ),
});
try {
    const file = values.get('--input'),
        bytes = await read(file, Number.MAX_SAFE_INTEGER);
    let state = await engine.snapshot();
    state = await (file.endsWith('.litryn-project')
        ? engine.openProject(nextCommand(state), bytes)
        : engine.openSource(nextCommand(state), bytes));
    if (state.result.status) throw Error('Open refused: ' + state.result.status);
    let automation = null;
    if (evaluate) state = await engine.mutate(nextCommand(state), { kind: 'trust' });
    if (values.has('--batch')) {
        const input = await read(values.get('--batch'), Number.MAX_SAFE_INTEGER);
        automation = await executeBatch(engine, input);
        state = await engine.snapshot();
    }
    if (state.authorized)
        state = await engine.compose({ document: state.document, revision: state.revision });
    const facts = state.layout.publication
        ? await engine.facts(
              { document: state.document, revision: state.revision },
              state.layout.publication.publication,
          )
        : null;
    let preflight = null,
        proof = null,
        proofError = null;
    if (state.layout.publication) {
        const association = { document: state.document, revision: state.revision },
            publication = state.layout.publication.publication;
        const checked = await engine.preflight(association, publication);
        if (checked.state.result.status)
            proofError = 'Native preflight unavailable: ' + checked.state.result.status;
        else {
            preflight = checked.report;
            if (preflight.blocked)
                proofError = 'Preflight blocks proof: ' + preflight.blocked + ' stories';
            else {
                const exported = await engine.proof(association, publication, { format: 'pdf' });
                if (exported.state.result.status)
                    proofError = 'Native proof refused: ' + exported.state.result.status;
                else proof = exported.bytes;
            }
        }
    } else proofError = 'No current complete publication';
    const saved = await engine.saveProject(nextCommand(state));
    if (saved.state.result.status || !saved.bytes) throw Error('Project capture refused');
    const result = {
        version: 1,
        document: state.document,
        revision: state.revision,
        history: state.history,
        trusted: state.trusted,
        layout: state.layout,
        sourceSha256: createHash('sha256').update(state.source).digest('hex'),
        factsSha256: facts?.bytes ? createHash('sha256').update(facts.bytes).digest('hex') : null,
        preflight,
        proofError,
        proofSha256: proof ? createHash('sha256').update(proof).digest('hex') : null,
        automation: automation ? { ...automation, source: undefined } : null,
    };
    const output = path.resolve(values.get('--output'));
    await fs.mkdir(output);
    await writeProjectFile(path.join(output, 'source.litryn'), state.source);
    await writeProjectFile(path.join(output, 'publication.litryn-project'), saved.bytes);
    if (facts?.bytes) await writeOutputFile(path.join(output, 'layout.ltf'), facts.bytes);
    if (proof) await writeOutputFile(path.join(output, 'proof.pdf'), proof);
    // Commit record last: never label a partially written output set complete.
    // Each file appears atomically; the directory itself is new and exclusive.
    await writeProjectFile(
        path.join(output, 'result.json'),
        Buffer.from(JSON.stringify(result, null, 2) + '\n'),
    );
    console.log(JSON.stringify({ output, ...result }));
    if (automation?.failure || (evaluate && (!proof || state.layout.state !== 'current')))
        process.exitCode = 1;
} finally {
    engine.close();
}
