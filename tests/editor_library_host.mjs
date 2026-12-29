// The real shared host and native worker: Open with a library, the Dependencies listing, a
// library edit recomposing its dependent with no source revision, trust, and project capture
// and reopen preserving exact module identities while importing no trust.
import assert from 'node:assert/strict';
import path from 'node:path';
import fs from 'node:fs/promises';
import { createHash } from 'node:crypto';
import { decodeProject } from '../apps/editor/host/project.mjs';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { OP, VERSION } from '../apps/editor/host/protocol_constants.mjs';
import { pdfText } from './pdf_streams.mjs';
import { portableAssets } from './portable_assets.mjs';

const executable = path.resolve(process.argv[2]);
const worker = new EditorWorker(executable, [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
]);
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');
const library = await fs.readFile('examples/house-style/styles/house.litryn');
const report = await fs.readFile('examples/house-style/report.litryn');
const base64 = (bytes) => Buffer.from(bytes).toString('base64');
try {
    const portable = await portableAssets();
    const manifest = {
        ...portable.manifest,
        workerProtocol: VERSION,
        nativeBuild: JSON.parse(await fs.readFile(executable + '.build.json', 'utf8'))
            .configuration,
    };
    const host = await createEditorHost({
        worker,
        starter: await fs.readFile('examples/authoring-blank.litryn'),
        manifest,
        fontIdentities: portable.fontIdentities,
        projectAssets: portable.projectAssets,
    });
    const writer = 'library-writer-aaaaaaaaaaaaa',
        page = 'library-page-aaaaaaaaaaaaaaa';
    let current = await host.post('lease', { writer, page });
    const post = (route, extra = {}) =>
        host.post(route, {
            writer,
            page,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    const nextSequence = () => String(BigInt(current.highWater) + 1n);
    const dependencies = async () => JSON.parse((await post('library-state')).dependencies);

    // Open with no library: the \use is a located problem and Dependencies shows it missing.
    assert.equal(current.untouched, 'new', 'the document the session begins with');
    // What does not say where it comes from may hold work no file has, as a restored copy does.
    current = await post('open', { sequence: nextSequence(), bytes: base64(report), name: 'a' });
    assert.equal(current.untouched, null);
    current = await post('open', {
        sequence: nextSequence(),
        bytes: base64(report),
        name: 'report.litryn',
        untouched: 'opened',
    });
    assert.equal(current.untouched, 'opened');
    let state = await dependencies();
    assert.equal(state.uses[0].status, 'missing');
    assert.equal(state.uses[0].path, 'styles/house.litryn');
    current = await post('render', { sections: true });
    // A missing library stands in: its \use is left out, each name it would give is a problem
    // of its own, and the rest publishes.
    assert.equal(current.renderStatus, 0, JSON.stringify(current.problems));
    assert(
        current.problems.some((p) => p.code === 3000 + 2),
        'located at the \\use',
    );

    // Supplying the file resolves it. Its Lua needs the same explicit grant as the document's.
    const revision = current.revision;
    current = await post('library-supply', { path: 'styles/house.litryn', bytes: base64(library) });
    assert.equal(current.revision, revision, 'a library file has no source revision');
    assert.equal(current.untouched, null, 'a file supplied is a change no file has yet');
    assert.equal(current.authorized, false, 'library Lua is not authorized');
    state = await dependencies();
    assert.equal(state.trustRequired, true);
    assert.equal(state.uses[0].status, 'ready');
    assert.equal(state.uses[0].writable, true);
    assert.equal(state.uses[0].sha256, sha(library));
    assert.deepEqual(state.uses[0].styles, [
        'house.body',
        'house.lead',
        'house.aside',
        'house.lead-in',
        'house.kicker',
        'house.banner',
        'house.callout',
        'house.tab',
        'house.lift',
    ]);
    // The graph tells the commands declared while untrusted, qualified and with nothing executed.
    const { commands } = (await post('publishing-state')).publishing;
    assert.deepEqual(
        commands.map((c) => c.name),
        [
            'house.note',
            'house.flag',
            'house.outline',
            'house.signoff',
            'house.rule-mark',
            'house.stamp',
            'house.passage',
            'house.tally',
        ],
    );
    // So does the caret in the document, of the text as the host has it.
    const position = { line: 0, character: String(report).indexOf('\\house.note') + 1 };
    const { answered } = await post('language', {
        method: 'textDocument/completion',
        params: { position },
    });
    assert.deepEqual(
        JSON.parse(answered)
            .items.map((item) => item.label)
            .filter((label) => label.startsWith('house.note')),
        ['house.note'],
    );
    await assert.rejects(post('language', { params: { position } }), /Invalid language request/);
    // Untrusted, it composes too, each Lua call a stand-in: current until Trust is acknowledged,
    // which keeps the revision; then outdated until the trusted publication is composed.
    current = await post('render', { sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.authorized, false);
    current = await post('command', { kind: 'trust', sequence: nextSequence() });
    assert.equal(current.authorized, true);
    assert.equal(current.revision, revision);
    assert.equal(current.preview, 'outdated', 'the stand-in publication is not current');
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    assert.equal(current.preview, 'current');

    // The session's graph reports library styles as read-only qualified names.
    const graph = await post('publishing-state');
    const body = graph.publishing.styles.find((s) => s.id === 'house.body');
    assert.deepEqual(body.external.sort(), ['font-size', 'leading', 'space-after']);
    assert.deepEqual(body.written, {});
    assert.equal(body.declaration, undefined);
    // The library's outline arrives qualified, a name Layers and clip: offer (the report draws it
    // in a decoration, an artwork's graphic, which has no row of its own).
    assert(graph.publishing.shapes.some((s) => s.id === 'house.seal'));

    // Exact bytes come back unchanged; an edit recomposes with no document revision and no
    // entry in the document's journal, and a new generation refreshes completion.
    const read = await post('library-read', { path: 'styles/house.litryn' });
    assert.equal(read.resource.bytes, base64(library));
    const first = (await post('layout-facts', { publication: current.publication })).facts;
    const generation = current.libraryGeneration;
    const highWater = current.highWater;
    const edited = Buffer.from(library.toString().replace('font-size: 11pt', 'font-size: 13pt'));
    current = await post('library-supply', { path: 'styles/house.litryn', bytes: base64(edited) });
    assert.equal(current.revision, revision);
    assert.equal(current.highWater, highWater, 'no document journal entry');
    assert(current.libraryGeneration > generation);
    assert.equal(current.preview, 'outdated');
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    const second = (await post('layout-facts', { publication: current.publication })).facts;
    assert.notEqual(second, first, 'the dependent follows the library');

    // A refused edit stays visible: Dependencies locates it in the library's own bytes.
    current = await post('library-supply', {
        path: 'styles/house.litryn',
        bytes: base64('\n\nProse in a library.\n'),
    });
    state = await dependencies();
    assert.equal(state.uses[0].status, 'refused');
    assert.equal(state.uses[0].problem.line, 3);
    assert.match(state.uses[0].problem.message, /admits only/);
    current = await post('library-supply', { path: 'styles/house.litryn', bytes: base64(edited) });
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);

    // Project capture carries the exact edited bytes under the \use path; Open preserves them
    // and asks for trust again.
    current = await post('command', { kind: 'export', sequence: nextSequence() });
    const captured = await post('project-snapshot', { snapshot: current.snapshot });
    const project = await decodeProject(Buffer.from(captured.project, 'base64'));
    assert.equal(project.libraries.length, 1);
    assert.equal(project.libraries[0].path, 'styles/house.litryn');
    assert.equal(project.libraries[0].sha256, sha(edited));
    assert.deepEqual(Buffer.from(project.libraries[0].bytes), edited);
    current = await post('open', {
        sequence: nextSequence(),
        bytes: base64(project.entries.get('source.litryn')),
        name: 'reopened.litryn',
        profile: base64(project.entries.get('profile.json')),
        libraries: project.libraries.map(({ path: p, bytes }) => ({
            path: p,
            bytes: base64(bytes),
        })),
    });
    assert.equal(current.authorized, false, 'a project imports no trust');
    state = await dependencies();
    assert.equal(state.uses[0].sha256, sha(edited));
    assert.equal(state.uses[0].status, 'ready');
    current = await post('command', { kind: 'trust', sequence: nextSequence() });
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    assert.equal(
        (await post('layout-facts', { publication: current.publication })).facts,
        second,
        'reopen composes the same output',
    );

    // A CMYK profile (LANGUAGE §5): supplied as a project file, named in \document through the
    // identity planner, listed as used, embedded as the PDF's output intent; a project carries it
    // and reopens to the same output.
    const profile = Buffer.alloc(160);
    profile.writeUInt32BE(160, 0);
    profile.write('CMYK', 16);
    profile.write('acsp', 36);
    for (let i = 128; i < 160; ++i) profile[i] = i;
    current = await post('library-supply', {
        path: 'profiles/press.icc',
        bytes: base64(profile),
    });
    current = await post('command', {
        kind: 'document-identity',
        field: 'cmyk-profile',
        value: 'profiles/press.icc',
        sequence: nextSequence(),
    });
    assert.equal(current.status, 0);
    const named = Buffer.from(current.source, 'base64').toString('utf8');
    assert(/cmyk-profile: ?"profiles\/press\.icc"/.test(named), named);
    state = await dependencies();
    assert(state.assets.some((a) => a.path === 'profiles/press.icc' && a.used));
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    const printed = Buffer.from(
        (await post('proof-export', { publication: current.artifact.publication, format: 'pdf' }))
            .proof,
        'base64',
    );
    assert(pdfText(printed).includes('/OutputIntents [<< /Type /OutputIntent /S /GTS_PDFX'));
    // The profile is a stream the writer compresses: its bytes are there once inflated.
    assert(Buffer.from(pdfText(printed), 'latin1').includes(profile));
    // PDF/X-4 refuses this profile, which is no output profile (class prtr), at
    // the option naming it, and the missing title at the \document: codes over the wire.
    const pdfx = await post('proof-export', {
        publication: current.artifact.publication,
        format: 'pdfx',
        time: 1764547200,
    });
    assert.equal(pdfx.status, 0);
    assert.equal(pdfx.proof, null);
    assert.deepEqual(
        pdfx.proofRefusal.map((reason) => reason.code),
        [3226, 3227],
    );
    const option = pdfx.proofRefusal[0];
    assert(named.slice(option.from, option.to).includes('profiles/press.icc'), named);
    const untitled = pdfx.proofRefusal[1];
    assert(named.slice(untitled.from, untitled.to).startsWith('\\document('), named);
    assert(named.slice(untitled.from, untitled.to).includes('profiles/press.icc'), named);
    const profiled = (await post('layout-facts', { publication: current.publication })).facts;
    current = await post('command', { kind: 'export', sequence: nextSequence() });
    const carried = await decodeProject(
        Buffer.from(
            (await post('project-snapshot', { snapshot: current.snapshot })).project,
            'base64',
        ),
    );
    const asset = carried.assets.find((a) => a.path === 'profiles/press.icc');
    assert(asset && Buffer.from(asset.bytes).equals(profile));
    current = await post('open', {
        sequence: nextSequence(),
        bytes: base64(carried.entries.get('source.litryn')),
        name: 'profiled.litryn',
        profile: base64(carried.entries.get('profile.json')),
        libraries: carried.libraries.map(({ path: p, bytes }) => ({
            path: p,
            bytes: base64(bytes),
        })),
        assets: carried.assets.map(({ path: p, bytes }) => ({ path: p, bytes: base64(bytes) })),
    });
    current = await post('command', { kind: 'trust', sequence: nextSequence() });
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    assert.equal(
        (await post('layout-facts', { publication: current.publication })).facts,
        profiled,
        'a reopened project embeds the same profile',
    );
    // An output profile of ICC 4.3, newer than the 4.2 PDF/X-4 is read as citing (the
    // maintainer's decision): the file is written, its one warning (4020) ahead of it, at the
    // option naming the profile with the version said; the export is not refused.
    const newer = await fs.readFile('examples/resources/litryn-cmyk.icc');
    newer[8] = 4;
    newer[9] = 0x30;
    current = await post('library-supply', { path: 'profiles/press-43.icc', bytes: base64(newer) });
    for (const [field, value] of [
        ['cmyk-profile', 'profiles/press-43.icc'],
        ['title', 'Newer'],
    ]) {
        current = await post('command', {
            kind: 'document-identity',
            field,
            value,
            sequence: nextSequence(),
        });
        assert.equal(current.status, 0);
    }
    const newerSource = Buffer.from(current.source, 'base64').toString('utf8');
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    const warned = await post('proof-export', {
        publication: current.artifact.publication,
        format: 'pdfx',
        time: 1764547200,
    });
    assert.equal(warned.status, 0);
    assert.equal(warned.proofRefusal, null);
    const written = Buffer.from(warned.proof, 'base64');
    assert.equal(written.subarray(0, 8).toString(), '%PDF-1.6');
    assert(
        Buffer.from(pdfText(written), 'latin1').includes(newer),
        'the 4.3 profile is the output intent',
    );
    assert.equal(warned.pdfxWarnings.length, 1);
    const [warning] = warned.pdfxWarnings;
    assert.equal(warning.code, 4020);
    assert.equal(warning.version, '4.3');
    assert(newerSource.slice(warning.from, warning.to).includes('profiles/press-43.icc'));
    // Version 5 is refused as before (3226), at the same option.
    newer[8] = 5;
    newer[9] = 0;
    current = await post('library-supply', { path: 'profiles/press-43.icc', bytes: base64(newer) });
    current = await post('render', { sections: true });
    const refused = await post('proof-export', {
        publication: current.artifact.publication,
        format: 'pdfx',
        time: 1764547200,
    });
    assert.equal(refused.proof, null);
    assert.deepEqual(
        refused.proofRefusal.map((reason) => reason.code),
        [3226],
    );
    assert.equal(refused.pdfxWarnings, null);

    // An included file opened within its book (operation 91 inside the Open): it composes the
    // whole book, its main file listed as the book's; a book naming no file of the Open refuses.
    const chapter = await fs.readFile('examples/book/chapters/one.litryn');
    const within = {
        bytes: base64(chapter),
        name: 'one.litryn',
        libraries: [
            {
                path: 'chapters/two.litryn',
                bytes: base64(await fs.readFile('examples/book/chapters/two.litryn')),
            },
            { path: 'book.litryn', bytes: base64(await fs.readFile('examples/book/book.litryn')) },
        ],
        bookPath: 'chapters/one.litryn',
    };
    await assert.rejects(
        post('open', { ...within, sequence: nextSequence(), book: 'elsewhere.litryn' }),
        /Invalid book/,
    );
    const opening = { ...within, sequence: nextSequence(), book: 'book.litryn' },
        from = { document: current.document, revision: current.revision };
    assert.equal(current.book, null, 'a document of no book names none');
    // A snapshot taken while the book joins (as the app's state reads run beside an Open) names
    // the new document and its book together, never the one without the other.
    let joining = null;
    worker.request = (op, ...rest) => {
        if (op === OP.book_context) joining = host.snapshot();
        return EditorWorker.prototype.request.call(worker, op, ...rest);
    };
    try {
        current = await post('open', opening);
    } finally {
        delete worker.request;
    }
    assert.equal(current.status, 0);
    assert.deepEqual([joining?.document, joining?.book], [current.document, current.book]);
    // The snapshot names its book, as recovery keeps it (a restored file opens within it again).
    assert.deepEqual(current.book, { main: 'book.litryn', path: 'chapters/one.litryn' });
    // The same Open again is a replay that joins the same book; another book under its
    // identity is refused.
    const replayed = await host.post('open', { writer, page, ...opening, ...from });
    assert.equal(replayed.document, current.document);
    await assert.rejects(
        host.post('open', {
            writer,
            page,
            ...opening,
            ...from,
            bookPath: 'chapters/two.litryn',
        }),
        /Lifecycle identity reused/,
    );
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    state = await dependencies();
    assert.deepEqual(
        state.includes.map((f) => [f.path, f.book ?? false]),
        [
            ['book.litryn', true],
            ['chapters/two.litryn', false],
        ],
    );
    assert.deepEqual(current.book, { main: 'book.litryn', path: 'chapters/one.litryn' });
    // Opened by itself, the same file is no book's.
    current = await post('open', { ...within, sequence: nextSequence() });
    assert.equal(current.status, 0);
    assert.equal(current.book, null);

    // A licence to embed a restricted font is the person's, by its file's SHA-256 (LANGUAGE
    // "Fonts", operation 108): PDF export refuses the face (3360) until the host says it is
    // licensed, keeps it for every document opened after, and refuses again once withdrawn.
    const restricted = await fs.readFile('dependencies/fonts/tinos/Tinos-Regular.ttf');
    for (let i = 0, tables = restricted.readUInt16BE(4); i < tables; ++i)
        if (restricted.toString('latin1', 12 + 16 * i, 16 + 16 * i) === 'OS/2')
            restricted.writeUInt16BE(2, restricted.readUInt32BE(12 + 16 * i + 8) + 8);
    const licensedSource = Buffer.from(
        '\\font("Licensed", file: "fonts/Licensed.ttf")\n' +
            '\\style(body, font-family: "Licensed")\n\\document(style: body)\n' +
            '\\paginate(text){\nLicensed text.\n}\n',
    );
    const openRestricted = async () => {
        current = await post('open', {
            sequence: nextSequence(),
            bytes: base64(licensedSource),
            name: 'licensed.litryn',
            assets: [{ path: 'fonts/Licensed.ttf', bytes: base64(restricted) }],
        });
        assert.equal(current.status, 0);
        current = await post('render', { sections: true });
        return post('proof-export', { publication: current.artifact.publication, format: 'pdf' });
    };
    let exported = await openRestricted();
    assert.equal(exported.proof, null);
    assert.deepEqual(
        exported.proofRefusal.map((reason) => reason.code),
        [3360],
    );
    current = await post('embedding-licensed', { digests: [sha(restricted)] });
    current = await post('render', { sections: true });
    exported = await post('proof-export', {
        publication: current.artifact.publication,
        format: 'pdf',
    });
    assert.equal(exported.proofRefusal, null);
    assert.equal(Buffer.from(exported.proof, 'base64').subarray(0, 5).toString(), '%PDF-');
    exported = await openRestricted();
    assert.equal(exported.proofRefusal, null, 'a document opened after keeps the licence');
    current = await post('embedding-licensed', { digests: [] });
    current = await post('render', { sections: true });
    exported = await post('proof-export', {
        publication: current.artifact.publication,
        format: 'pdf',
    });
    assert.deepEqual(
        exported.proofRefusal.map((reason) => reason.code),
        [3360],
    );
    await assert.rejects(
        post('embedding-licensed', { digests: ['ABC'] }),
        /Invalid embedding licences/,
    );
    await host.close?.();
} finally {
    await worker.close?.();
}
