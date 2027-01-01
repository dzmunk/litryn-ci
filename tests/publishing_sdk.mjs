import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';
import { spawnSync } from 'node:child_process';
import { executeBatch } from '../apps/publishing/automation.mjs';
import { connectPublishing } from '../apps/publishing/client.mjs';
import { decodeProject, encodeProject, writeProjectEntries } from '../apps/editor/host/project.mjs';
import { createNativePublishing, nextCommand, SDK_VERSION } from '../apps/publishing/native.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
const worker = path.resolve(process.argv[2]),
    assets = process.env.LITRYN_EDITOR_ASSETS;
const options = {
    worker,
    assets,
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
};
{
    const client = await connectPublishing({ post: async () => ({}), close() {} });
    const original = globalThis.structuredClone;
    let copied = 0;
    globalThis.structuredClone = (value) => {
        copied++;
        return original(value);
    };
    try {
        assert.throws(
            () =>
                client.mutate(
                    { document: '1', revision: '1', sequence: '1' },
                    {
                        kind: 'source',
                        changes: [
                            ...Array.from({ length: 1025 }, () => ({ from: 0, to: 0, text: '' })),
                            { from: 1, to: 0, text: '' },
                        ],
                    },
                ),
            /SDK command/,
        );
        assert.equal(copied, 0, 'malformed command refused before structured cloning');
    } finally {
        globalThis.structuredClone = original;
        client.close();
    }
    console.log('PASS SDK command preflight before copy');
    if (process.argv.includes('--command-admission')) process.exit(0);
}
{
    let calls = 0;
    await assert.rejects(
        executeBatch(
            {
                snapshot: async () => {
                    calls++;
                    return { source: Buffer.from('x') };
                },
                mutate: async () => {
                    calls++;
                    return { result: { status: 0 } };
                },
            },
            Buffer.from(
                JSON.stringify({
                    version: 1,
                    commands: [
                        {
                            expected: { document: '1', revision: '1', sequence: '1' },
                            command: { kind: 'trust' },
                        },
                    ],
                }),
            ),
        ),
        /cannot grant trust/,
    );
    assert.equal(calls, 0, 'batch consent rejected before querying or commanding owner');
    console.log('PASS batch cannot grant trust');
    if (process.argv.includes('--batch-trust')) process.exit(0);
}
if (process.platform === 'linux') {
    const tmp = temporaryDirectory('litryn-sdk-fifo-'),
        input = path.join(tmp, 'input');
    try {
        assert.equal(spawnSync('mkfifo', [input]).status, 0);
        const result = spawnSync(
            process.execPath,
            [
                'tools/publish.mjs',
                '--worker',
                worker,
                '--assets',
                assets,
                '--fonts',
                'dependencies/fonts/tinos',
                '--input',
                input,
                '--output',
                path.join(tmp, 'out'),
            ],
            { encoding: 'utf8', timeout: 10000 },
        );
        assert(
            !result.error,
            'regular-file refusal must complete without waiting for FIFO writer: ' + result.error,
        );
        assert.notEqual(result.status, 0);
        assert.match(result.stderr, /Regular file input required/);
        await assert.rejects(fs.stat(path.join(tmp, 'out')), /ENOENT/);
        console.log('PASS headless FIFO refusal without output');
    } finally {
        await fs.rm(tmp, { recursive: true, force: true });
    }
    if (process.argv.includes('--fifo')) process.exit(0);
}
const initialMarkup = await fs.readFile('apps/publishing/index.html', 'utf8');
const controls = [...initialMarkup.matchAll(/<(button|input|select|textarea)\b([^>]*)>/g)];
assert(controls.length > 8);
assert(
    controls.every((match) => /\bdisabled\b/.test(match[2])),
    'independent host controls disabled before async startup owns handlers/session',
);
const engine = await createNativePublishing(options);
const token = (s) => ({ document: s.document, revision: s.revision });
let second;
try {
    assert.equal(engine.version, SDK_VERSION);
    const source = Buffer.from(
        '\ufeff' +
            (await fs.readFile('examples/publishing-blank.litryn', 'utf8'))
                .replace('\\blankline', 'Alpha')
                .replaceAll('\n', '\r\n'),
    );
    let s = await engine.snapshot();
    const caller = Buffer.from(source),
        opening = engine.openSource(nextCommand(s), caller, 'Portable.litryn');
    caller.fill(0);
    await assert.rejects(engine.snapshot(), /in flight/);
    s = await opening;
    assert.deepEqual(s.source, source);
    assert(!s.trusted);
    assert.equal(s.history.steps, 0);
    let g = await engine.graph(token(s));
    assert.equal(g.graph.outcome, 0);
    assert.equal(g.graph.frames[0].id, 'frame');
    // A query's result names what it describes and whether it was answered, nothing else.
    assert.deepEqual(Object.keys(g).sort(), ['document', 'graph', 'revision', 'status']);
    assert.deepEqual([g.document, g.revision, g.status], [s.document, s.revision, 0]);
    assert(!(await engine.snapshot()).trusted, 'reading the graph trusts nothing');
    // Nothing in this source can execute, so it composes without an authorization grant.
    assert.equal((await engine.compose(token(s))).layout.state, 'current');
    s = await engine.snapshot();
    s = await engine.mutate(nextCommand(s), { kind: 'trust' });
    assert(s.trusted);
    s = await engine.compose(token(s));
    assert.equal(s.layout.state, 'current');
    const original = await engine.facts(token(s), s.layout.publication.publication);
    assert.equal(original.status, 0);
    assert(original.bytes.length > 56);
    // Caller mutation while a native font read is held must not change admitted argv.
    const capturedOptions = { ...options, fonts: [...options.fonts] },
        readFile = fs.readFile;
    let release, entered;
    const gate = new Promise((resolve) => (release = resolve)),
        reached = new Promise((resolve) => (entered = resolve));
    fs.readFile = async (file, ...args) => {
        const value = await readFile(file, ...args);
        if (file === options.fonts[0]) {
            entered();
            await gate;
        }
        return value;
    };
    let captured;
    try {
        const creating = createNativePublishing(capturedOptions);
        await reached;
        capturedOptions.fonts[0] = options.fonts[1];
        release();
        captured = await creating;
        let loaded = await captured.snapshot();
        loaded = await captured.openSource(nextCommand(loaded), source);
        loaded = await captured.mutate(nextCommand(loaded), { kind: 'trust' });
        loaded = await captured.compose(token(loaded));
        assert.deepEqual(
            loaded.profile,
            s.profile,
            'font read/argv uses the same captured admission',
        );
        const actual = await captured.facts(token(loaded), loaded.layout.publication.publication);
        assert(
            actual.bytes.equals(original.bytes),
            'captured font paths preserve exact admitted font bytes and layout',
        );
    } finally {
        release();
        fs.readFile = readFile;
        captured?.close();
    }
    const proofToken = token(s),
        proofPublication = s.layout.publication.publication;
    const preflight = await engine.preflight(proofToken, proofPublication);
    assert.equal(preflight.status, 0);
    assert.deepEqual(preflight.report, { pages: 1, blocked: 0, flags: [0] });
    preflight.report.flags[0] = 7;
    assert.equal(
        (await engine.preflight(proofToken, proofPublication)).report.flags[0],
        0,
        'detached preflight',
    );
    const pdf = await engine.proof(proofToken, proofPublication, { format: 'pdf' });
    const svgOptions = { format: 'svg', page: 0 },
        pendingSvg = engine.proof(proofToken, proofPublication, svgOptions);
    svgOptions.page = 31;
    const svg = await pendingSvg;
    assert.equal(pdf.status, 0);
    assert.equal(svg.status, 0);
    assert(pdf.bytes.subarray(0, 8).equals(Buffer.from('%PDF-1.7')));
    assert(svg.bytes.subarray(0, 8).equals(Buffer.from('<svg xml')));
    assert.equal(pdf.revision, s.revision);
    assert.deepEqual((await engine.snapshot()).history, s.history);
    for (const bad of [
        { format: 'pdf', page: 0 },
        { format: 'svg' },
        { format: 'svg', page: -1 },
        { format: 'svg', page: 2 ** 53 },
        { format: 'svg', page: 0.5 },
        { format: 'svg', page: '0' },
        { format: 'png' },
        { format: 'pdf', extra: true },
    ])
        assert.throws(() => engine.proof(proofToken, proofPublication, bad), /PDF or zero-based/);
    assert.throws(() => engine.preflight(proofToken, '0'), /current publication/);
    // Embedding licences are the caller's, by SHA-256, the whole list (the host route's test is
    // editor_library_host's): they change no source or history.
    for (const bad of [['abc'], 'f'.repeat(64), [7]])
        assert.throws(() => engine.embeddingLicensed(bad), /SHA-256s/);
    const licensed = await engine.embeddingLicensed(['F'.repeat(64)]);
    assert.equal(licensed.revision, s.revision);
    assert.deepEqual(licensed.history, s.history);
    await engine.embeddingLicensed([]);
    const firstPub = s.layout.publication.publication,
        history = s.history;
    s = await engine.compose(token(s));
    assert.notEqual(s.layout.publication.publication, firstPub);
    assert.deepEqual(
        (await engine.facts(token(s), s.layout.publication.publication)).bytes,
        original.bytes,
    );
    assert.equal((await engine.preflight(token(s), firstPub)).report, null);
    assert.equal((await engine.proof(token(s), firstPub, { format: 'pdf' })).bytes, null);
    assert(
        (
            await engine.proof(token(s), s.layout.publication.publication, { format: 'pdf' })
        ).bytes.equals(pdf.bytes),
        'same native proof across cold publication identity',
    );
    assert(
        (
            await engine.proof(token(s), s.layout.publication.publication, {
                format: 'svg',
                page: 0,
            })
        ).bytes.equals(svg.bytes),
    );
    assert.equal(
        (await engine.proof(token(s), s.layout.publication.publication, { format: 'svg', page: 1 }))
            .bytes,
        null,
        'in-range wire page still requires actual native page',
    );
    assert.equal((await engine.facts(token(s), firstPub)).bytes, null);
    assert.deepEqual((await engine.snapshot()).history, history);
    const from = s.projection.indexOf('Alpha'),
        intent = { kind: 'source', changes: [{ from, to: from + 5, text: 'Beta' }] },
        receipt = nextCommand(s);
    const writing = engine.mutate(receipt, intent);
    intent.changes[0].text = 'Unsubmitted';
    s = await writing;
    assert.equal(s.result.status, 0);
    assert(s.result.committed);
    assert.equal(s.history.steps, 1);
    assert(s.projection.includes('Beta'));
    assert(!s.projection.includes('Unsubmitted'));
    const observed = await engine.snapshot();
    assert.equal(
        observed.result.committed,
        false,
        'snapshot does not report prior command commitment',
    );
    assert.equal(observed.result.replayed, false);
    const repeated = await engine.mutate(receipt, {
        kind: 'source',
        changes: [{ from, to: from + 5, text: 'Beta' }],
    });
    assert(repeated.result.replayed);
    assert.deepEqual(repeated.source, s.source);
    assert.equal(repeated.history.steps, 1);
    assert.equal(
        (await engine.snapshot()).result.replayed,
        false,
        'snapshot does not report prior receipt replay',
    );
    const changed = await engine.mutate(receipt, {
        kind: 'source',
        changes: [{ from, to: from + 5, text: 'Other' }],
    });
    assert.notEqual(changed.result.status, 0);
    assert.deepEqual(changed.source, s.source);
    s = await engine.mutate(nextCommand(s), { kind: 'undo' });
    assert.deepEqual(s.source, source);
    s = await engine.compose(token(s));
    assert.deepEqual(
        (await engine.facts(token(s), s.layout.publication.publication)).bytes,
        original.bytes,
    );
    s = await engine.mutate(nextCommand(s), {
        kind: 'frame-geometry',
        frame: 'frame',
        values: { width: { numerator: '5', denominator: '1' } },
    });
    assert.equal(s.result.status, 0);
    assert(s.result.committed);
    g = await engine.graph(token(s));
    assert.equal(g.graph.frames[0].lengths[2].numerator, '5');
    s = await engine.mutate(nextCommand(s), { kind: 'undo' });
    assert.deepEqual(s.source, source);
    s = await engine.compose(token(s));
    const saved = await engine.saveProject(nextCommand(s));
    assert(saved.bytes.length);
    assert.deepEqual(saved.state.source, source);
    second = await createNativePublishing(options);
    let other = await second.snapshot();
    other = await second.openProject(nextCommand(other), saved.bytes);
    assert(!other.trusted);
    assert.equal(other.history.steps, 0);
    assert.deepEqual(other.source, source);
    assert.deepEqual(other.profile, s.profile);
    // It says what of a project is not this build's, or another release's: here nothing.
    assert.deepEqual([other.result.differs, other.result.releaseDiffers], [[], []]);
    assert.equal((await second.snapshot()).result.differs, undefined);
    const parts = await decodeProject(saved.bytes);
    const group = (kind) => parts.manifest[kind].map((entry) => parts.entries.get(entry.path));
    {
        const saving = JSON.parse(parts.entries.get('profile.json'));
        saving.resources.hyphenation[0].sha256 = 'a'.repeat(64);
        saving.build.inputs = 'b'.repeat(64);
        const carried = await encodeProject(
            await writeProjectEntries({
                source: parts.entries.get('source.litryn'),
                profile: Buffer.from(JSON.stringify(saving)),
                fonts: group('fonts'),
                licenses: group('licenses'),
                catalogue: [
                    {
                        path: 'stix-two-math/STIXTwoMath-Regular.otf',
                        family: 'STIX Two Math',
                        version: '2.12',
                        bytes: Buffer.alloc(64, 1),
                    },
                ],
            }),
        );
        const opened = await second.openProject(nextCommand(other), carried);
        assert.equal(opened.result.status, 0);
        assert.deepEqual(opened.source, source);
        assert.deepEqual(opened.result.differs, ['resources', 'build']);
        assert.deepEqual(opened.result.releaseDiffers, ['STIX Two Math 2.12']);
        other = await second.openProject(nextCommand(opened), saved.bytes);
    }
    {
        // A file the engine refuses refuses openProject whole: the current document stays.
        const refusedProject = await encodeProject(
            await writeProjectEntries({
                source: parts.entries.get('source.litryn'),
                profile: parts.entries.get('profile.json'),
                fonts: group('fonts'),
                licenses: group('licenses'),
                assets: [{ path: 'images/bad.png', bytes: Buffer.alloc(64) }],
            }),
        );
        const refused = await second.openProject(nextCommand(other), refusedProject);
        assert.notEqual(refused.result.status, 0);
        assert.equal(refused.result.refusedFile, 'images/bad.png');
        assert.equal(refused.document, other.document);
        assert.equal(refused.revision, other.revision);
        assert.deepEqual(refused.source, other.source);
        assert.equal(refused.history.steps, other.history.steps);
        other = refused;
    }
    other = await second.mutate(nextCommand(other), { kind: 'trust' });
    other = await second.compose(token(other));
    assert.deepEqual(
        (await second.facts(token(other), other.layout.publication.publication)).bytes,
        original.bytes,
        'independent owner resolved project canonical facts',
    );
    // The same independent resolved project yields byte-identical proof, without
    // silently completing or upgrading composition inside export.
    assert(
        (
            await second.proof(token(other), other.layout.publication.publication, {
                format: 'pdf',
            })
        ).bytes.equals(pdf.bytes),
    );
    assert(
        (
            await second.proof(token(other), other.layout.publication.publication, {
                format: 'svg',
                page: 0,
            })
        ).bytes.equals(svg.bytes),
    );
    const fitSource = Buffer.from(other.source),
        fitHistory = { ...other.history };
    other = await second.mutate(nextCommand(other), {
        kind: 'page-tree',
        action: 'delete',
        ids: ['frame'],
    });
    other = await second.compose(token(other));
    assert.equal(other.layout.state, 'current');
    const blocked = await second.preflight(token(other), other.layout.publication.publication);
    assert.equal(blocked.report.blocked, 1);
    assert(blocked.report.flags[0] & 2);
    const blockedState = await second.snapshot();
    for (const format of [{ format: 'pdf' }, { format: 'svg', page: 0 }])
        assert.equal(
            (await second.proof(token(other), other.layout.publication.publication, format)).bytes,
            null,
        );
    assert.deepEqual((await second.snapshot()).source, blockedState.source);
    assert.deepEqual((await second.snapshot()).history, blockedState.history);
    other = await second.mutate(nextCommand(other), { kind: 'undo' });
    assert.deepEqual(other.source, fitSource);
    assert.equal(other.history.cursor, fitHistory.cursor);
    other = await second.compose(token(other));
    assert(
        (
            await second.proof(token(other), other.layout.publication.publication, {
                format: 'pdf',
            })
        ).bytes.equals(pdf.bytes),
    );
    // A problem never prevents exact source queries, checked repair or undo: a call to no
    // command stands in where it is, the document still composes, and it is listed.
    const broken = Buffer.from(source.toString().replace('Alpha', '\\unknown'));
    other = await second.openSource(nextCommand(other), broken);
    other = await second.mutate(nextCommand(other), { kind: 'trust' });
    other = await second.compose(token(other));
    assert.equal(other.layout.state, 'current');
    assert(other.layout.problems.some((problem) => problem.code === 2005));
    assert.deepEqual(other.source, broken);
    // Its proof is refused, unless the options ask for it with its problems, which writes it as it
    // composes: the editor's Export anyway.
    const withProblems = other.layout.publication.publication;
    assert.equal((await second.proof(token(other), withProblems, { format: 'pdf' })).bytes, null);
    const anyway = await second.proof(token(other), withProblems, {
        format: 'pdf',
        problems: true,
    });
    assert.equal(anyway.bytes.subarray(0, 8).toString(), '%PDF-1.7');
    assert(
        (
            await second.proof(token(other), withProblems, {
                format: 'svg',
                page: 0,
                problems: true,
            })
        ).bytes.length > 0,
    );
    assert.throws(
        () => second.proof(token(other), withProblems, { format: 'pdf', problems: false }),
        /PDF or zero-based/,
    );
    const bad = other.projection.indexOf('\\unknown');
    other = await second.mutate(nextCommand(other), {
        kind: 'source',
        changes: [{ from: bad, to: bad + 8, text: 'Alpha' }],
    });
    assert.equal(other.result.status, 0);
    assert.deepEqual(other.source, source);
    other = await second.compose(token(other));
    assert.equal(other.layout.state, 'current');
    assert.deepEqual(
        (await second.facts(token(other), other.layout.publication.publication)).bytes,
        original.bytes,
    );
    const detached = await second.snapshot();
    detached.source.fill(0);
    assert.deepEqual((await second.snapshot()).source, source);
    assert.throws(
        () =>
            engine.mutate(nextCommand(saved.state), {
                kind: 'source',
                writer: 'foreign',
                changes: [],
            }),
        /SDK command/,
    );
    // A page-tree command has no `values` or `reset`: like any other unknown key, each is refused.
    for (const extra of [{ values: { x: { numerator: '1', denominator: '1' } } }, { reset: true }])
        assert.throws(
            () =>
                engine.mutate(nextCommand(saved.state), {
                    kind: 'page-tree',
                    action: 'set',
                    ids: ['frame'],
                    ...extra,
                }),
            /SDK command/,
        );
    // An image has no id: a name never creates or reaches one, and a new one has no key.
    for (const image of [
        { operation: 'fit-once', imageId: 'photo' },
        { operation: 'fit-once', imageId: '' },
        {
            operation: 'create',
            imageId: 'photo',
            pageId: 'p',
            digest: '0'.repeat(64),
            lengths: [null, null, null, null],
        },
        {
            operation: 'create',
            imageId: '#0',
            pageId: 'p',
            digest: '0'.repeat(64),
            lengths: [null, null, null, null],
        },
    ])
        assert.throws(
            () => engine.mutate(nextCommand(saved.state), { kind: 'image-edit', ...image }),
            /SDK command/,
        );
    assert.throws(
        () => engine.mutate({ document: '01', revision: '1', sequence: '1' }, { kind: 'undo' }),
        /Expected/,
    );
    const initial = await second.snapshot(),
        first = nextCommand(initial);
    const batch = Buffer.from(
        JSON.stringify({
            version: 1,
            commands: [
                {
                    expected: first,
                    command: {
                        kind: 'frame-geometry',
                        frame: 'frame',
                        values: { width: { numerator: '5', denominator: '1' } },
                    },
                },
                {
                    expected: { ...first, sequence: String(BigInt(first.sequence) + 1n) },
                    command: { kind: 'undo' },
                },
            ],
        }),
    );
    const automated = await executeBatch(second, batch);
    assert(automated.failure);
    assert.equal(automated.results.length, 2);
    assert.equal(automated.results[0].status, 0);
    assert.notEqual(
        automated.results[1].status,
        0,
        'batch never silently advances a stale revision',
    );
    const difference = automated.difference;
    assert(
        Buffer.concat([
            initial.source.subarray(0, difference.start),
            Buffer.from(difference.insert, 'base64'),
            initial.source.subarray(difference.start + difference.remove),
        ]).equals(automated.source),
    );
    other = await second.snapshot();
    other = await second.mutate(nextCommand(other), { kind: 'undo' });
    assert.deepEqual(other.source, source);
    const closing = second.mutate(nextCommand(other), { kind: 'undo' });
    second.close();
    await assert.rejects(closing, /closed|disconnect/i);
    await assert.rejects(second.snapshot(), /closed/);
    console.log(
        'PASS experimental SDK native owners: untrusted exact Open, captured intent, busy/close, current facts, stale/replay/changed duplicate, frame mutation, invalid-render repair, Undo and independent project host',
    );
} finally {
    engine.close();
    second?.close();
}
{
    // Artworks no declaration names, a one-off mask and shapes in text, in a group there and as a
    // figure's picture, reach the graph as `@artworkN`, a name no source can spell, and no
    // listing of declared artworks shows them.
    const third = await createNativePublishing(options);
    try {
        let t = await third.snapshot();
        t = await third.openSource(
            nextCommand(t),
            Buffer.from(
                '\\page(p, width: 2in, height: 2in){\\group(mask: \\group{\\rectangle(width: 1in, ' +
                    'height: 1in, fill: black)}){\\rectangle(width: 1in, height: 1in, fill: black)}}\n' +
                    '\\paginate(t){Lead \\rectangle(width: 3mm, height: 3mm, fill: black) and ' +
                    '\\group{\\ellipse(width: 3mm, height: 3mm, fill: black)} tail.\n\n' +
                    '\\figure{\\ellipse(width: 1in, height: 0.5in, fill: black)}}\n',
            ),
        );
        const { graph } = await third.graph({ document: t.document, revision: t.revision });
        assert.equal(graph.outcome, 0);
        assert.deepEqual(
            graph.owners.filter((o) => o.kind === 'artwork').map((o) => o.id),
            ['@artwork1', '@artwork2', '@artwork3', '@artwork4'],
        );
        console.log('PASS unnamed artworks reach the graph as @artworkN');
        // One instance per distinct set of a use's inputs (LANGUAGE §12 "Inputs"), shared by
        // the uses giving the same values; a use giving none draws the artwork itself.
        t = await third.openSource(
            nextCommand(t),
            Buffer.from(
                '\\let(rust: (r: 160, g: 70, b: 40))\n' +
                    '\\artwork(brand, inputs: (tone: black, size: 1in)){\\rectangle(width: size, ' +
                    'height: 1in, fill: tone)}\n' +
                    '\\page(p, width: 8in, height: 2in){\\brand(x: 0in) \\brand(x: 2in, tone: rust) ' +
                    '\\brand(x: 4in, tone: rust) \\brand(x: 6in, size: 0.5in)}\n',
            ),
        );
        const drawn = await third.graph({ document: t.document, revision: t.revision });
        assert.equal(drawn.graph.outcome, 0);
        assert.deepEqual(
            drawn.graph.owners.filter((o) => o.kind === 'artwork').map((o) => o.id),
            ['brand', '@instance1', '@instance2'],
        );
        console.log('PASS each distinct set of inputs reaches the graph as one @instanceN');
        // Any page of a publication proofs as SVG: the fortieth of forty.
        let pages = '';
        for (let k = 1; k <= 40; ++k)
            pages += `\\page(p${k}, width: 2in, height: 2in){\\rectangle(width: ${k}mm, height: 1in, fill: black)}\n`;
        t = await third.openSource(nextCommand(t), Buffer.from(pages));
        t = await third.mutate(nextCommand(t), { kind: 'trust' });
        t = await third.compose({ document: t.document, revision: t.revision });
        assert.equal(t.layout.state, 'current');
        const last = await third.proof(
            { document: t.document, revision: t.revision },
            t.layout.publication.publication,
            { format: 'svg', page: 39 },
        );
        assert.equal(last.status, 0);
        assert(last.bytes.subarray(0, 8).equals(Buffer.from('<svg xml')));
        const first = await third.proof(
            { document: t.document, revision: t.revision },
            t.layout.publication.publication,
            { format: 'svg', page: 0 },
        );
        assert(!first.bytes.equals(last.bytes), 'the fortieth page is its own');
        console.log('PASS the fortieth page of forty proofs as SVG');
    } finally {
        third.close();
    }
}

