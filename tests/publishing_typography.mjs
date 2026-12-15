// Independent SDK client: checked shared-style edit, exact source difference,
// receipt replay, Undo/Redo and a separate owner's canonical layout/proof.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { createNativePublishing, nextCommand } from '../apps/publishing/native.mjs';
import { sourceDifference } from '../apps/publishing/automation.mjs';
const [worker, assets = process.env.LITRYN_EDITOR_ASSETS, output] = process.argv.slice(2);
const options = {
    worker,
    assets,
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
};
const source = await fs.readFile('examples/typography-styles.litryn');
const engine = await createNativePublishing(options);
const other = await createNativePublishing(options);
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');
const expected = (state) => ({ document: state.document, revision: state.revision });
const mutation = async (owner, state, command) => {
    const next = await owner.mutate(nextCommand(state), command);
    assert.equal(next.result.status, 0);
    return next;
};
try {
    let state = await engine.snapshot();
    state = await engine.openSource(nextCommand(state), source, 'Typography styles.litryn');
    assert.equal(state.result.status, 0);
    assert(!state.trusted);
    const preset = await mutation(engine, state, {
        kind: 'style-create',
        style: 'BookBody',
        // The editor's Book body shortcut, as ordinary values.
        settings: {
            'font-size': { numerator: '11', denominator: '72' },
            language: 'en-us',
            'font-weight': 400,
            italic: false,
            leading: { numerator: '7', denominator: '36' },
            'space-before': { numerator: '0', denominator: '1' },
            'space-after': { numerator: '1', denominator: '12' },
            'break-before': 'none',
            'keep-with-next': 0,
            orphans: 2,
            widows: 2,
        },
        composition: [
            ['align', 1],
            ['hyphenate', 1],
            ['word-spacing.min', '75%'],
            ['word-spacing.max', '150%'],
            ['glyph-scaling.min', '99%'],
            ['glyph-scaling.max', '101%'],
            ['letter-spacing.min', '0%'],
            ['letter-spacing.max', '0%'],
            ['protrusion', 1],
            ['scoring.line-penalty', 10],
            ['scoring.auto-hyphen-penalty', 100],
        ],
    });
    assert(!preset.trusted);
    const presetDifference = sourceDifference(state.source, preset.source);
    assert.equal(presetDifference.remove, 0);
    const presetSettings = await engine.typography(expected(preset), { style: 'BookBody' });
    assert.equal(presetSettings.settings.justify, true);
    // Its hyphen penalty, 100, is what justified text resolves without one, so it is not written.
    assert.equal(presetSettings.settings.scopes[17], 0);
    state = await mutation(engine, preset, { kind: 'undo' });
    assert.deepEqual(state.source, source);
    // A style's protrusion-amounts list is its entries, which the native host spells exactly; the
    // empty list is 0, and a Ratio finer than 0.1% or an entry with neither side refuses.
    const amounts = {
        kind: 'style-composition',
        style: 'Body',
        field: 'protrusion-amounts',
        inherit: false,
        value: [
            { characters: '.,', right: '70%' },
            { characters: '\u201c"', left: '50.5%' },
        ],
    };
    const listed = await mutation(engine, state, amounts);
    assert.match(
        listed.source.toString(),
        /protrusion-amounts: ?\[\(characters: "\.,", right: 70%\), \(characters: "\u201c\\"", left: 50\.5%\)\]/,
    );
    for (const value of [[{ characters: '.', right: '50.05%' }], [{ characters: '.' }], []])
        await assert.rejects(
            async () => engine.mutate(nextCommand(listed), { ...amounts, value }),
            /SDK/,
        );
    const none = await mutation(engine, listed, { ...amounts, value: 0 });
    assert.match(none.source.toString(), /protrusion-amounts: ?\[\]/);
    state = await mutation(engine, none, { kind: 'undo' });
    state = await mutation(engine, state, { kind: 'undo' });
    assert.deepEqual(state.source, source);
    const association = nextCommand(state);
    const command = {
        kind: 'style-composition',
        style: 'Body',
        field: 'scoring.auto-hyphen-penalty',
        inherit: false,
        value: 20000,
    };
    // A range's part is its exact source value; one finer than its unit refuses, never rounds.
    for (const [field, value] of [
        ['word-spacing.max', '133.5%'],
        ['word-spacing.max', 133],
        ['glyph-scaling.max', '100.00001%'],
        ['letter-spacing.min', '-0.4em'],
        ['word-spacing.stretch', '20%'],
        ['font-expansion.stretch', '0.002%'],
        ['tracking.stretch', '0.002em'],
    ])
        await assert.rejects(
            async () => engine.mutate(association, { ...command, field, value }),
            /SDK/,
        );
    const limit = await engine.mutate(association, {
        ...command,
        field: 'word-spacing.max',
        value: '133%',
    });
    assert.equal(limit.result.status, 0);
    assert.match(limit.source.toString(), /word-spacing:\s*\(max:\s*133%/);
    // Each part merges by name: the unwritten min and the desired value stay as inherited.
    assert.deepEqual(
        (await engine.typography(expected(limit), { style: 'Body' })).settings.wordSpacing,
        { min: '80%', desired: '100%', max: '133%' },
    );
    const glyph = await mutation(engine, limit, {
        ...command,
        field: 'letter-spacing.min',
        value: '-0.4%',
    });
    assert.equal(glyph.result.status, 0);
    assert.match(glyph.source.toString(), /letter-spacing:\s*\(min:\s*-0\.4%/);
    assert.deepEqual(
        (await engine.typography(expected(glyph), { style: 'Body' })).settings.letterSpacing,
        { min: '-0.4%', desired: '0%', max: '0%' },
    );
    // A desired value is a part of its own, written between the inherited min and the max.
    const desired = await mutation(engine, glyph, {
        ...command,
        field: 'word-spacing.desired',
        value: '90%',
    });
    assert.match(desired.source.toString(), /word-spacing:\s*\(desired:\s*90%,\s*max:\s*133%/);
    assert.deepEqual(
        (await engine.typography(expected(desired), { style: 'Body' })).settings.wordSpacing,
        { min: '80%', desired: '90%', max: '133%' },
    );
    // Past the max it is refused, and the source stays.
    const past = await engine.mutate(nextCommand(desired), {
        ...command,
        field: 'word-spacing.desired',
        value: '140%',
    });
    assert.notEqual(past.result.status, 0);
    assert.deepEqual(past.source, desired.source);
    state = await mutation(engine, past, { kind: 'undo' });
    state = await mutation(engine, state, { kind: 'undo' });
    state = await mutation(engine, state, { kind: 'undo' });
    assert.deepEqual(state.source, source);
    const undone = nextCommand(state);
    const edited = await engine.mutate(undone, command);
    assert.equal(edited.result.status, 0);
    assert(edited.result.committed);
    assert(!edited.trusted);
    const wanted = Buffer.from(
        source.toString().replace('auto-hyphen-penalty: 0', 'auto-hyphen-penalty: 20000'),
    );
    assert.deepEqual(edited.source, wanted);
    const replay = await engine.mutate(undone, command);
    assert(replay.result.replayed);
    assert.deepEqual(replay.source, wanted);
    state = await mutation(engine, replay, { kind: 'undo' });
    assert.deepEqual(state.source, source);
    state = await mutation(engine, state, { kind: 'redo' });
    assert.deepEqual(state.source, wanted);
    state = await mutation(engine, state, { kind: 'trust' });
    state = await engine.compose(expected(state));
    assert(state.layout.publication);
    const publication = state.layout.publication.publication;
    const facts = await engine.facts(expected(state), publication);
    assert.equal(facts.state.result.status, 0);
    const preflight = await engine.preflight(expected(state), publication);
    assert.equal(preflight.state.result.status, 0);
    assert.equal(preflight.report.blocked, 0);
    const proof = await engine.proof(expected(state), publication, { format: 'pdf' });
    assert.equal(proof.state.result.status, 0);
    assert(proof.bytes);
    let fresh = await other.snapshot();
    fresh = await other.openSource(nextCommand(fresh), wanted, 'Independent.litryn');
    assert(!fresh.trusted);
    fresh = await mutation(other, fresh, { kind: 'trust' });
    fresh = await other.compose(expected(fresh));
    assert(fresh.layout.publication);
    const independent = await other.facts(expected(fresh), fresh.layout.publication.publication);
    assert.deepEqual(independent.bytes, facts.bytes);
    const result = {
        presetDifference,
        effectiveSettings: (await engine.typography(expected(state), { style: 'Body' })).settings,
        sourceBefore: sha(source),
        sourceAfter: sha(wanted),
        difference: sourceDifference(source, wanted),
        operation: edited.result,
        exactUndo: true,
        exactRedo: true,
        replayed: true,
        independentNativeFacts: true,
        canonical: sha(facts.bytes),
        proof: sha(proof.bytes),
        preflight: preflight.report,
        wasm: 'UNRUN by this native demonstration',
    };
    if (output) {
        await fs.mkdir(output);
        await fs.writeFile(
            path.join(output, 'result.json'),
            JSON.stringify(result, null, 2) + '\n',
        );
        await fs.writeFile(path.join(output, 'before.litryn'), source);
        await fs.writeFile(path.join(output, 'after.litryn'), wanted);
        await fs.writeFile(path.join(output, 'layout.ltf'), facts.bytes);
        await fs.writeFile(path.join(output, 'proof.pdf'), proof.bytes);
    }
    console.log(JSON.stringify(result));
} finally {
    engine.close();
    other.close();
}