// Real headless SDK entry point, exact source and checked native proof, no browser
// or hidden evaluation. Existing output is never replaced by another invocation.
{
    const root = temporaryDirectory('litryn-headless-proof-');
    const source = Buffer.from(
        (await fs.readFile('examples/publishing-blank.litryn', 'utf8')).replace(
            '\\blankline',
            'Headless proof.',
        ),
    );
    const input = path.join(root, 'Input.litryn');
    await fs.writeFile(input, source);
    const run = (output, evaluate = true, extra = []) =>
        spawnSync(
            process.execPath,
            [
                'tools/publish.mjs',
                '--worker',
                worker,
                '--assets',
                assets,
                '--fonts',
                'dependencies/fonts/tinos',
                '--input',
                input,
                '--output',
                path.join(root, output),
                ...(evaluate ? ['--evaluate'] : []),
                ...extra,
            ],
            { encoding: 'utf8', timeout: 15000 },
        );
    try {
        const first = run('fit');
        assert.equal(first.status, 0, first.stderr);
        const result = JSON.parse(await fs.readFile(path.join(root, 'fit', 'result.json'), 'utf8'));
        assert.deepEqual(result.preflight, { pages: 1, blocked: 0, flags: [0] });
        assert.equal(result.proofError, null);
        assert.equal(result.history.steps, 0);
        const proof = await fs.readFile(path.join(root, 'fit', 'proof.pdf'));
        assert.equal(proof.subarray(0, 8).toString(), '%PDF-1.7');
        assert.equal(
            (await import('node:crypto')).createHash('sha256').update(proof).digest('hex'),
            result.proofSha256,
        );
        assert.deepEqual(await fs.readFile(path.join(root, 'fit', 'source.litryn')), source);
        const repeat = run('fit');
        assert.notEqual(repeat.status, 0);
        assert.match(repeat.stderr, /EEXIST/);
        assert.deepEqual(await fs.readFile(path.join(root, 'fit', 'proof.pdf')), proof);
        const untrusted = run('untrusted', false);
        assert.equal(untrusted.status, 0, untrusted.stderr);
        // No Lua in this source: it composes and proofs with no authorization grant.
        const quiet = JSON.parse(
            await fs.readFile(path.join(root, 'untrusted', 'result.json'), 'utf8'),
        );
        assert(!quiet.trusted);
        assert.equal(quiet.proofError, null);
        assert.equal(quiet.proofSha256, result.proofSha256);
        const batch = path.join(root, 'batch.json'),
            from = source.toString().indexOf('Headless proof.');
        assert(from > 0);
        await fs.writeFile(
            batch,
            JSON.stringify({
                version: 1,
                commands: [
                    {
                        expected: { document: '2', revision: '1', sequence: '2' },
                        command: {
                            kind: 'source',
                            changes: [{ from, to: from + 15, text: 'Edited proof.' }],
                        },
                    },
                    {
                        expected: { document: '2', revision: '2', sequence: '3' },
                        command: {
                            kind: 'frame-geometry',
                            frame: 'frame',
                            values: { width: { numerator: '5', denominator: '1' } },
                        },
                    },
                ],
            }),
        );
        const automated = run('automated', true, ['--batch', batch]);
        assert.equal(automated.status, 0, automated.stderr);
        const automation = JSON.parse(
            await fs.readFile(path.join(root, 'automated', 'result.json'), 'utf8'),
        );
        assert.equal(automation.history.steps, 2);
        assert.equal(automation.automation.failure, null);
        const edited = Buffer.from(
            source
                .toString()
                .replace('Headless proof.', 'Edited proof.')
                .replace('width: 6in, height: 8in', 'width: 5in, height: 8in'),
        );
        assert.deepEqual(await fs.readFile(path.join(root, 'automated', 'source.litryn')), edited);
        assert(automation.proofSha256);
        const blocked = Buffer.from(
            source.toString().replace('width: 6in, height: 8in)', 'width: 6in, height: 1pt)'),
        );
        assert(!blocked.equals(source));
        await fs.writeFile(input, blocked);
        const refusal = run('blocked');
        assert.equal(refusal.status, 1, refusal.stderr);
        const refused = JSON.parse(
            await fs.readFile(path.join(root, 'blocked', 'result.json'), 'utf8'),
        );
        assert.equal(refused.preflight.blocked, 1);
        assert.equal(refused.proofSha256, null);
        assert.match(refused.proofError, /Preflight blocks/);
        await assert.rejects(fs.stat(path.join(root, 'blocked', 'proof.pdf')), /ENOENT/);
        assert.deepEqual(await fs.readFile(path.join(root, 'blocked', 'source.litryn')), blocked);
        assert.deepEqual(
            await fs.readFile(path.join(root, 'fit', 'proof.pdf')),
            proof,
            'previous complete destination preserved across blocked export',
        );
        const invalid = Buffer.from(source.toString().replace('Headless proof.', '\\undefined'));
        await fs.writeFile(input, invalid);
        const broken = run('invalid');
        assert.equal(broken.status, 1, broken.stderr);
        const invalidResult = JSON.parse(
            await fs.readFile(path.join(root, 'invalid', 'result.json'), 'utf8'),
        );
        // A call to no command stands in and the document composes, but it is never final output.
        assert.equal(invalidResult.proofSha256, null);
        assert.equal(invalidResult.layout.state, 'current');
        assert.match(invalidResult.proofError, /Preflight blocks/);
        assert.deepEqual(await fs.readFile(path.join(root, 'invalid', 'source.litryn')), invalid);
        console.log(
            'PASS headless proof: real explicit-trust composition, exact PDF/source, preflight refusal, atomic files, exclusive destination and untrusted source-only capture',
        );
    } finally {
        await fs.rm(root, { recursive: true, force: true });
    }
}

// The headless SDK reads and edits the readable authoring surface natively: a
// checked geometry command changes exactly one owned value and proofs compose.
{
    const root = temporaryDirectory('litryn-headless-readable-');
    const source = Buffer.from(
        (await fs.readFile('examples/authoring-blank.litryn', 'utf8'))
            .replace('{\\blankline}', '{Readable headless proof.}')
            .replaceAll('\n', '\r\n'),
    );
    const input = path.join(root, 'Readable.litryn');
    await fs.writeFile(input, source);
    const batch = path.join(root, 'batch.json');
    await fs.writeFile(
        batch,
        JSON.stringify({
            version: 1,
            commands: [
                {
                    expected: { document: '2', revision: '1', sequence: '2' },
                    command: {
                        kind: 'frame-geometry',
                        frame: 'frame',
                        values: { width: { numerator: '11', denominator: '2' } },
                    },
                },
            ],
        }),
    );
    try {
        const run = spawnSync(
            process.execPath,
            [
                'tools/publish.mjs',
                '--worker',
                worker,
                '--assets',
                assets,
                '--fonts',
                'dependencies/fonts/tinos',
                '--input',
                input,
                '--output',
                path.join(root, 'out'),
                '--evaluate',
                '--batch',
                batch,
            ],
            { encoding: 'utf8', timeout: 120000 },
        );
        assert.equal(run.status, 0, run.stderr);
        const result = JSON.parse(await fs.readFile(path.join(root, 'out', 'result.json'), 'utf8'));
        assert.deepEqual(result.preflight, { pages: 1, blocked: 0, flags: [0] });
        assert.equal(result.history.steps, 1);
        assert.equal(result.automation.failure, null);
        assert.deepEqual(
            await fs.readFile(path.join(root, 'out', 'source.litryn')),
            Buffer.from(
                source.toString().replace('width: 6in, height: 8in', 'width: 5.5in, height: 8in'),
            ),
        );
        assert.equal(
            (await fs.readFile(path.join(root, 'out', 'proof.pdf'))).subarray(0, 8).toString(),
            '%PDF-1.7',
        );
        console.log(
            'PASS headless readable authoring: native parse, exact one-value CRLF-preserving edit, preflight and proof',
        );
    } finally {
        await fs.rm(root, { recursive: true, force: true });
    }
}
