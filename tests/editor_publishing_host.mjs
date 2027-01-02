// Exercise the real shared host and native worker; no mirrored admission model.
import assert from 'node:assert/strict';
import path from 'node:path';
import fs from 'node:fs/promises';
import zlib from 'node:zlib';
import { decodeProject } from '../apps/editor/host/project.mjs';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { VERSION } from '../apps/editor/host/protocol_constants.mjs';
import { portableAssets } from './portable_assets.mjs';
const worker = new EditorWorker(path.resolve(process.argv[2]), [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
]);
const source = String.raw`\style(basic,align:justify)
\document(style:basic)
\page(p,width:8in,height:10in){
  \frame(f,x:1in,y:1in,width:3in,height:2in)
  \frame(g,x:1in,y:3in,width:3in,height:2in)
}
\story(a,through:f){Alpha}
\story(b,through:[g]){\block(composer:line){Beta}}
`;
let mismatchClosed = 0;
await assert.rejects(
    createEditorHost({
        worker: {
            close() {
                mismatchClosed++;
            },
        },
        manifest: { workerProtocol: 8 },
    }),
    /protocol manifest mismatch/,
);
assert.equal(mismatchClosed, 1);
try {
    const portable = await portableAssets();
    const nativeBuild = JSON.parse(
        await fs.readFile(process.argv[2] + '.build.json', 'utf8'),
    ).configuration;
    const manifest = {
        ...portable.manifest,
        workerProtocol: VERSION,
        nativeBuild,
    };
    const starter = await fs.readFile('examples/authoring-blank.litryn');
    const host = await createEditorHost({
        worker,
        starter,
        manifest,
        fontIdentities: portable.fontIdentities,
        projectAssets: portable.projectAssets,
    });
    const writer = 'publishing-writer-aaaaaaaaa',
        page = 'publishing-page-aaaaaaaaa';
    let current = await host.post('lease', { writer, page });
    // Fresh launch: the supplied starter is trusted and current; there is one composition.
    assert(current.trusted);
    assert.equal(current.compositionView, 'Publication');
    assert.equal(current.source, starter.toString('base64'));
    const post = async (route, extra = {}) =>
        host.post(route, {
            writer,
            page,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    const command = async (kind, extra = {}) =>
        (current = await post('command', {
            kind,
            sequence: String(BigInt(current.highWater) + 1n),
            ...extra,
        }));
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: Buffer.from(source).toString('base64'),
        name: 'Publication.litryn',
    });
    assert(!current.trusted);
    assert.equal(current.selectedStory, null);
    // Untrusted Open reads the graph natively without execution.
    const query = await post('publishing-state');
    assert.equal(query.status, 0);
    assert.equal(query.publishing.stories.length, 2);
    // A query's answer names the document and revision it describes and holds its own fields
    // alone (EDITOR_APP "Replies"); the session's state is the lease's and the commands'.
    assert.deepEqual(Object.keys(query).sort(), [
        'document',
        'publishing',
        'read',
        'revision',
        'same',
        'status',
    ]);
    assert.deepEqual(query.same, []);
    assert.equal(query.document, current.document);
    assert.equal(query.revision, current.revision);
    assert.notEqual((await post('publishing-state', { revision: '99' })).status, 0);
    await command('trust');
    current = await post('render', { story: null, sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.selectedStory, null);
    // The page reads the host's own snapshot as it is sent: its protocol, its project fields and
    // every other check the page keeps of what the host may send.
    const { parseSnapshot } = await import('../apps/editor/src/protocol.ts');
    assert.equal(parseSnapshot(JSON.parse(JSON.stringify(current))).revision, current.revision);
    assert.equal(current.compositionView, 'Publication');
    const facts = await post('layout-facts', { publication: current.artifact.publication });
    assert.equal(facts.status, 0);
    assert.equal(facts.factsPublication, current.artifact.publication);
    assert.equal(
        Buffer.from(facts.facts, 'base64').subarray(0, 8).toString('hex'),
        '4c5446314c450000',
    );
    assert.deepEqual(Object.keys(facts).sort(), [
        'document',
        'facts',
        'factsPublication',
        'revision',
        'status',
    ]);
    assert.equal(facts.revision, current.revision);
    const beforeProof = host.snapshot();
    const preflight = await post('preflight', { publication: current.artifact.publication });
    assert.equal(preflight.status, 0);
    assert.deepEqual(preflight.preflight, { pages: 1, blocked: 0, flags: [0, 0] });
    for (const format of ['pdf', 'svg']) {
        const proof = await post('proof-export', {
            publication: current.artifact.publication,
            format,
            ...(format === 'svg' ? { proofPage: 0 } : {}),
        });
        assert.equal(proof.status, 0);
        assert.equal(proof.proofPublication, current.artifact.publication);
        assert.equal(
            Buffer.from(proof.proof, 'base64').subarray(0, 8).toString(),
            format === 'pdf' ? '%PDF-1.7' : '<svg xml',
        );
        assert.equal(proof.revision, beforeProof.revision);
        assert.equal(proof.source, undefined);
        for (const key of ['source', 'highWater', 'steps'])
            assert.equal(host.snapshot()[key], beforeProof[key]);
    }
    // Asked to write a document with problems, one with none is written byte for
    // byte as always (LANGUAGE "Problems and their stand-ins").
    const finalProof = await post('proof-export', {
        publication: current.artifact.publication,
        format: 'pdf',
    });
    const anywayProof = await post('proof-export', {
        publication: current.artifact.publication,
        format: 'pdf',
        problems: true,
    });
    assert.equal(anywayProof.status, 0);
    assert.equal(anywayProof.proof, finalProof.proof);
    // PDF/X-4: no CMYK profile and no title, both at the \document that would
    // write them.
    const pdfx = await post('proof-export', {
        publication: current.artifact.publication,
        format: 'pdfx',
        time: 1764547200,
    });
    assert.equal(pdfx.status, 0);
    assert.equal(pdfx.proof, null);
    const documentAt = source.indexOf('\\document('),
        documentEnd = source.indexOf(')', documentAt) + 1;
    assert.deepEqual(pdfx.proofRefusal, [
        { code: 3225, from: documentAt, to: documentEnd },
        { code: 3227, from: documentAt, to: documentEnd },
    ]);
    assert.equal(pdfx.revision, beforeProof.revision);
    assert.equal(host.snapshot().source, beforeProof.source);
    // Reflowable output (OUTPUT "HTML and EPUB"): an EPUB or the HTML's ZIP archive, how many
    // pictures it holds as text only beside it; the session as it was.
    for (const format of ['epub', 'html']) {
        const reflowed = await post('proof-export', {
            publication: current.artifact.publication,
            format,
            time: 1764547200,
            title: 'Host proof',
        });
        assert.equal(reflowed.status, 0);
        assert.equal(reflowed.picturesAsText, 0);
        const archive = Buffer.from(reflowed.proof, 'base64');
        assert.equal(archive.subarray(0, 4).toString('latin1'), 'PK\x03\x04');
        assert.equal(
            archive.subarray(30, format === 'epub' ? 58 : 40).toString(),
            format === 'epub' ? 'mimetypeapplication/epub+zip' : 'index.html',
        );
        assert(archive.includes('Alpha') && archive.includes('Beta'));
        assert.equal(reflowed.revision, beforeProof.revision);
        assert.equal(host.snapshot().source, beforeProof.source);
    }
    for (const extra of [
        { format: 'epub', title: 'x' },
        { format: 'epub', time: 0 },
        { format: 'epub', time: 0, title: '' },
        { format: 'html', time: 0, title: 'x'.repeat(256) },
        { format: 'html', time: 0, title: 'a\0b' },
        { format: 'pdf', title: 'x' },
        { format: 'pdfx' },
        { format: 'pdfx', time: -1 },
        { format: 'pdfx', time: 253402300800 },
        { format: 'pdf', time: 0 },
        { format: 'pdf', problems: false },
        { format: 'pdf', problems: 1 },
        { format: 'png' },
        { format: 'pdf', proofPage: 0 },
        { format: 'svg', proofPage: -1 },
        { format: 'svg', proofPage: 0.5 },
    ]) {
        await assert.rejects(
            post('proof-export', { publication: current.artifact.publication, ...extra }),
            /proof format/,
        );
    }
    assert.deepEqual(host.snapshot(), beforeProof);
    const staleProof = await post('proof-export', {
        publication: current.artifact.publication,
        revision: '99',
        format: 'pdf',
    });
    assert.notEqual(staleProof.status, 0);
    assert.equal(staleProof.proof, null);
    assert.notEqual((await post('layout-facts', { publication: '0' })).status, 0);
    assert.notEqual(
        (await post('layout-facts', { publication: current.artifact.publication, revision: '99' }))
            .status,
        0,
    );
    current = await post('render', { story: 'a', sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.selectedStory, 'a');
    assert.equal(current.compositionView, 'Story — a');
    assert(current.artifact.sections);
    const first = current.artifact;
    current = await post('render', { story: 'b', sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.selectedStory, 'b');
    assert.notEqual(current.artifact.publication, first.publication);
    assert.equal(current.revision, '1');
    assert.equal(current.steps, 0);
    for (const story of ['', 'a\0other', '../a', 42])
        await assert.rejects(post('render', { story }), /Invalid story/);
    // A story id of any length reaches the worker: one of 300 characters names no story here.
    const longStory = await post('render', { story: 'x'.repeat(300) });
    assert.equal(longStory.selectedStory, 'x'.repeat(300));
    assert.notEqual(longStory.preview, 'current');
    current = await post('render', { story: 'b' });
    assert.equal(host.snapshot().selectedStory, 'b');
    // Source mutation keeps selected story intent; the next render composes the
    // same authored policy, with a fresh publication and one journal transaction.
    const at = source.indexOf('Beta');
    const held = await post('publishing-state');
    await command('source', { changes: [{ from: at, to: at, text: 'X' }] });
    {
        // Of a graph the page read last it is sent what the edit changed, and told what stands.
        const { wholeGraph } = await import('../apps/editor/src/core/graph_tables.ts');
        const next = await post('publishing-state', { held: held.read });
        for (const table of ['pages', 'frames', 'stories', 'layers']) {
            assert(next.same.includes(table), table);
            assert(!(table in next.publishing), table);
        }
        const whole = await post('publishing-state');
        assert.deepEqual(whole.same, []);
        const joined = wholeGraph(next, held.publishing);
        assert.deepEqual(joined, whole.publishing);
        assert.equal(joined.pages, held.publishing.pages);
        // One that holds an older read is sent all of it.
        const older = await post('publishing-state', { held: held.read });
        assert.deepEqual([older.same, older.publishing], [[], whole.publishing]);
    }
    assert.equal(current.preview, 'outdated');
    assert.equal(current.selectedStory, 'b');
    assert.equal(current.steps, 1);
    current = await post('render', { sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.selectedStory, 'b');
    await command('undo');
    // Typed keys of one run share an Undo step through the wire (EDITOR_APP "Typing and Undo");
    // only a source edit or inserted text is typed.
    await command('source', { changes: [{ from: at, to: at, text: 'X' }], typing: 5 });
    await command('source', { changes: [{ from: at + 1, to: at + 1, text: 'Y' }], typing: 5 });
    assert.equal(current.steps, 1);
    await assert.rejects(command('undo', { typing: 5 }), /Invalid typing run/);
    await assert.rejects(command('source', { changes: [], typing: 0 }), /Invalid typing run/);
    // The formats of text typed at a caret go with inserted text alone, each of a known kind.
    const target = Array(10).fill('1');
    const strong = { wrapper: 0, on: true };
    for (const extra of [
        { action: 1, text: '', formats: [strong] },
        { action: 2, text: '', formats: [strong] },
        { action: 0, text: '', formats: [strong] },
    ])
        await assert.rejects(
            command('visual', { target, text: 'x', ...extra }),
            /Invalid visual intention/,
        );
    for (const formats of [
        1,
        [],
        Array(256).fill(strong),
        [{}],
        [{ wrapper: 6, on: true }],
        [{ wrapper: 0 }],
        [{ ...strong, style: 'big' }],
        [{ style: 'big', on: true }],
        [{ kept: '1', on: true }],
        [{ kept: '1', wrapper: 0, on: true }],
    ])
        await assert.rejects(
            command('visual', { target, text: 'x', action: 0, formats }),
            /Invalid typing format/,
        );
    // A paste's source is text, and only a paste has one.
    for (const extra of [
        { action: 0, source: '' },
        { action: 0, source: 7 },
        { action: 0, source: '\ud800' },
        { action: 2, source: 'x' },
        { action: 0, following: null },
        { action: 0, following: { count: 0, inputs: [] } },
        { action: 0, following: { count: 1 } },
        { action: 0, following: { count: 1, inputs: [] } },
        { action: 0, following: { count: 1, inputs: [{ text: '' }] } },
        { action: 0, following: { count: 1, inputs: [{ text: '\ud800' }] } },
        { action: 0, following: { count: 1, inputs: [{ text: 'a', source: 'b' }] } },
        { action: 0, source: 'one', following: { count: 1, inputs: [{ text: 'b' }] } },
        { action: 0, source: 'one', following: { count: 1, inputs: [{ text: 'b', source: '' }] } },
        { action: 0, following: { count: 256, inputs: Array(256).fill({ text: 'b' }) } },
        { action: 0, following: { count: 1, inputs: [{ text: 'b' }] }, typing: 1 },
        { action: 0, following: { count: 1, inputs: [{ text: 'b' }] }, formats: [strong] },
        {
            action: 0,
            following: { count: 1, inputs: [{ text: 'b' }] },
            target: target.with(8, '2'),
        },
        { action: 1, text: '', following: { count: 1, inputs: [{ text: 'b' }] } },
        { action: 1, text: '', following: { count: 256 } },
        { action: 1, text: '', following: { count: 1.5 } },
        { action: 2, text: '', following: { count: 1 } },
        { action: 3, text: '', following: { count: 1 }, typing: 1 },
    ])
        await assert.rejects(
            command('visual', { target, text: 'x', ...extra }),
            /Invalid visual intention/,
        );
    // A large proposal reaches the worker. A stale target still has no authority to paste it.
    const beforePaste = current.source;
    await command('visual', { target, text: 'x', action: 0, source: 'x'.repeat(65538) });
    assert.notEqual(current.status, 0);
    assert.equal(current.source, beforePaste);
    await command('undo');
    current = await post('render', { sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    // A problem in text stands in and the publication is current, but export refuses it: PDF,
    // SVG and PDF/X-4 answer no file and no PDF/X-4 reasons, until asked to write it anyway, as it
    // composes (LANGUAGE "Problems and their stand-ins").
    {
        await command('source', { changes: [{ from: at, to: at, text: '\\nosuch ' }] });
        current = await post('render', { story: null, sections: true });
        assert.equal(current.preview, 'current');
        assert(current.problems.some((problem) => problem.code === 2005 && problem.from === at));
        const publication = current.artifact.publication;
        for (const extra of [
            { format: 'pdf' },
            { format: 'svg', proofPage: 0 },
            { format: 'pdfx', time: 1764547200 },
        ]) {
            const refused = await post('proof-export', { publication, ...extra });
            assert.notEqual(refused.status, 0, extra.format);
            assert.equal(refused.proof, null);
            assert.equal(refused.proofRefusal, null);
            const written = await post('proof-export', { publication, ...extra, problems: true });
            assert.equal(written.status, 0, extra.format);
            assert.equal(written.proofPublication, publication);
            assert.equal(written.revision, current.revision);
            assert.equal(host.snapshot().source, current.source);
            if (extra.format === 'pdfx') {
                // PDF/X-4 still answers its own checks.
                assert.deepEqual(
                    written.proofRefusal.map((reason) => reason.code),
                    [3225, 3227],
                );
            } else {
                const bytes = Buffer.from(written.proof, 'base64');
                assert.equal(
                    bytes.subarray(0, 8).toString(),
                    extra.format === 'pdf' ? '%PDF-1.7' : '<svg xml',
                );
                if (extra.format === 'pdf') assert.notEqual(written.proof, finalProof.proof);
            }
        }
        await command('undo');
        current = await post('render', { story: 'b', sections: true });
        assert.equal(current.preview, 'current');
        assert.equal(current.selectedStory, 'b');
        assert.equal(current.source, Buffer.from(source).toString('base64'));
    }
    // Reconnection gets fresh story authority instead of accidentally preparing with none.
    const previous = current.artifact.publication;
    await host.post('release', { writer, page });
    current = await host.post('lease', { writer, page });
    assert.equal(current.selectedStory, 'b');
    assert.equal(current.preview, 'current');
    assert.notEqual(current.artifact.publication, previous);
    current = await post('render', { story: 'unknown', sections: true });
    assert.equal(current.preview, 'outdated');
    assert.notEqual(current.renderStatus, 0);
    assert.equal(current.selectedStory, 'unknown');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    current = await post('render', { story: 'a', sections: true });
    assert.equal(current.preview, 'current');
    current = await post('new', { sequence: String(BigInt(current.highWater) + 1n) });
    assert.equal(current.steps, 0);
    assert.equal(current.source, starter.toString('base64'));
    assert(current.trusted);
    current = await post('render', { story: null, sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.compositionView, 'Publication');
    // A temporarily dangling frame reference stands in, left out of its list; source and
    // history remain.
    const listAt = Buffer.from(current.source, 'base64').toString().indexOf('through: frame');
    await command('source', {
        changes: [{ from: listAt + 9, to: listAt + 14, text: 'missing' }],
    });
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0);
    const dangling = await post('publishing-state');
    assert.equal(dangling.publishing.outcome, 0);
    await command('undo');
    current = await post('render', { story: null, sections: true });
    assert.equal(current.renderStatus, 0);
    assert.equal(current.source, starter.toString('base64'));
    // New with no starter copies the blank starter.
    // Exact object intentions use the same native source owner and journal. They
    // remain available before trust, and never send browser-computed source offsets.
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: Buffer.from(source).toString('base64'),
        name: 'Frames.litryn',
    });
    const inch = (n) => ({ numerator: String(n), denominator: '1' });
    const values = {
        x: inch(1),
        y: inch(5),
        width: inch(3),
        height: inch(2),
        'inset-top': inch(0),
        'inset-right': inch(0),
        'inset-bottom': inch(0),
        'inset-left': inch(0),
        gutter: inch(0),
    };
    const fixed = current.source;
    // Typed in inches, so written in them.
    await command('frame-geometry', {
        frame: 'f',
        values: { x: inch(2), width: inch(4) },
        unit: 'in',
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(!current.trusted);
    assert.equal(current.steps, 1);
    assert.equal(
        current.projection,
        source.replace('x:1in', 'x:2in').replace('width:3in', 'width:4in'),
    );
    await command('undo');
    assert.equal(current.source, fixed);
    // A frame moves off its page's top left as any object does: its x and y carry their sign,
    // read back from the graph, and Undo restores them.
    await command('frame-geometry', {
        frame: 'f',
        values: {
            x: { numerator: '1', denominator: '4', negative: true },
            y: { numerator: '3', denominator: '2', negative: true },
        },
        unit: 'in',
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.equal(current.projection, source.replace('f,x:1in,y:1in', 'f,x:-0.25in,y:-1.5in'));
    const moved = (await post('publishing-state')).publishing.frames.find((f) => f.id === 'f');
    assert.deepEqual(moved.lengths.slice(0, 2), [
        { numerator: '1', denominator: '4', negative: true },
        { numerator: '3', denominator: '2', negative: true },
    ]);
    await command('undo');
    assert.equal(current.source, fixed);
    for (const args of [
        { frame: 'f', values: {} },
        { frame: 'f', values: { width: { numerator: '1', denominator: '1', negative: true } } },
        { frame: 'f', values: { rotation: inch(1) } },
        { frame: 'f', values: { x: { numerator: '2', denominator: '2' } } },
        { frame: 'f', values: { x: { numerator: '1', denominator: '0' } } },
        { frame: 'f', values: { x: { numerator: '18446744073709551616', denominator: '1' } } },
        { frame: 'f', values: { x: { numerator: 1, denominator: '1' } } },
        { frame: 'f\0x', values: { x: inch(1) } },
    ]) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'frame-geometry',
                sequence: String(BigInt(current.highWater) + 1n),
                ...args,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    // A name, if supplied, must be valid. A new story and its frame are one Undo.
    const fresh = { pageId: 'p', story: '', after: '', values, columns: 1 };
    for (const frame of ['', null, 'h\0x']) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'frame-create',
                sequence: String(BigInt(current.highWater) + 1n),
                ...fresh,
                frame,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    for (const names of [{}, { frame: 'lead' }]) {
        await command('frame-create', { ...fresh, ...names });
        assert.equal(current.status, 0);
        assert(current.committed);
        assert(
            current.projection.includes(
                '\\story(story1, through: ' + (names.frame ?? 'frame1') + '){}',
            ),
            current.projection,
        );
        await command('undo');
        assert.equal(current.source, fixed);
    }
    // Any count of columns, past a byte's, with the lengths' unit beside it in the word.
    const beforeMany = current.source;
    await command('frame-create', {
        frame: 'h',
        pageId: 'p',
        story: 'a',
        after: 'f',
        values,
        columns: 300,
        unit: 'mm',
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.match(current.projection, /columns: 300/);
    assert.match(current.projection, /width: 76\.2mm/);
    // The graph reads back any count of columns.
    const many = (await post('publishing-state')).publishing;
    assert.equal(many.frames.find((frame) => frame.columns === 300)?.columns, 300);
    // Frame properties take any count of columns too.
    await command('frame-properties', { frame: 'h', columns: 400, columnBalance: true });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.match(current.projection, /columns: 400/);
    await command('undo');
    await command('undo');
    assert.equal(current.source, beforeMany);
    await command('frame-create', {
        frame: 'h',
        pageId: 'p',
        story: 'a',
        after: 'f',
        values,
        columns: 1,
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.equal(current.steps, 1);
    assert(!current.trusted);
    let graph = (await post('publishing-state')).publishing;
    assert.equal(graph.frames.length, 3);
    assert.equal(graph.frames[0].next, 2);
    await command('frame-thread', { story: 'a', order: ['h', 'f'] });
    assert.equal(current.status, 0);
    assert.equal(current.steps, 2);
    graph = (await post('publishing-state')).publishing;
    assert.equal(graph.stories[0].firstFrame, 2);
    const threaded = current.source;
    // Deleting the created frame removes its declaration and its entry in the story's list.
    const deleted = Buffer.from(source).toString('base64');
    await command('page-tree', { action: 'delete', ids: ['h'] });
    assert.equal(current.status, 0);
    assert.equal(current.source, deleted);
    assert.equal(current.steps, 3);
    await command('undo');
    assert.equal(current.source, threaded);
    await command('redo');
    assert.equal(current.source, deleted);
    // Object style is one page-tree field. Preserve a non-ASCII prefix, stray
    // punctuation in comments, the subject and all the spacing around the name.
    {
        const long = 'a'.repeat(1200);
        const leaf = [
            '\ufeff-- æøå, style: thin)',
            '\\style(thin, fill: red)',
            '\\style(' + long + ', fill: blue)',
            '\\style(prose, font-size: 15pt)',
            '\\page(p, width: 8in, height: 10in){',
            '  \\frame(note, x: 1in, -- style: prose, )',
            '    y: 1in, width: 2in, height: 2in, style : thin  ){Text}',
            '  \\rectangle(x: 4in, y: 1in, width: 1in, height: 1in)',
            '}',
            '',
        ].join('\r\n');
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: Buffer.from(leaf).toString('base64'),
            name: 'Leaf.litryn',
        });
        const own = async (row) => {
            const graph = (await post('publishing-state')).publishing;
            assert.equal(graph.outcome, 0);
            return graph.styles[graph.nodes[row].ownStyle]?.id;
        };
        const apply = (id, value) =>
            command('page-tree', { action: 'set', ids: [id], field: 'style', value });
        const bytes = () => Buffer.from(current.source, 'base64').toString();
        assert.equal(await own(0), 'thin');
        for (const value of ['missing', 'prose', 'my_box', '_box', 'box-']) {
            const before = current.revision;
            assert.notEqual((await apply('note', value)).status, 0);
            assert.equal(current.revision, before);
            assert.equal(bytes(), leaf);
            assert.equal(current.steps, 0);
        }
        await apply('note', long);
        assert.equal(bytes(), leaf.replace('style : thin', 'style : ' + long));
        assert.equal(await own(0), long);
        await command('undo');
        assert.equal(bytes(), leaf);
        await apply('note', null);
        assert.equal(await own(0), undefined);
        assert.equal(bytes(), leaf.replace(', style : thin', ''));
        await command('undo');
        assert.equal(bytes(), leaf);
        await apply('#1', long);
        assert.equal(await own(1), long);
        assert.equal(bytes(), leaf.replace('rectangle(', 'rectangle(style: ' + long + ', '));
        await command('undo');
        assert.equal(bytes(), leaf);
        // A bare group and a bare artwork use take their first option in
        // parentheses. Clearing it restores the exact call, including its body.
        const drawing = [
            '\\style(faint, opacity: 60%)',
            '\\style(around, wrap: bounds)',
            '\\artwork(badge){\\ellipse(width: 1in, height: 1in, fill: blue)}',
            '\\page(p, width: 5in, height: 6in){',
            '  \\group{\\rectangle(width: 1in, height: 1in, fill: red)}',
            '  \\badge',
            '}',
            '',
        ].join('\n');
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: Buffer.from(drawing).toString('base64'),
            name: 'Drawing.litryn',
        });
        const rows = (await post('publishing-state')).publishing.nodes;
        for (const [kind, call, style] of [
            ['group', 'group', 'faint'],
            ['instance', 'badge', 'around'],
        ]) {
            const row = rows.findIndex((node) => node.kind === kind);
            assert(row >= 0);
            const id = '#' + row;
            await apply(id, style);
            const after = drawing.replace('\\' + call, '\\' + call + '(style: ' + style + ')');
            assert.equal(bytes(), after);
            assert.equal(await own(row), style);
            await apply(id, null);
            assert.equal(bytes(), drawing);
            await command('undo');
            assert.equal(bytes(), after);
            await command('undo');
            assert.equal(bytes(), drawing);
        }
    }
    const named = source.replace('\\page(', '\\style(body,font-size:18pt)\n\\page(');
    // A `for:` style with no name is edited by its `#N` id: the graph says what it selects.
    const headings = await fs.readFile('examples/headings.litryn', 'utf8');
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: Buffer.from(headings).toString('base64'),
        name: 'Headings.litryn',
    });
    const headingStyles = (await post('publishing-state')).publishing.styles;
    assert.deepEqual(
        headingStyles.map((style) => [style.id, style.for]),
        [
            ['#0', { command: 'heading', level: null, kind: null }],
            ['#1', { command: 'heading', level: 2, kind: null }],
            ['aside', null],
        ],
    );
    await command('style-property', {
        style: '#1',
        field: 'font-size',
        inherit: false,
        value: { numerator: '1', denominator: '4' },
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.equal(
        current.projection,
        // Worked out, not typed: written in points.
        headings.replace('level: 2), font-size: 16pt)', 'level: 2), font-size: 18pt)'),
    );
    await command('undo');
    assert.equal(current.projection, headings);
    // A new option goes after `for:`, spaced like its neighbour; removing one keeps the rest.
    await command('style-property', {
        style: '#0',
        field: 'font-size',
        inherit: false,
        value: { numerator: '1', denominator: '6' },
    });
    assert.equal(current.status, 0);
    assert.equal(
        current.projection,
        headings.replace(
            '\\style(for: \\heading, italic: true)',
            '\\style(for: \\heading, font-size: 12pt, italic: true)',
        ),
    );
    await command('style-property', { style: '#0', field: 'italic', inherit: true });
    assert.equal(current.status, 0);
    assert.equal(
        current.projection,
        headings.replace(
            '\\style(for: \\heading, italic: true)',
            '\\style(for: \\heading, font-size: 12pt)',
        ),
    );
    await command('undo');
    await command('undo');
    assert.equal(current.projection, headings);
    {
        // Document layers have no ceiling: an artwork drawing on the first and the twentieth
        // reads back as two parts, the second on that layer.
        const names = Array.from({ length: 20 }, (_, k) => `l${k + 1}`);
        const layered =
            `\\document(layers: [${names.join(', ')}], default-layer: l1)\n` +
            '\\artwork(stamp){\\group(layer: l1){\\rectangle(x: 1in, y: 1in, width: 1in, ' +
            'height: 1in)}\n\\group(layer: l20){\\rectangle(x: 2in, y: 1in, width: 1in, ' +
            'height: 1in)}}\n' +
            '\\paginate(t, width: 4in, height: 4in, decorations: [stamp]){Text.}\n';
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: Buffer.from(layered).toString('base64'),
            name: 'Layers.litryn',
        });
        const state = await post('publishing-state');
        assert.equal(state.status, 0);
        assert.equal(state.publishing.documentLayers.length, 20);
        assert(state.publishing.layers.some((layer) => layer.part === 19));
    }
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: Buffer.from(named).toString('base64'),
        name: 'Styles.litryn',
    });
    const beforeStyle = current.source;
    await command('story-style', { story: 'a', style: 'body' });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(!current.trusted);
    assert.equal(current.projection, named.replace('\\story(a,', '\\story(a,text-style:body,'));
    assert.equal((await post('publishing-state')).publishing.stories[0].style, 1); // after the document style
    await command('undo');
    assert.equal(current.source, beforeStyle);
    // A `base:` chain of any length reads back whole, opened and after an edit.
    {
        let chain = '\\style(s0, font-size: 10pt)\n';
        for (let i = 1; i < 40; i++) chain += `\\style(s${i}, base: s${i - 1})\n`;
        chain +=
            '\\page(p, width: 4in, height: 4in){\\frame(f, x: 0in, y: 0in, width: 2in, height: 2in)}\n' +
            '\\story(a, through: [f]){Text.}\n';
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: Buffer.from(chain).toString('base64'),
            name: 'Chain.litryn',
        });
        const depth = (publishing, from) => {
            let n = 0;
            for (let at = from; at !== null; at = publishing.styles[at].base) n++;
            return n;
        };
        let state = (await post('publishing-state')).publishing;
        const leaf = state.styles.findIndex((style) => style.id === 's39');
        assert.equal(depth(state, leaf), 40);
        await command('story-style', { story: 'a', style: 's39' });
        assert.equal(current.status, 0);
        assert(current.committed);
        state = (await post('publishing-state')).publishing;
        assert.equal(depth(state, state.stories[0].style), 40);
    }
    // A paginate without an id (LANGUAGE §3) is `@paginateN`, its text `@@paginateN` and its
    // pages `@@paginateN/k`; every command reaches it by those names and writes no id.
    {
        const idless = '\\style(body, font-size: 10pt)\n\\artwork(folio){}\n\\paginate{Alpha}\n';
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: Buffer.from(idless).toString('base64'),
            name: 'Idless.litryn',
        });
        const state = (await post('publishing-state')).publishing;
        assert.deepEqual(
            [state.flows[0].id, state.stories.map((s) => s.id), state.pages[0].id],
            ['@paginate1', ['@@paginate1'], '@@paginate1/1'],
        );
        const steps = [
            ['flow-set', { flow: '@paginate1', field: 'columns', columns: 2 }, '(columns: 2)'],
            ['page-numbering', { owner: '@paginate1', field: 'start', value: '3' }, '(start: 3)'],
            [
                'owner-decorations',
                { owner: '@paginate1', decorations: ['folio'] },
                '(decorations: folio)',
            ],
            ['story-style', { story: '@@paginate1', style: 'body' }, '(text-style: body)'],
            [
                'margin-text',
                {
                    owner: '@paginate1',
                    field: 'footer',
                    slots: [{ text: 'Page \\page-number' }, null, null, null, null],
                },
                '(footer: {Page \\page-number})',
            ],
        ];
        for (const [kind, body, written] of steps) {
            await command(kind, body);
            assert.equal(current.status, 0, kind);
            const expected =
                written[0] === '('
                    ? idless.replace('\\paginate{', `\\paginate${written}{`)
                    : idless.replace('{Alpha}', written);
            assert.equal(current.projection, expected, kind);
            await command('undo');
            assert.equal(current.projection, idless, kind);
        }
        // The document's header and footer: written by slot, read back as written.
        await command('margin-text', {
            owner: '',
            field: 'header',
            slots: [null, 'none', null, null, { text: 'Draft' }],
        });
        assert.equal(current.status, 0);
        const margins = (await post('publishing-state')).publishing.margins;
        assert.equal(margins.length, 1);
        const [header] = margins;
        assert.deepEqual([header.owner, header.field], ['document', 'header']);
        assert.equal(
            current.projection.slice(header.start, header.start + header.length),
            '(first: none, rest: {Draft})',
        );
        assert.deepEqual(
            header.slots.map((slot) => slot.kind),
            ['unset', 'none', 'unset', 'unset', 'text'],
        );
        const rest = header.slots[4];
        assert.equal(current.projection.slice(rest.start, rest.start + rest.length), 'Draft');
        assert.deepEqual(
            header.slots.map((slot) => slot.text),
            ['', '', '', '', 'Draft'],
        );
        await command('undo');
        assert.equal(current.projection, idless);
        // Typed on its page where none shows: the document's, written after the last
        // declaration; the page's margins read for the caret held there (EDITING "Headers and
        // footers on the page").
        const [page] = (await post('publishing-state')).publishing.pages;
        assert.equal(page.margins.length, 4);
        assert(page.margins.every((m) => BigInt(m.numerator) > 0n));
        await command('margin-typed', { index: 0, field: 'header', text: 'Hi' });
        assert.equal(current.status, 0);
        assert.equal(current.projection, `${idless}\\document(header: {Hi})\n`);
        await command('undo');
        assert.equal(current.projection, idless);
        for (const body of [
            { index: 0, field: 'side', text: 'Hi' },
            { index: -1, field: 'header', text: 'Hi' },
            { index: 0, field: 'header', text: '' },
        ]) {
            const previous = host.snapshot();
            await assert.rejects(
                post('command', {
                    kind: 'margin-typed',
                    ...body,
                    sequence: String(BigInt(current.highWater) + 1n),
                }),
            );
            assert.equal(host.snapshot().source, previous.source);
        }
        for (const slots of [[null], [{ text: 1 }, null, null, null, null], 'none']) {
            const previous = host.snapshot();
            await assert.rejects(
                post('command', {
                    kind: 'margin-text',
                    owner: '',
                    field: 'footer',
                    slots,
                    sequence: String(BigInt(current.highWater) + 1n),
                }),
            );
            assert.equal(host.snapshot().source, previous.source);
        }
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: Buffer.from(named).toString('base64'),
            name: 'Styles.litryn',
        });
    }
    for (const value of [undefined, null, 4, 'bad\0name', '--bad']) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'story-style',
                story: 'a',
                style: value,
                sequence: String(BigInt(current.highWater) + 1n),
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    // Relative leading stays relative to each paragraph's own font size.
    const spacing = {
        style: 'body',
        field: 'leading',
        inherit: false,
        value: { numerator: '9', denominator: '5' },
        unit: 'em',
    };
    await command('style-paragraph', spacing);
    assert.equal(current.status, 0);
    assert.equal(current.projection, named.replace('\\style(body,', '\\style(body,leading:1.8em,'));
    await command('style-paragraph', spacing);
    assert.equal(current.status, 0);
    assert.equal(current.committed, false);
    await command('undo');
    assert.equal(current.source, beforeStyle);
    // Typed in inches, so written in them.
    await command('style-paragraph', {
        style: 'body',
        field: 'leading',
        inherit: false,
        value: { numerator: '1', denominator: '4' },
        unit: 'in',
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(!current.trusted);
    assert.equal(
        current.projection,
        named.replace('\\style(body,', '\\style(body,leading:0.25in,'),
    );
    assert.equal(
        (await post('publishing-state')).publishing.styles.find((s) => s.id === 'body').paragraph
            .specified,
        1,
    );
    await command('undo');
    assert.equal(current.source, beforeStyle);
    for (const invalid of [
        { field: 'unknown', inherit: false, value: inch(1) },
        { field: 'space-before', inherit: false, value: inch(1), unit: 'em' },
        { field: 'leading', inherit: true, unit: 'em' },
        { field: 'leading', inherit: 0, value: inch(1) },
        { field: 'composer', inherit: false, composer: 'other' },
        { field: 'leading', inherit: true, value: inch(1) },
        { field: 'leading', inherit: false },
        { field: 'leading', inherit: false, value: { numerator: '2', denominator: '2' } },
        { field: 'space-before', inherit: false, value: inch(1), breakBefore: 'page' },
    ]) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'style-paragraph',
                style: 'body',
                sequence: String(BigInt(current.highWater) + 1n),
                ...invalid,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    for (const breakBefore of ['none', 'column', 'frame', 'page']) {
        await command('style-paragraph', {
            style: 'body',
            field: 'break-before',
            inherit: false,
            breakBefore,
        });
        assert.equal(current.status, 0);
        assert(current.committed);
        assert(!current.trusted);
        assert.equal(
            current.projection,
            named.replace('\\style(body,', `\\style(body,break-before:${breakBefore},`),
        );
        await command('undo');
        assert.equal(current.source, beforeStyle);
    }
    for (const invalid of [
        { breakBefore: 'spread' },
        { keepWithNext: 2, breakBefore: 'page' },
        { value: inch(1), breakBefore: 'page' },
        { inherit: true, breakBefore: 'none' },
    ]) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'style-paragraph',
                style: 'body',
                field: 'break-before',
                inherit: false,
                sequence: String(BigInt(current.highWater) + 1n),
                ...invalid,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    for (const [field, property, values] of [
        ['keep-with-next', 'keepWithNext', [0, 1, 3]],
        ['orphans', 'count', [0, 1, 2, 8]],
        ['widows', 'count', [0, 1, 2, 8]],
    ]) {
        for (const value of values) {
            await command('style-paragraph', {
                style: 'body',
                field,
                inherit: false,
                [property]: value,
            });
            assert.equal(current.status, 0);
            assert(current.committed);
            assert(!current.trusted);
            assert.equal(
                current.projection,
                named.replace('\\style(body,', `\\style(body,${field}:${value},`),
            );
            const local = (await post('publishing-state')).publishing.styles.find(
                (s) => s.id === 'body',
            ).paragraph;
            assert.equal(local[field === 'keep-with-next' ? 'keepWithNext' : field], value);
            await command('undo');
            assert.equal(current.source, beforeStyle);
        }
    }
    for (const invalid of [
        { field: 'orphans', count: -1 },
        { field: 'widows', count: 1.5 },
        { field: 'widows', count: '2' },
        { field: 'keep-with-next', keepWithNext: true },
        { field: 'keep-with-next', keepWithNext: 1.5 },
        { field: 'keep-with-next', keepWithNext: 2 ** 32 },
        { field: 'keep-with-next', keepWithNext: 1, count: 2 },
        { field: 'widows', count: 2, keepWithNext: 0 },
        { field: 'widows', count: 2, inherit: true },
    ]) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'style-paragraph',
                style: 'body',
                inherit: false,
                sequence: String(BigInt(current.highWater) + 1n),
                ...invalid,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    // A drop cap's lines (LANGUAGE §4): written in the style, 1 to 10, one Undo step each;
    // inherit removes it; the style's paragraph record then sets its bit.
    for (const lines of [1, 3, 10]) {
        await command('style-paragraph', {
            style: 'body',
            field: 'drop-cap',
            inherit: false,
            count: lines,
        });
        assert.equal(current.status, 0);
        assert(current.committed);
        assert.equal(
            current.projection,
            named.replace('\\style(body,', `\\style(body,drop-cap:${lines},`),
        );
        const local = (await post('publishing-state')).publishing.styles.find(
            (s) => s.id === 'body',
        ).paragraph;
        assert(local.specified & (1 << 10));
        await command('undo');
        assert.equal(current.source, beforeStyle);
    }
    {
        const text = current.projection;
        const at = text.indexOf('\\style(body,') + '\\style(body,'.length;
        await command('source', { changes: [{ from: at, to: at, text: 'drop-cap:2,' }] });
        assert.equal(
            current.projection,
            named.replace('\\style(body,', '\\style(body,drop-cap:2,'),
        );
        await command('style-paragraph', { style: 'body', field: 'drop-cap', inherit: true });
        assert.equal(current.status, 0);
        assert(current.committed);
        assert.equal(current.source, beforeStyle);
        await command('undo');
        await command('undo');
        assert.equal(current.source, beforeStyle);
    }
    // Lanes (LANGUAGE §4): `split` 2 or more and its gutter a length, written in the style,
    // one Undo step each.
    for (const [field, change, written, bit] of [
        ['split', { count: 2 }, 'split:2', 15],
        ['split', { count: 40 }, 'split:40', 15],
        ['span', { count: 0 }, 'span:all', 17],
        ['span', { count: 3 }, 'span:3', 17],
        ['baseline-grid-align', { count: 1 }, 'baseline-grid-align:true', 19],
        ['baseline-grid-align', { count: 0 }, 'baseline-grid-align:false', 19],
        ['split-gutter', { value: { numerator: '1', denominator: '4' } }, 'split-gutter:18pt', 16],
    ]) {
        await command('style-paragraph', { style: 'body', field, inherit: false, ...change });
        assert.equal(current.status, 0);
        assert(current.committed);
        assert.equal(
            current.projection,
            named.replace('\\style(body,', `\\style(body,${written},`),
        );
        const local = (await post('publishing-state')).publishing.styles.find(
            (s) => s.id === 'body',
        ).paragraph;
        assert(local.specified & (1 << bit));
        await command('undo');
        assert.equal(current.source, beforeStyle);
    }
    for (const invalid of [
        { field: 'baseline-grid-align', value: { numerator: '1', denominator: '4' } },
        { field: 'span', value: { numerator: '1', denominator: '4' } },
        { field: 'split', count: 2.5 },
        { field: 'split', value: { numerator: '1', denominator: '4' } },
        { field: 'split-gutter', count: 2 },
        { field: 'split-gutter' },
        { field: 'drop-cap', count: 2.5 },
        { field: 'drop-cap', count: 2, inherit: true },
        { field: 'tab-stops', count: 2 },
        { field: 'drop-cap-letters', count: 2 },
    ]) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'style-paragraph',
                style: 'body',
                inherit: false,
                sequence: String(BigInt(current.highWater) + 1n),
                ...invalid,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    // A count out of its field's range reaches the engine, the one owner of each field's range
    // (publishing_plans.c), which refuses it and writes nothing; so does a side break in a
    // document whose pages have no sides. With sides, a side break is written.
    for (const refused of [
        { field: 'widows', count: 9 },
        { field: 'baseline-grid-align', count: 2 },
        { field: 'span', count: 4294967295 },
        { field: 'split', count: 4294967295 },
        { field: 'drop-cap', count: 0 },
        { field: 'drop-cap', count: 11 },
        { field: 'hyphenate-min-word', count: 0 },
        { field: 'hyphenate-min-before', count: 17 },
        { field: 'break-before', breakBefore: 'left' },
        { field: 'break-before', breakBefore: 'right' },
    ]) {
        const before = current.source;
        await command('style-paragraph', { style: 'body', inherit: false, ...refused });
        assert.notEqual(current.status, 0, JSON.stringify(refused));
        assert(!current.committed);
        assert.equal(current.source, before);
    }
    {
        const at = current.projection.indexOf('\\document(') + '\\document('.length;
        assert(at >= '\\document('.length, 'the publication declares its document');
        await command('source', { changes: [{ from: at, to: at, text: 'binding:left,' }] });
        const sided = current.projection;
        for (const side of ['left', 'right']) {
            await command('style-paragraph', {
                style: 'body',
                field: 'break-before',
                inherit: false,
                breakBefore: side,
            });
            assert.equal(current.status, 0);
            assert(current.committed);
            assert.equal(
                current.projection,
                sided.replace('\\style(body,', `\\style(body,break-before:${side},`),
            );
            await command('undo');
        }
        await command('undo');
        assert.equal(current.source, beforeStyle);
    }
    // The baseline grid (LANGUAGE §4): written into \\document in points through the identity
    // planner, read back exact; a zero grid is refused and writes nothing.
    {
        const before = host.snapshot().source;
        await command('document-identity', { field: 'baseline-grid', value: '12' });
        assert.equal(current.status, 0);
        assert(current.projection.includes('\\document(baseline-grid:12pt,'), current.projection);
        const grid = (await post('publishing-state')).publishing.baselineGrid;
        assert.deepEqual(grid, {
            increment: { numerator: '1', denominator: '6' },
            start: { numerator: '0', denominator: '1' },
        });
        const previous = host.snapshot();
        const refused = await post('command', {
            kind: 'document-identity',
            field: 'baseline-grid',
            value: '0',
            sequence: String(BigInt(current.highWater) + 1n),
        }).catch(() => null);
        assert(!refused || refused.status !== 0);
        if (refused) current = refused;
        assert.equal(host.snapshot().source, previous.source);
        await command('undo');
        assert.equal(current.source, before);
    }
    // Indents (LANGUAGE §4): lengths in the style (worked out, so in points), a first-line one
    // signed by `negative`;
    // one Undo step each; the style's paragraph record then sets its bit (7, 13, 14).
    for (const [field, value, negative, spelling, bit] of [
        ['start-indent', { numerator: '1', denominator: '2' }, undefined, 'start-indent:36pt', 7],
        ['first-indent', { numerator: '1', denominator: '6' }, undefined, 'first-indent:12pt', 13],
        ['end-indent', { numerator: '1', denominator: '8' }, undefined, 'end-indent:9pt', 14],
        ['first-indent', { numerator: '1', denominator: '4' }, true, 'first-indent:-18pt', 13],
    ]) {
        await command('style-paragraph', {
            style: 'body',
            field,
            inherit: false,
            value,
            ...(negative === undefined ? {} : { negative }),
        });
        assert.equal(current.status, 0);
        assert(current.committed);
        assert.equal(
            current.projection,
            named.replace('\\style(body,', `\\style(body,${spelling},`),
        );
        const local = (await post('publishing-state')).publishing.styles.find(
            (s) => s.id === 'body',
        ).paragraph;
        assert(local.specified & (1 << bit));
        await command('undo');
        assert.equal(current.source, beforeStyle);
    }
    for (const invalid of [
        { field: 'first-indent' },
        { field: 'end-indent', value: { numerator: '1', denominator: '8' }, negative: true },
        { field: 'start-indent', value: { numerator: '1', denominator: '8' }, negative: false },
        { field: 'first-indent', value: { numerator: '0', denominator: '1' }, negative: true },
        { field: 'first-indent', value: { numerator: '1', denominator: '8' }, negative: 1 },
        { field: 'first-indent', value: { numerator: '1', denominator: '8' }, count: 2 },
        { field: 'end-indent', value: { numerator: '-1', denominator: '8' } },
    ]) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'style-paragraph',
                style: 'body',
                inherit: false,
                sequence: String(BigInt(current.highWater) + 1n),
                ...invalid,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    // A first line's style (LANGUAGE §4): a declared style's name, bit 19; one Undo step
    // each, the inherited value removing it.
    {
        await command('style-paragraph', {
            style: 'body',
            field: 'first-line-style',
            inherit: false,
            name: 'body',
        });
        assert.equal(current.status, 0);
        assert(current.committed);
        assert.equal(
            current.projection,
            named.replace('\\style(body,', '\\style(body,first-line-style:body,'),
        );
        const local = (await post('publishing-state')).publishing.styles.find(
            (s) => s.id === 'body',
        ).paragraph;
        assert(local.specified & (1 << 18));
        await command('style-paragraph', {
            style: 'body',
            field: 'first-line-style',
            inherit: true,
        });
        assert.equal(current.status, 0);
        assert.equal(current.source, beforeStyle);
        await command('undo');
        await command('undo');
        assert.equal(current.source, beforeStyle);
    }
    for (const invalid of [
        { field: 'first-line-style' },
        { field: 'first-line-style', name: '' },
        { field: 'first-line-style', name: 7 },
        { field: 'first-line-style', name: 'body', count: 1 },
        { field: 'first-line-style', name: 'body', value: { numerator: '1', denominator: '8' } },
        { field: 'first-line-style', name: 'body', inherit: true },
        { field: 'end-indent', name: 'body', value: { numerator: '1', denominator: '8' } },
    ]) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'style-paragraph',
                style: 'body',
                inherit: false,
                sequence: String(BigInt(current.highWater) + 1n),
                ...invalid,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    // Color and lines go through the same checked property planner as every text property.
    {
        const before = current.projection;
        await command('style-property', {
            style: 'body',
            field: 'color',
            inherit: false,
            value: { numerator: String(0xff0011), denominator: '1' },
        });
        assert.equal(current.status, 0);
        assert(current.projection.includes('color:#ff0011'), current.projection);
        await command('style-property', {
            style: 'body',
            field: 'underline',
            inherit: false,
            boolean: true,
        });
        assert.equal(current.status, 0);
        assert(current.projection.includes('underline:true'), current.projection);
        await command('undo');
        await command('undo');
        assert.equal(current.projection, before);
    }
    // Tracking (LANGUAGE §6) travels as its spelling, which the worker's planner checks: an em
    // length from -0.1em to 1em, written in the style, one Undo step; inherit removes it; any other
    // spelling changes nothing.
    {
        const before = current.projection;
        for (const text of ['0.05em', '-0.1em', '1em']) {
            await command('style-property', {
                style: 'body',
                field: 'tracking',
                inherit: false,
                text,
            });
            assert.equal(current.status, 0);
            assert(current.committed);
            assert.equal(
                current.projection,
                before.replace('\\style(body,', `\\style(body,tracking:${text},`),
            );
            if (text !== '1em') await command('undo');
        }
        await command('style-property', { style: 'body', field: 'tracking', inherit: true });
        assert.equal(current.status, 0);
        assert.equal(current.projection, before);
        for (const text of ['2em', '1pt', '0.05', '-0.2em', '0.05 em']) {
            const previous = current.source;
            current = await post('command', {
                kind: 'style-property',
                style: 'body',
                field: 'tracking',
                inherit: false,
                text,
                sequence: String(BigInt(current.highWater) + 1n),
            });
            assert.notEqual(current.status, 0, text);
            assert.equal(current.source, previous);
        }
        await command('undo');
        await command('undo');
        assert.equal(current.projection, before);
    }
    await command('style-property', {
        style: 'body',
        field: 'font-size',
        inherit: false,
        value: { numerator: '1', denominator: '3' },
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(!current.trusted);
    assert.equal(current.projection, named.replace('font-size:18pt', 'font-size:24pt'));
    await command('undo');
    assert.equal(current.source, beforeStyle);
    for (const invalid of [
        { field: 'font-family', inherit: true, text: 'bad' },
        { field: 'font-family', inherit: false, text: '\ud800' },
        { field: 'font-size', inherit: false },
        { field: 'font-weight', inherit: false, boolean: 1 },
        { field: 'language', inherit: false, text: 'en', boolean: false },
    ]) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'style-property',
                style: 'body',
                sequence: String(BigInt(current.highWater) + 1n),
                ...invalid,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    await command('style-composition', {
        style: 'body',
        field: 'hyphenate',
        inherit: false,
        value: 0,
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(!current.trusted);
    assert.equal(
        current.projection,
        named.replace('\\style(body,', '\\style(body,hyphenate:false,'),
    );
    await command('undo');
    assert.equal(current.source, beforeStyle);
    // A range's part is its exact signed source value, written alone into its record.
    for (const [field, value, written] of [
        ['letter-spacing.min', '-0.4%', 'letter-spacing:(min:-0.4%)'],
        ['glyph-scaling.max', '101.5%', 'glyph-scaling:(max:101.5%)'],
        ['word-spacing.min', '80%', 'word-spacing:(min:80%)'],
    ]) {
        await command('style-composition', { style: 'body', field, inherit: false, value });
        assert.equal(current.status, 0);
        assert.equal(
            current.projection,
            named.replace('\\style(body,', `\\style(body,${written},`),
        );
        await command('undo');
        assert.equal(current.source, beforeStyle);
    }
    for (const invalid of [
        { field: 'word-spacing', inherit: false, value: 0 },
        { field: 'glyph-scaling', inherit: false, value: 0 },
        { field: 'letter-spacing', inherit: false, value: 0 },
        { field: 3, inherit: false, value: 0 },
        { field: 'profile', inherit: false, value: 0 },
        { field: 'hyphenate', inherit: 0, value: 0 },
        { field: 'hyphenate', inherit: true, value: 0 },
        { field: 'hyphenate', inherit: false, value: -1 },
        { field: 'hyphenate', inherit: false, value: 0.5 },
        { field: 'hyphenate', inherit: false, value: 1000001 },
        { field: 'word-spacing.min', inherit: false, value: 80 },
        { field: 'word-spacing.min', inherit: false, value: '80.5%' },
        { field: 'glyph-scaling.max', inherit: false, value: '100.00001%' },
        { field: 'letter-spacing.min', inherit: false, value: '-0.001%' },
        { field: 'letter-spacing.max', inherit: false, value: '0.002em' },
        { field: 'word-spacing.stretch', inherit: false, value: '20%' },
        { field: 'font-expansion.stretch', inherit: false, value: '0.4%' },
        { field: 'tracking.stretch', inherit: false, value: '0.002em' },
    ]) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'style-composition',
                style: 'body',
                sequence: String(BigInt(current.highWater) + 1n),
                ...invalid,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    for (const kind of ['text-style', 'paragraph-style'])
        for (const target of [
            undefined,
            [],
            Array(9).fill('1'),
            Array(10).fill(1),
            Array(10).fill('18446744073709551616'),
        ]) {
            const previous = host.snapshot();
            await assert.rejects(
                post('command', {
                    kind,
                    style: 'body',
                    target,
                    sequence: String(BigInt(current.highWater) + 1n),
                }),
            );
            assert.equal(host.snapshot().source, previous.source);
            assert.equal(host.snapshot().highWater, previous.highWater);
        }
    // A paragraph's own fields: a malformed intention is refused before the worker.
    const paragraphTarget = Array(10).fill('1');
    for (const invalid of [
        { action: 'set' },
        { action: 'unknown' },
        { action: 'clear', target: undefined },
        { action: 'clear', paragraph: { field: 'keep-together', inherit: true } },
        {
            action: 'set',
            paragraph: { field: 'keep-together', inherit: true },
            box: { field: 'inset', value: '4' },
        },
        { action: 'set', box: { field: 'rule-left', value: 'black' } },
        { action: 'set', box: { field: 'fill', value: 'rust\0' } },
        { action: 'set', list: { field: 'kind', value: 'numbered' } },
        { action: 'set', list: { field: 'numbering', value: 'roman\0' } },
        { action: 'box-on', style: 'Body' },
        { action: 'box-off', box: { field: 'fill', value: 'black' } },
        { action: 'clear', list: { field: 'numbering', value: 'roman' } },
        { action: 'set', paragraph: { field: 'first-line-style', inherit: false } },
        { action: 'set', paragraph: { field: 'first-line-style', inherit: true, name: 'Lead' } },
        { action: 'new-style' },
        { action: 'update-style', style: 'Lead' },
    ]) {
        const previous = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'paragraph-fields',
                target: paragraphTarget,
                sequence: String(BigInt(current.highWater) + 1n),
                ...invalid,
            }),
        );
        assert.equal(host.snapshot().source, previous.source);
        assert.equal(host.snapshot().highWater, previous.highWater);
    }
    assert.equal(
        host.snapshot().protocols.inspection,
        16,
        'reported packet identity matches current reader',
    );
    // The unequal-frame article four times as long: it composes with the paragraph composer,
    // and choosing the line composer is an explicit authored change, never an automatic fallback.
    const stories = await fs.readFile('examples/publishing-stories.litryn', 'utf8'),
        article =
            /\\story\(article, through: \[[^\]]*\]\)\{\\block\(composer: paragraph\)\{([^}\\]*)/.exec(
                stories,
            )[1],
        example = stories.replace(article, Array(4).fill(article).join(' '));
    const exact = Buffer.from(example).toString('base64'),
        repaired = Buffer.from(
            example.replace(
                '{\\block(composer: paragraph){Across',
                '{\\block(composer: line){Across',
            ),
        ).toString('base64');
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: exact,
        name: 'Stories.litryn',
    });
    await command('trust');
    // The long article through its unequal frames composes with the composer it declares.
    current = await post('render', { story: 'article', sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.renderStatus, 0);
    assert.equal(current.source, exact);
    assert.equal(current.steps, 0);
    // The story's composer is a composition field of the \\block wrapping its text.
    const intent = {
        kind: 'story-composition',
        story: 'article',
        field: 'composer',
        inherit: false,
        value: 1,
        sequence: String(BigInt(current.highWater) + 1n),
    };
    current = await post('command', intent);
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.equal(current.source, repaired);
    assert.equal(current.steps, 1);
    const accepted = current;
    current = await post('command', { ...intent, revision: '1' });
    assert(current.replayed);
    assert.equal(current.source, repaired);
    assert.equal(current.revision, accepted.revision);
    current = await post('command', { ...intent, revision: '1', value: 0 });
    assert.notEqual(current.status, 0);
    assert.equal(current.source, repaired);
    for (const story of ['article', 'caption', 'note']) {
        current = await post('render', { story, sections: true });
        assert.equal(
            current.preview,
            'current',
            JSON.stringify({ story, renderStatus: current.renderStatus, usage: current.usage }),
        );
        assert.equal(current.source, repaired);
        assert.equal(current.steps, 1);
    }
    await command('undo');
    assert.equal(current.source, exact);
    current = await post('render', { story: 'article', sections: true });
    assert.equal(current.renderStatus, 0);
    assert.equal(current.source, exact);
    await command('redo');
    current = await post('render', { sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.source, repaired);
    const revision = current.revision;
    await command('story-composition', {
        story: 'article',
        field: 'composer',
        inherit: false,
        value: 1,
    });
    assert(!current.committed);
    assert.equal(current.revision, revision);
    assert.equal(current.steps, 1);
    // Current two-page example exercises the same checked operation through typed host requests.
    const pageBefore = current;
    // Page-order units are declared pages and flows, with no count ceiling (DEVELOPMENT "No artificial limits"): a long
    // order is the planner's to refuse, and a refusal changes nothing.
    {
        const refused = await post('command', {
            kind: 'page-order',
            order: Array(65).fill('opening'),
            sequence: String(BigInt(current.highWater) + 1n),
        });
        assert.notEqual(refused.status, 0);
        assert(!refused.committed);
        assert.equal(refused.source, pageBefore.source);
        current = refused;
    }
    for (const order of [null, [], ['bad\0name'], [42]]) {
        await assert.rejects(
            post('command', {
                kind: 'page-order',
                order,
                sequence: String(BigInt(current.highWater) + 1n),
            }),
        );
        assert.equal(host.snapshot().source, pageBefore.source);
        assert.equal(host.snapshot().highWater, current.highWater);
    }
    await command('page-order', { order: ['continuation', 'opening'] });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.equal(current.steps, 2);
    assert.deepEqual(
        (await post('publishing-state')).publishing.pages.map((p) => p.id),
        ['continuation', 'opening'],
    );
    current = await post('render', { story: null, sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.selectedStory, null);
    await command('undo');
    assert.equal(current.source, pageBefore.source);
    assert.equal(current.cursor, pageBefore.cursor);
    // Authored page IDs must never replace the independent writer-page lease.
    const parentSource = source.replace(
        '\\page(',
        '\\artwork(base){\\frame(header,x:1in,y:0in,width:3in,height:1in){Header}}\n\\page(',
    );
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: Buffer.from(parentSource).toString('base64'),
        name: 'Decorations.litryn',
    });
    await command('owner-decorations', { owner: 'p', decorations: ['base'] });
    assert.equal(
        current.status,
        0,
        'owner-decorations uses the authored page id independently of the writer-page lease',
    );
    assert(current.committed);
    assert.equal(current.steps, 1);
    assert(!current.trusted);
    const assigned = current;
    let decorated = (await post('publishing-state')).publishing;
    assert.equal(decorated.instances.length, 1);
    assert.equal(decorated.stories.length, 2);
    assert.equal(decorated.frames.length, 2);
    // A decoration is an instance node of the page with no id of its own, on every page.
    assert(
        decorated.nodes.some((node) => node.kind === 'instance' && !node.id && node.on === 'all'),
    );
    // The same list again is no edit.
    await command('owner-decorations', { owner: 'p', decorations: ['base'] });
    assert.equal(current.status, 0);
    assert(!current.committed);
    assert.equal(current.steps, 1);
    // Exact replay; the same sequence with another payload changes nothing.
    const twice = {
        kind: 'owner-decorations',
        owner: 'p',
        decorations: ['base', 'base'],
        sequence: String(BigInt(current.highWater) + 1n),
        revision: current.revision,
    };
    current = await post('command', twice);
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.equal(current.steps, 2);
    const doubled = current;
    current = await post('command', twice);
    assert(current.replayed);
    assert.equal(current.source, doubled.source);
    current = await post('command', { ...twice, decorations: ['base'] });
    assert.notEqual(current.status, 0);
    assert.equal(current.source, doubled.source);
    decorated = (await post('publishing-state')).publishing;
    assert.equal(decorated.instances.length, 2);
    // A missing artwork or owner is refused and changes nothing.
    for (const extra of [
        { owner: 'p', decorations: ['missing'] },
        { owner: 'nowhere', decorations: [] },
    ]) {
        await command('owner-decorations', extra);
        assert.notEqual(current.status, 0);
        assert.equal(current.source, doubled.source);
    }
    // Malformed payloads never reach the worker.
    for (const extra of [{ owner: 'p' }, { owner: 'p', decorations: 'base' }]) {
        const before = host.snapshot();
        await assert.rejects(
            post('command', {
                kind: 'owner-decorations',
                sequence: String(BigInt(current.highWater) + 1n),
                ...extra,
            }),
        );
        assert.equal(host.snapshot().source, before.source);
        assert.equal(host.snapshot().highWater, before.highWater);
    }
    // Any number of artworks: 100 in one list.
    await command('owner-decorations', { owner: 'p', decorations: Array(100).fill('base') });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.equal((await post('publishing-state')).publishing.instances.length, 100);
    await command('undo');
    assert.equal(current.source, doubled.source);
    await command('owner-decorations', { owner: 'p', decorations: [] });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.equal((await post('publishing-state')).publishing.instances.length, 0);
    const cleared = current;
    await command('undo');
    assert.equal(current.source, doubled.source);
    await command('redo');
    assert.equal(current.source, cleared.source);
    await command('undo');
    await command('undo');
    assert.equal(current.source, assigned.source);
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: Buffer.from(source).toString('base64'),
        name: 'Graphics.litryn',
    });
    // A drawn shape has no id: a new one is asked for with none, an existing one by `#N`.
    const graphic = {
        operation: 'create',
        graphicId: '',
        pageId: 'p',
        shape: 'rectangle',
        lengths: [1, 1, 3, 2, 0].map((n) => ({
            numerator: String(n),
            denominator: '1',
            negative: false,
        })),
        rgb: [0, 0, 0],
    };
    await command('graphic-edit', graphic);
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(!current.trusted);
    const graphicCreated = current.source;
    const createdText = Buffer.from(graphicCreated, 'base64').toString('utf8');
    assert(createdText.includes('\\rectangle(') && !createdText.includes('fill'), createdText);
    assert(!createdText.includes('id:'), createdText);
    const unnamed = (await post('publishing-state')).publishing.graphics[0];
    assert.equal(unnamed.id, '');
    assert.equal(unnamed.shape, 'rectangle');
    const key = `#${unnamed.node}`;
    // It has no fill, and the default line in black at 1pt as its outline (LANGUAGE §5), neither
    // written; a fill written takes the outline away, and a stroke's width written keeps it black.
    const shapeNow = async () => (await post('publishing-state')).publishing.graphics[0];
    assert.deepEqual([unnamed.fill, unnamed.fillWritten], [{ kind: 'none' }, false]);
    const outlined = ({ stroke }) => [
        stroke.paint,
        stroke.rgb,
        stroke.paintWritten,
        stroke.widthWritten,
    ];
    const black = { kind: 'named', name: 'black' };
    assert.deepEqual(outlined(unnamed), [black, [0, 0, 0], false, false]);
    await command('graphic-paint', { graphic: key, color: 'black' });
    assert.equal(current.status, 0);
    let painted = await shapeNow();
    assert.deepEqual([painted.fill, painted.fillWritten], [black, true]);
    assert.deepEqual(outlined(painted), [{ kind: 'none' }, [0, 0, 0], false, false]);
    // No fill again: the source is as drawn and the outline is back; a second None is no change.
    for (const committed of [true, false]) {
        await command('graphic-paint', { graphic: key, color: 'none' });
        assert.deepEqual([current.status, current.committed], [0, committed]);
        assert.equal(Buffer.from(current.source, 'base64').toString('utf8'), createdText);
    }
    const bare = await shapeNow();
    assert.deepEqual([bare.fill, bare.fillWritten], [{ kind: 'none' }, false]);
    assert.deepEqual(outlined(bare), [black, [0, 0, 0], false, false]);
    await command('undo');
    await command('undo');
    await command('graphic-line', { graphic: key, part: 'width', value: '2' });
    assert.equal(current.status, 0);
    painted = await shapeNow();
    assert.deepEqual(outlined(painted), [black, [0, 0, 0], false, true]);
    await command('undo');
    // The outline is taken away by `stroke: none`, and changed at one edge, keeping the others.
    for (const [field, value, written] of [
        [{ field: 'stroke' }, 'none', 'stroke: none'],
        [
            { field: 'edge-paint', edge: 'top' },
            'white',
            'stroke: (top: white, right: black, bottom: black, left: black)',
        ],
    ]) {
        await command('box-edit', { box: key, ...field, value });
        assert.equal(current.status, 0);
        const text = Buffer.from(current.source, 'base64').toString('utf8');
        assert(text.includes(written), text);
        await command('undo');
        assert.equal(current.source, graphicCreated);
    }
    // A name or an id-like `#N` never creates, and an empty key edits nothing.
    for (const extra of [
        { operation: 'delete', graphicId: key },
        { ...graphic, rgb: [256, 0, 0] },
        {
            ...graphic,
            lengths: graphic.lengths.map((v, i) => (i === 2 ? { ...v, negative: true } : v)),
        },
        { ...graphic, graphicId: 'panel' },
        { ...graphic, graphicId: key },
        { ...graphic, operation: 'update', graphicId: '' },
    ]) {
        const before = host.snapshot();
        await assert.rejects(command('graphic-edit', extra));
        assert.equal(host.snapshot().source, before.source);
        assert.equal(host.snapshot().highWater, before.highWater);
    }
    // A new shape is drawn unpainted: one asked for with a colour is refused.
    await command('graphic-edit', { ...graphic, rgb: [10, 20, 30] });
    assert.notEqual(current.status, 0);
    assert.equal(current.source, graphicCreated);
    await command('graphic-edit', { ...graphic, operation: 'update', graphicId: key });
    assert.equal(current.status, 0);
    assert(!current.committed);
    assert.equal(current.source, graphicCreated);
    // A shape moves off its page's left edge, onto the pasteboard: its x is written negative.
    await command('graphic-edit', {
        ...graphic,
        operation: 'update',
        graphicId: key,
        lengths: graphic.lengths.map((v, i) => (i === 0 ? { ...v, negative: true } : v)),
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    const offPage = Buffer.from(current.source, 'base64').toString('utf8');
    assert(offPage.includes('x: -72pt, y: 72pt'), offPage);
    await command('undo');
    assert.equal(current.source, graphicCreated);
    await command('page-tree', { action: 'delete', ids: [key] });
    assert.equal(current.status, 0);
    assert(current.committed);
    await command('undo');
    assert.equal(current.source, graphicCreated);
    await command('undo');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    // An ellipse, then its fill by a channel and by a named colour (LANGUAGE §5).
    await command('graphic-edit', { ...graphic, shape: 'ellipse' });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(Buffer.from(current.source, 'base64').toString('utf8').includes('\\ellipse('));
    const ellipse = (await post('publishing-state')).publishing.graphics[0];
    assert.equal(ellipse.shape, 'ellipse');
    const oval = `#${ellipse.node}`;
    await command('graphic-edit', {
        ...graphic,
        shape: 'ellipse',
        operation: 'update',
        graphicId: oval,
        rgb: [40, 50, 60],
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(Buffer.from(current.source, 'base64').toString('utf8').includes('fill: #28323c'));
    await command('graphic-paint', { graphic: oval, color: 'black' });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(Buffer.from(current.source, 'base64').toString('utf8').includes('fill: black'));
    await command('page-tree', { action: 'delete', ids: [oval] });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    for (let i = 0; i < 4; ++i) await command('undo');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    // A line drawn at its default 1pt writes no stroke; its colour and width, set together, are
    // one `stroke:` record, and its colour alone joins a record holding only its width.
    const lineOf = (points) => ({
        ...graphic,
        shape: 'line',
        lengths: [
            ...graphic.lengths.slice(0, 4),
            { numerator: '1', denominator: String(72 / points), negative: false },
        ],
    });
    for (const [drawn, width, written] of [
        [1, 2, 'stroke: (paint: #28323c, width: 2pt)'],
        [1, 1, 'stroke: #28323c'],
        [3, 3, 'stroke: (paint: #28323c, width: 3pt)'],
    ]) {
        await command('graphic-edit', lineOf(drawn));
        assert.equal(current.status, 0);
        const text = () => Buffer.from(current.source, 'base64').toString('utf8');
        assert.equal(text().includes('stroke: (width: 3pt)'), drawn === 3, text());
        const line = (await post('publishing-state')).publishing.graphics[0];
        assert.deepEqual(line.rgb, [0, 0, 0]);
        await command('graphic-edit', {
            ...lineOf(width),
            operation: 'update',
            graphicId: `#${line.node}`,
            rgb: [40, 50, 60],
        });
        assert.equal(current.status, 0);
        assert(text().includes(written), text());
        await command('undo');
        await command('undo');
        assert.equal(current.source, Buffer.from(source).toString('base64'));
    }
    // A path (LANGUAGE §3): written in Source, listed as a path with its extent derived; the
    // swatch writes its fill, a list of its own where it has none, and Move its x and y, each one
    // Undo step, its segments unchanged. It is neither created nor updated by a graphic edit.
    const segments = '{\\to(x:1in,y:0in)\\to(x:1in,y:1in,via:(x:1.5in,y:0.5in))\\close}';
    const pathAt = source.indexOf('}\n\\story(a');
    await command('source', {
        changes: [{ from: pathAt, to: pathAt, text: `  \\path${segments}\n` }],
    });
    assert.equal(current.status, 0);
    const drawn = (await post('publishing-state')).publishing.graphics[0];
    assert.equal(drawn.shape, 'path');
    assert.equal(drawn.id, '');
    const pathKey = `#${drawn.node}`;
    const pathText = () => Buffer.from(current.source, 'base64').toString('utf8');
    await command('graphic-paint', { graphic: pathKey, color: 'black' });
    assert.equal(current.status, 0);
    assert(pathText().includes(`\\path(fill: black)${segments}`), pathText());
    await command('page-tree', {
        action: 'translate',
        ids: [pathKey],
        dx: inch(1),
        dy: inch(2),
    });
    assert.equal(current.status, 0);
    assert(pathText().includes(`\\path(x: 72pt, y: 144pt, fill: black)${segments}`), pathText());
    const beforeEdit = host.snapshot();
    await assert.rejects(command('graphic-edit', { ...graphic, shape: 'path' }));
    assert.equal(host.snapshot().source, beforeEdit.source);
    const refusedEdit = await command('graphic-edit', {
        ...graphic,
        operation: 'update',
        graphicId: pathKey,
    });
    assert.notEqual(refusedEdit.status, 0);
    assert.equal(host.snapshot().source, beforeEdit.source);
    for (let i = 0; i < 3; ++i) await command('undo');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    // A line's stroke, a part at a time (LANGUAGE §5): each control's word merges into
    // `stroke:`, one Undo step each, and the graph reports what is drawn; a part a line does not
    // take, and a shape with no stroke, change nothing.
    await command('source', {
        changes: [{ from: pathAt, to: pathAt, text: '  \\line(x:1in,y:1in,to:(x:1in,y:0in))\n' }],
    });
    assert.equal(current.status, 0);
    const ruled = (await post('publishing-state')).publishing.graphics[0];
    assert.equal(ruled.shape, 'line');
    assert.deepEqual(
        { form: ruled.stroke.form, painted: ruled.stroke.painted, dash: ruled.stroke.dash },
        { form: 'none', painted: true, dash: 'solid' },
    );
    const ruleKey = `#${ruled.node}`;
    const ruleText = () => Buffer.from(current.source, 'base64').toString('utf8');
    await command('graphic-line', { graphic: ruleKey, part: 'width', value: '0.5' });
    assert.equal(current.status, 0);
    assert(ruleText().includes('\\line(stroke:(width:0.5pt),x:1in'), ruleText());
    await command('graphic-line', { graphic: ruleKey, part: 'dash', value: 'dashed' });
    await command('graphic-line', { graphic: ruleKey, part: 'end', value: 'arrow' });
    assert.equal(current.status, 0);
    assert(ruleText().includes('stroke:(width:0.5pt,dash:[3pt,2pt],end:arrow)'), ruleText());
    const drawnRule = (await post('publishing-state')).publishing.graphics[0];
    assert.deepEqual(
        [drawnRule.stroke.form, drawnRule.stroke.dash, drawnRule.stroke.end],
        ['record', 'dashed', 'arrow'],
    );
    const beforeAlign = host.snapshot().source;
    const refusedAlign = await command('graphic-line', {
        graphic: ruleKey,
        part: 'position',
        value: 'inside',
    });
    assert.notEqual(refusedAlign.status, 0);
    assert.equal(host.snapshot().source, beforeAlign);
    await assert.rejects(command('graphic-line', { graphic: ruleKey, part: 'paint', value: 'x' }));
    for (let i = 0; i < 4; ++i) await command('undo');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    // Print colour (LANGUAGE §5): a shape's fill written as CMYK and its overprint, each one
    // Undo step through op 88, the graph reporting both; bad shares and words change nothing.
    await command('source', {
        changes: [
            {
                from: pathAt,
                to: pathAt,
                text: '  \\rectangle(x:1in,y:3in,width:1in,height:1in,fill:black)\n',
            },
        ],
    });
    assert.equal(current.status, 0);
    const inked = (await post('publishing-state')).publishing.graphics[0];
    assert.deepEqual([inked.ink, inked.cmyk, inked.overprint], ['cmyk', [0, 0, 0, 10000], 'none']);
    const inkKey = `#${inked.node}`;
    const inkText = () => Buffer.from(current.source, 'base64').toString('utf8');
    await command('graphic-line', { graphic: inkKey, part: 'cmyk', value: '80 10 0 20.5' });
    assert.equal(current.status, 0);
    assert(inkText().includes('fill:(c:80%,m:10%,y:0%,k:20.5%)'), inkText());
    await command('graphic-line', { graphic: inkKey, part: 'overprint', value: 'both' });
    assert.equal(current.status, 0);
    assert(inkText().includes('\\rectangle(overprint:both,x:1in'), inkText());
    const reinked = (await post('publishing-state')).publishing.graphics[0];
    assert.deepEqual(
        [reinked.ink, reinked.cmyk, reinked.overprint],
        ['cmyk', [8000, 1000, 0, 2050], 'both'],
    );
    const beforeInk = host.snapshot().source;
    for (const [part, value] of [
        ['cmyk', '101 0 0 0'],
        ['cmyk', '1.50 0 0 0'],
        ['overprint', 'maybe'],
    ]) {
        assert.notEqual(
            (await command('graphic-line', { graphic: inkKey, part, value })).status,
            0,
        );
        assert.equal(host.snapshot().source, beforeInk);
    }
    await assert.rejects(
        command('graphic-line', { graphic: inkKey, part: 'cmyk', value: '1 2 3' }),
    );
    for (let i = 0; i < 3; ++i) await command('undo');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    // A frame's own paint and corners (LANGUAGE §5), and a rectangle's corner: one option per
    // command, one Undo step each, reported back on the node; a frame with no stroke takes no
    // width, and a bad radius changes nothing.
    await command('source', {
        changes: [
            {
                from: pathAt,
                to: pathAt,
                text: '  \\frame(boxed,x:1in,y:1in,width:2in,height:1in){Boxed}\n  \\rectangle(x:1in,y:3in,width:1in,height:1in,fill:black)\n',
            },
        ],
    });
    assert.equal(current.status, 0);
    const boxText = () => Buffer.from(current.source, 'base64').toString('utf8');
    const beforeWidth = host.snapshot().source;
    assert.notEqual(
        (await command('box-edit', { box: 'boxed', field: 'stroke-width', value: '2' })).status,
        0,
    );
    assert.equal(host.snapshot().source, beforeWidth);
    await command('box-edit', { box: 'boxed', field: 'fill', value: 'black' });
    await command('box-edit', { box: 'boxed', field: 'stroke', value: 'white' });
    await command('box-edit', { box: 'boxed', field: 'stroke-width', value: '2' });
    await command('box-edit', { box: 'boxed', field: 'corner', value: '4' });
    assert.equal(current.status, 0);
    assert(
        boxText().includes(
            '\\frame(boxed,corner:4pt,stroke:(paint:white,width:2pt),fill:black,x:1in',
        ),
        boxText(),
    );
    const boxed = (await post('publishing-state')).publishing;
    const frameNode = boxed.nodes[boxed.frames.find((f) => f.id === 'boxed').node];
    assert.deepEqual(
        [frameNode.box.fill, frameNode.box.stroke, frameNode.box.strokeForm, frameNode.box.corner],
        [{ kind: 'named', name: 'black' }, { kind: 'named', name: 'white' }, 'record', 'length'],
    );
    const square = boxed.graphics.find((g) => g.shape === 'rectangle');
    await command('box-edit', { box: `#${square.node}`, field: 'corner', value: '6' });
    assert(boxText().includes('\\rectangle(corner:6pt,x:1in,y:3in'), boxText());
    const beforeCorner = host.snapshot().source;
    assert.notEqual(
        (await command('box-edit', { box: 'boxed', field: 'corner', value: 'soft' })).status,
        0,
    );
    assert.equal(host.snapshot().source, beforeCorner);
    await assert.rejects(command('box-edit', { box: 'boxed', field: 'shadow', value: '1' }));
    for (let i = 0; i < 6; ++i) await command('undo');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    // A box's stroke by edge (LANGUAGE §12): one line written out as its four edges with one
    // changed, an edge written `none`, an edge's width merged into it and an edge taken away by an
    // empty value, each one Undo step and reported
    // back on the node; the whole-stroke options refuse on a stroke by edge, and an edge field
    // needs its edge.
    await command('source', {
        changes: [
            {
                from: pathAt,
                to: pathAt,
                text: '  \\frame(edged,x:1in,y:1in,width:2in,height:1in,stroke:white){Edged}\n',
            },
        ],
    });
    assert.equal(current.status, 0);
    await command('box-edit', {
        box: 'edged',
        field: 'edge-paint',
        edge: 'bottom',
        value: 'black',
    });
    await command('box-edit', { box: 'edged', field: 'edge-paint', edge: 'left', value: 'none' });
    await command('box-edit', { box: 'edged', field: 'edge-width', edge: 'bottom', value: '2' });
    await command('box-edit', { box: 'edged', field: 'edge-paint', edge: 'right', value: '' });
    assert.equal(current.status, 0);
    assert(
        boxText().includes('stroke:(top:white,bottom:(paint:black,width:2pt),left:none)){Edged}'),
        boxText(),
    );
    const edgedState = (await post('publishing-state')).publishing;
    const edgedNode = edgedState.nodes[edgedState.frames.find((f) => f.id === 'edged').node];
    assert.equal(edgedNode.box.strokeForm, 'edges');
    assert.deepEqual(
        edgedNode.box.edges.map((e) => [e.edge, e.form, e.paint.name ?? e.paint.kind]),
        [
            ['top', 'paint', 'white'],
            ['right', 'none', 'none'],
            ['bottom', 'record', 'black'],
            ['left', 'paint', 'none'],
        ],
    );
    assert.deepEqual(edgedNode.box.edges[2].width, {
        numerator: '1',
        denominator: '36',
        negative: false,
    });
    const beforeWhole = host.snapshot().source;
    assert.notEqual(
        (await command('box-edit', { box: 'edged', field: 'stroke', value: 'black' })).status,
        0,
    );
    assert.equal(host.snapshot().source, beforeWhole);
    await assert.rejects(
        command('box-edit', { box: 'edged', field: 'edge-paint', value: 'black' }),
    );
    await assert.rejects(
        command('box-edit', { box: 'edged', field: 'edge-paint', edge: 'middle', value: 'black' }),
    );
    await assert.rejects(
        command('box-edit', { box: 'edged', field: 'stroke', edge: 'top', value: 'black' }),
    );
    for (let i = 0; i < 5; ++i) await command('undo');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    // A style's paragraph box (LANGUAGE §6): its fill, a rule above, its inset and box-width,
    // each one edit of the style's declaration, reported on its record and undone exactly; a
    // style's inset and box-width are no frame's, and a box field needs a style.
    const styleAt = source.indexOf('\\page(');
    await command('source', {
        changes: [{ from: styleAt, to: styleAt, text: '\\style(aside,font-size:9pt)\n' }],
    });
    assert.equal(current.status, 0);
    const declared = host.snapshot().source;
    await command('box-edit', { box: 'aside', field: 'fill', value: 'white', style: true });
    await command('box-edit', {
        box: 'aside',
        field: 'edge-paint',
        edge: 'top',
        value: 'black',
        style: true,
    });
    await command('box-edit', { box: 'aside', field: 'inset', value: '4.5', style: true });
    await command('box-edit', { box: 'aside', field: 'box-width', value: 'text', style: true });
    assert.equal(current.status, 0);
    assert(
        boxText().includes(
            '\\style(aside,box-width:text,inset:4.5pt,stroke:(top:black),fill:white,font-size:9pt)',
        ),
        boxText(),
    );
    const boxedStyle = (await post('publishing-state')).publishing.styles.find(
        (style) => style.id === 'aside',
    );
    assert.deepEqual(boxedStyle.box, ['fill', 'stroke', 'inset', 'box-width']);
    // One side of the inset: the one length becomes the record of the four sides, and Reset of
    // a side takes it away; a side is a style's only.
    await command('box-edit', { box: 'aside', field: 'inset-top', value: '6', style: true });
    await command('box-edit', { box: 'aside', field: 'inset-left', value: '', style: true });
    assert(boxText().includes('inset:(top:6pt,right:4.5pt,bottom:4.5pt),stroke'), boxText());
    await assert.rejects(command('box-edit', { box: 'edged', field: 'inset-top', value: '2' }));
    await command('undo');
    await command('undo');
    // `column` is written as typed, standing over what a base style gives.
    await command('box-edit', { box: 'aside', field: 'box-width', value: 'column', style: true });
    assert(boxText().includes('\\style(aside,box-width:column,inset'), boxText());
    // Edit Style's Reset: an empty value takes each option the style writes away.
    await command('box-edit', { box: 'aside', field: 'box-width', value: '', style: true });
    await command('box-edit', { box: 'aside', field: 'inset', value: '', style: true });
    await command('box-edit', { box: 'aside', field: 'fill', value: '', style: true });
    await command('box-edit', {
        box: 'aside',
        field: 'edge-paint',
        edge: 'top',
        value: '',
        style: true,
    });
    assert(/\\style\(aside,\s*font-size:9pt\)/.test(boxText()), boxText());
    await assert.rejects(
        command('box-edit', { box: 'aside', field: 'inset', value: '-1', style: true }),
    );
    assert.notEqual(
        (await command('box-edit', { box: 'aside', field: 'box-width', value: '0', style: true }))
            .status,
        0,
    );
    await assert.rejects(command('box-edit', { box: 'edged', field: 'inset', value: '2' }));
    await assert.rejects(
        command('box-edit', { box: 'aside', field: 'fill', value: 'white', style: 'yes' }),
    );
    for (let i = 0; i < 9; ++i) await command('undo');
    assert.equal(host.snapshot().source, declared);
    await command('undo');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    // Drawn outlines (LANGUAGE §5): the worker's graph names a declared one by its name and a
    // boolean drawn in place by its operation, for Layers.
    await command('source', {
        changes: [
            {
                from: pathAt,
                to: pathAt,
                text: '  \\ring(x:1in,fill:black)\\intersect{\\ring \\ring(x:1in)}\n',
            },
        ],
    });
    await command('source', {
        changes: [
            {
                from: 0,
                to: 0,
                text: '\\let(ring:\\subtract{\\ellipse(width:2in,height:2in)\\ellipse(x:0.5in,y:0.5in,width:1in,height:1in)})\n',
            },
        ],
    });
    assert.equal(current.status, 0);
    const outlines = (await post('publishing-state')).publishing;
    assert.deepEqual(
        outlines.graphics.slice(0, 2).map((g) => [g.shape, g.outline, g.id]),
        [
            ['shape', 'ring', ''],
            ['shape', 'intersect', ''],
        ],
    );
    assert.deepEqual(
        outlines.shapes.map((s) => s.id),
        ['ring'],
    );
    for (let i = 0; i < 2; ++i) await command('undo');
    assert.equal(current.source, Buffer.from(source).toString('base64'));
    const png = await fs.readFile('examples/resources/gradient.png');
    // An image has no id: a new one is asked for with none, an existing one by `#N`.
    const image = {
        operation: 'create',
        imageId: '',
        pageId: 'p',
        digest: '27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019',
        // x, y and a width; the height follows the picture's proportions.
        lengths: [...[1, 2, 4].map(inch), null],
        png: png.toString('base64'),
    };
    const beforeImage = current;
    for (const extra of [
        { ...image, digest: 'x'.repeat(64) },
        { ...image, png: 'abcd=' },
        { ...image, png: 'AAAA\n' },
        // A box is a group's: width and height together refuse, and so do a fit or a clip.
        { ...image, lengths: [1, 2, 4, 2].map(inch) },
        { ...image, fit: 'contain' },
        { ...image, window: [0, 0, 1, 1].map(inch) },
        { ...image, lengths: [inch(0)] },
        // A name is never an image's: not to create one, nor to reach one.
        { ...image, imageId: 'photo' },
        { ...image, operation: 'update', imageId: 'photo' },
        { operation: 'fit-once', imageId: 'photo' },
        { operation: 'delete', imageId: 'photo' },
        { operation: 'crop', imageId: 'photo', window: [0, 0, 0, 1].map(inch), placed: [] },
        { operation: 'fit', imageId: 'photo', fit: 'none', contentAlign: 'top' },
    ]) {
        const before = host.snapshot();
        await assert.rejects(command('image-edit', extra));
        assert.equal(host.snapshot().source, before.source);
        assert.equal(host.snapshot().highWater, before.highWater);
    }
    await command('image-edit', image);
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(!current.trusted);
    assert.equal(current.cursor, 1);
    const imageCreated = current;
    // Recovery reads every file the session holds with its path: the acquired image is the file
    // at the path its image names, and reopening the source with that file restores it exactly.
    const file = `images/${image.digest}.png`;
    assert(Buffer.from(imageCreated.source, 'base64').includes(file));
    const recovery = await post('recovery-files');
    assert.deepEqual(recovery.recoveryFiles, [{ path: file, bytes: png.toString('base64') }]);
    const imageGraph = (await post('publishing-state')).publishing;
    assert.equal(imageGraph.images[0].digest, image.digest);
    assert.deepEqual(imageGraph.images[0].ppi, [2, 2]);
    assert.deepEqual(imageGraph.images[0].lengths.slice(2), [
        { ...inch(4), negative: false },
        null,
    ]);
    assert.deepEqual([imageGraph.images[0].group, imageGraph.images[0].parent], [null, null]);
    const created = `#${imageGraph.images[0].node}`;
    await command('image-edit', { ...image, operation: 'update', imageId: created });
    assert.equal(current.status, 0);
    assert(!current.committed);
    assert.equal(current.revision, imageCreated.revision);
    await command('trust');
    current = await post('render', { story: null, sections: true });
    assert.equal(current.preview, 'current');
    await command('page-tree', { action: 'delete', ids: [created] });
    assert.equal(current.status, 0);
    assert(current.committed);
    await command('undo');
    assert.equal(current.source, imageCreated.source);
    current = await post('render', { sections: true });
    assert.equal(current.preview, 'current');
    await command('undo');
    assert.equal(current.source, beforeImage.source);
    // A new image has no id; the image tools and Delete take it as `#N`.
    await command('image-edit', { ...image, imageId: '' });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert(!Buffer.from(current.source, 'base64').toString('utf8').includes('id:'));
    const text = () => Buffer.from(current.source, 'base64').toString('utf8');
    const imageState = async () => {
        const state = (await post('publishing-state')).publishing;
        return { state, row: state.images[0], key: `#${state.images[0].node}` };
    };
    let { state, row, key: imageKey } = await imageState();
    assert.equal(row.id, '');
    // A description belongs to one placement. Decorative and unlabelled are distinct.
    const alt = (value) =>
        command('page-tree', { action: 'set', ids: [imageKey], field: 'alt', value });
    const unlabeled = current.source;
    const label = 'A "quay" -- Ø \\ a\npier';
    assert(!Object.hasOwn(row, 'alt'));
    await alt(label);
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.equal((await imageState()).row.alt, label);
    const described = current.source;
    await alt(label);
    assert.equal(current.status, 0);
    assert(!current.committed);
    await alt('');
    assert.equal((await imageState()).row.alt, '');
    const decorative = current.source;
    await alt(null);
    assert(!Object.hasOwn((await imageState()).row, 'alt'));
    assert.equal(current.source, unlabeled);
    for (const before of [decorative, described, unlabeled]) {
        await command('undo');
        assert.equal(current.source, before);
    }
    // Fit once needs a group fitting the image in proportion: none does, so nothing changes.
    const unfitted = current.source;
    const refusedOnce = await command('image-edit', { operation: 'fit-once', imageId: imageKey });
    assert.notEqual(refusedOnce.status, 0);
    assert.equal(refusedOnce.treeRefusal, 'no-fit');
    assert.equal(current.source, unfitted);
    // Fit wraps it in a new group whose box is the rectangle it fills, so nothing moves.
    await command('image-edit', { operation: 'fit', imageId: imageKey, fit: 'contain' });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.match(text(), /\\group\([^)]*fit: ?contain[^)]*\)\{\s*\\image\(/);
    ({ state, row, key: imageKey } = await imageState());
    assert.equal(row.parent, row.node - 1);
    assert.equal(row.group, row.parent);
    assert.equal(state.nodes[row.group].values.fit, 'contain');
    assert.deepEqual(row.placed.slice(0, 3), [
        ...[0, 0].map((n) => ({ ...inch(n), negative: false })),
        { ...inch(4), negative: false },
    ]);
    // Fit once writes that fit on the image and keeps the group's box.
    await command('image-edit', { operation: 'fit-once', imageId: imageKey });
    assert.equal(current.status, 0);
    assert(current.committed);
    ({ state, row, key: imageKey } = await imageState());
    assert.equal(state.nodes[row.group].values.fit, null);
    assert(state.nodes[row.group].values.box);
    // Crop: the group's box becomes the window, with clip: bounds, and the image moves in it.
    const exactSigned = (n, d, negative = false) => ({
        numerator: String(n),
        denominator: String(d),
        negative,
    });
    await command('image-edit', {
        operation: 'crop',
        imageId: imageKey,
        window: [exactSigned(1, 2), exactSigned(1, 4), inch(2), inch(1)],
        placed: row.placed.slice(0, 3),
    });
    assert.equal(current.status, 0);
    assert(current.committed);
    assert.match(text(), /clip: ?bounds/);
    ({ state, row, key: imageKey } = await imageState());
    assert.equal(state.nodes[row.group].values.clipBounds, true);
    assert.deepEqual(row.window, [
        exactSigned(0, 1),
        exactSigned(0, 1),
        exactSigned(2, 1),
        exactSigned(1, 1),
    ]);
    assert.deepEqual(row.placed.slice(0, 2), [exactSigned(1, 2, true), exactSigned(1, 4, true)]);
    await command('page-tree', { action: 'delete', ids: [`#${row.group}`] });
    assert.equal(current.status, 0);
    assert(current.committed);
    for (let i = 0; i < 5; ++i) await command('undo');
    assert.equal(current.source, beforeImage.source);
    // A running head and the page count written into a decoration artwork's frame text
    // (LANGUAGE §8), each one Undo step; a malformed request never reaches the worker, and an
    // unknown artwork changes nothing.
    const beforeFields = current.source;
    const fieldsText = () => Buffer.from(current.source, 'base64').toString('utf8');
    await command('source', {
        changes: [
            {
                from: fieldsText().length,
                to: fieldsText().length,
                text: '\\artwork(head){\\frame(chapter,x:1in,y:0.2in,width:3in,height:0.3in){Head}}\n',
            },
        ],
    });
    assert.equal(current.status, 0);
    await command('decoration-field', {
        artwork: 'head',
        frame: 'chapter',
        field: 'running-head',
        level: 1,
        show: 'label-title',
    });
    assert(
        fieldsText().includes('{Head \\ref(\\heading(level: 1), show: label-title)}'),
        fieldsText(),
    );
    await command('decoration-field', { artwork: 'head', frame: 'chapter', field: 'page-count' });
    assert(fieldsText().includes('show: label-title) \\page-count}'), fieldsText());
    await assert.rejects(
        command('decoration-field', {
            artwork: 'head',
            frame: 'chapter',
            field: 'page-count',
            level: 1,
        }),
        /Invalid decoration field/,
    );
    const beforeUnknown = host.snapshot().source;
    assert.notEqual(
        (await command('decoration-field', { artwork: 'nowhere', field: 'page-count' })).status,
        0,
    );
    assert.equal(host.snapshot().source, beforeUnknown);
    for (let i = 0; i < 3; ++i) await command('undo');
    assert.equal(current.source, beforeFields);
    // Its file list does not follow the source: the image is now named only by the history
    // (Redo would bring it back), and the file is still copied. A checkpoint is written at every
    // revision while files are read only when they change, so a smaller set would leave a file
    // an Undo names again missing from recovery until the next read.
    assert(!Buffer.from(current.source, 'base64').includes(file));
    const beforeFiles = host.snapshot(),
        unused = await post('recovery-files');
    assert.deepEqual(unused.recoveryFiles, recovery.recoveryFiles);
    assert(unused.filesGeneration > 0);
    for (const key of ['source', 'revision', 'steps', 'highWater', 'trusted', 'saved', 'exported'])
        assert.equal(host.snapshot()[key], beforeFiles[key]);
    await assert.rejects(post('recovery-files', { revision: '0' }), /Stale recovery source/);
    // The digest-keyed routes are no routes.
    await assert.rejects(post('resource-get', { index: 0 }), /Unknown operation/);
    await assert.rejects(post('recovery-resources'), /Unknown operation/);
    const openBase = {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: imageCreated.source,
        name: 'Resolved.litryn',
    };
    {
        // Open with files is one transaction: a file the session refuses refuses the Open, names
        // the file and leaves the current document as it was (source, revision, history, files),
        // consuming only the request's sequence. A large file has no host ceiling (DEVELOPMENT "No artificial limits").
        const kept = [
            'document',
            'source',
            'revision',
            'steps',
            'cursor',
            'filesGeneration',
            'trusted',
            'name',
        ];
        const refused = async (files, refusedFile, extra = {}, refusalProblem = null) => {
            const before = host.snapshot();
            const request = {
                ...openBase,
                document: before.document,
                revision: before.revision,
                sequence: String(BigInt(before.highWater) + 1n),
                ...files,
                ...extra,
            };
            const reply = await post('open', request);
            assert.notEqual(reply.status, 0, refusedFile);
            assert.equal(reply.refusedFile, refusedFile);
            // An image file the engine refused names its problem, as the image would.
            assert.equal(reply.refusalProblem ?? null, refusalProblem, refusedFile);
            const after = host.snapshot();
            for (const key of kept) assert.deepEqual(after[key], before[key], key);
            assert.equal(after.highWater, String(BigInt(before.highWater) + 1n));
            current = after;
            assert.deepEqual((await post('recovery-files')).recoveryFiles, recovery.recoveryFiles);
            return request;
        };
        const zeros = Buffer.alloc(1048576).toString('base64');
        // A valid PNG wider than any former limit: another file's bytes for a replayed request.
        const chunk = (type, data) => {
            const length = Buffer.alloc(4),
                crc = Buffer.alloc(4),
                body = Buffer.concat([Buffer.from(type), data]);
            length.writeUInt32BE(data.length);
            crc.writeUInt32BE(zlib.crc32(body));
            return Buffer.concat([length, body, crc]);
        };
        const header = Buffer.alloc(13);
        header.writeUInt32BE(4097, 0);
        header.writeUInt32BE(1, 4);
        header[8] = 8;
        header[9] = 2;
        const wide = Buffer.concat([
            Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
            chunk('IHDR', header),
            chunk('IDAT', zlib.deflateSync(Buffer.alloc(4097 * 3 + 1))),
            chunk('IEND', Buffer.alloc(0)),
        ]).toString('base64');
        const replayed = await refused({ assets: [{ path: file, bytes: zeros }] }, file, {}, 3064);
        // The same request replays its refusal; the same sequence with other files is refused.
        {
            const before = host.snapshot();
            const again = await post('open', replayed);
            assert(again.replayed);
            assert.equal(again.refusedFile, file);
            assert.equal(host.snapshot().highWater, before.highWater);
            assert.equal(host.snapshot().source, before.source);
            await assert.rejects(
                post('open', { ...replayed, assets: [{ path: file, bytes: wide }] }),
                /identity reused/,
            );
            current = host.snapshot();
        }
        // A file admitted before the refused one is not kept either.
        await refused(
            {
                assets: [
                    { path: file, bytes: png.toString('base64') },
                    { path: 'images/other.png', bytes: zeros },
                ],
            },
            'images/other.png',
            {},
            3064,
        );
        // A library at a path no declaration form admits.
        await refused(
            {
                libraries: [
                    {
                        path: 'styles/../house.litryn',
                        bytes: Buffer.from('\\style(x)').toString('base64'),
                    },
                ],
                assets: [{ path: file, bytes: png.toString('base64') }],
            },
            'styles/../house.litryn',
        );
        // Project Open: the profile matches, and a refused file still refuses the whole Open.
        await refused(
            { assets: [{ path: file, bytes: zeros }] },
            file,
            {
                profile: host.snapshot().projectProfile,
                name: 'Project.litryn',
            },
            3064,
        );
        // Malformed file lists refuse before anything is sent.
        const before = host.snapshot();
        for (const [files, pattern] of [
            [
                {
                    assets: [
                        { path: file, bytes: png.toString('base64') },
                        { path: file, bytes: png.toString('base64') },
                    ],
                },
                /named twice/,
            ],
            [{ assets: [{ path: file, bytes: 'AB==' }] }, /Noncanonical/],
            [{ assets: [{ path: file }] }, /Invalid project file/],
            [{ assets: {} }, /Invalid project files/],
        ])
            await assert.rejects(
                post('open', {
                    ...openBase,
                    document: before.document,
                    revision: before.revision,
                    sequence: String(BigInt(before.highWater) + 1n),
                    ...files,
                }),
                pattern,
            );
        await assert.rejects(
            post('new', {
                document: before.document,
                revision: before.revision,
                sequence: String(BigInt(before.highWater) + 1n),
                assets: [{ path: file, bytes: png.toString('base64') }],
            }),
            /Invalid project files/,
        );
        for (const key of [...kept, 'highWater'])
            assert.deepEqual(host.snapshot()[key], before[key], key);
    }
    // One 8 by 6 file, three placements. A clip keeps the full picture's scale.
    // The stretch acts along the picture's own axes even when the group turns.
    {
        const picture = `\\image("${file}", width: 1in)`;
        const bytes = `\\page(sheet, width: 6in, height: 9in){
            ${picture}
            \\group(width: 0.5in, height: 0.5in, clip: bounds){${picture}}
            \\group(width: 2in, height: 3in, fit: stretch, rotation: 90deg){${picture}}
        }`;
        const before = host.snapshot();
        current = await post('open', {
            ...openBase,
            document: before.document,
            revision: before.revision,
            sequence: String(BigInt(before.highWater) + 1n),
            bytes: Buffer.from(bytes).toString('base64'),
            assets: recovery.recoveryFiles,
        });
        assert.equal(current.status, 0);
        const { images } = (await post('publishing-state')).publishing;
        assert.deepEqual(
            images.map((row) => row.ppi),
            [
                [8, 8],
                [8, 8],
                [4, 2],
            ],
        );
    }
    // Open followed by the file's supply: the composition Open with files must equal.
    let suppliedFacts;
    {
        const before = host.snapshot();
        current = await post('open', {
            ...openBase,
            document: before.document,
            revision: before.revision,
            sequence: String(BigInt(before.highWater) + 1n),
        });
        assert.equal(current.status, 0);
        assert.equal(current.filesGeneration, 0);
        // An image file the engine refuses names its problem and changes no file.
        const cut = await post('library-supply', {
            path: file,
            bytes: png.subarray(0, png.length - 4).toString('base64'),
        });
        assert.notEqual(cut.status, 0);
        assert.equal(cut.refusalProblem, 3215);
        assert.equal(host.snapshot().filesGeneration, 0);
        // So does a font file that is no usable font, supplied from Dependencies.
        const font = await post('library-supply', {
            path: 'fonts/broken.otf',
            bytes: Buffer.from('OTTO not a font').toString('base64'),
        });
        assert.notEqual(font.status, 0);
        assert.equal(font.refusalProblem, 3028);
        assert.equal(host.snapshot().filesGeneration, 0);
        current = await post('library-supply', { path: file, bytes: png.toString('base64') });
        assert.equal(current.filesGeneration, 1);
        await command('trust');
        current = await post('render', { story: null, sections: true });
        assert.equal(current.preview, 'current');
        suppliedFacts = (await post('layout-facts', { publication: current.artifact.publication }))
            .facts;
        assert(suppliedFacts);
    }
    const openRequest = {
        writer,
        page,
        document: host.snapshot().document,
        revision: host.snapshot().revision,
        ...openBase,
        sequence: String(BigInt(host.snapshot().highWater) + 1n),
        assets: recovery.recoveryFiles,
    };
    current = await host.post('open', openRequest);
    assert.equal(current.status, 0);
    assert(!current.trusted);
    assert.equal(current.source, imageCreated.source);
    assert.equal(current.filesGeneration, 1);
    assert.equal(current.steps, 0);
    current = await host.post('open', openRequest);
    assert(current.replayed);
    assert.equal(current.steps, 0);
    await command('trust');
    current = await post('render', { story: null, sections: true });
    assert.equal(current.preview, 'current');
    assert.deepEqual((await post('recovery-files')).recoveryFiles, recovery.recoveryFiles);
    assert.equal(
        (await post('layout-facts', { publication: current.artifact.publication })).facts,
        suppliedFacts,
        'Open with files composes as Open followed by each supply',
    );
    // The project profile, or why there is none, is the whole state's, which the lease answers.
    assert(host.snapshot().projectProfile, host.snapshot().projectError);
    assert.equal(current.projectProfile, undefined);
    const beforeExport = current;
    await command('export');
    assert.equal(current.status, 0);
    assert.equal(current.source, beforeExport.source);
    const exported = current;
    const saved = await post('project-snapshot', { snapshot: current.snapshot });
    assert.equal(saved.revision, exported.revision);
    assert.equal(saved.snapshot, exported.snapshot);
    assert.deepEqual(Object.keys(saved).sort(), [
        'document',
        'project',
        'projectWarnings',
        'revision',
        'snapshot',
    ]);
    const project = await decodeProject(Buffer.from(saved.project, 'base64'));
    assert.deepEqual(project.entries.get('source.litryn'), Buffer.from(exported.source, 'base64'));
    assert(!('resources' in project), 'a placed image travels with its path');
    assert.equal(project.assets.length, 1);
    assert.equal(project.assets[0].path, file);
    assert.equal(project.assets[0].sha256, image.digest);
    assert.equal(project.assets[0].bytes.toString('base64'), png.toString('base64'));
    assert.deepEqual(project.missing, []);
    assert.equal(project.manifest.fonts.length, 4);
    assert.equal(project.manifest.licenses.length, 1);
    const portableOpen = {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: exported.source,
        name: 'Portable.litryn',
        profile: project.entries.get('profile.json').toString('base64'),
        assets: project.assets.map(({ path, bytes }) => ({
            path,
            bytes: bytes.toString('base64'),
        })),
    };
    const high = current.highWater;
    await assert.rejects(
        post('open', { ...portableOpen, profile: Buffer.from('{}').toString('base64') }),
        /no supported identities/,
    );
    assert.equal(host.snapshot().highWater, high);
    assert.equal(host.snapshot().source, exported.source);
    current = await post('open', portableOpen);
    assert.equal(current.status, 0);
    assert(!current.trusted);
    assert.equal(current.steps, 0);
    assert.equal(current.source, exported.source);
    await command('trust');
    current = await post('render', { sections: true });
    assert.equal(current.preview, 'current');
    await command('export');
    const validExport = current;
    await command('source', { changes: [{ from: 0, to: 0, text: 'Broken {' }] });
    await assert.rejects(
        post('project-snapshot', {
            revision: validExport.revision,
            snapshot: validExport.snapshot,
        }),
        /checkpoint changed/,
    );
    current = await post('render', { sections: true });
    // Root text is left out and listed, the rest composing; the project keeps its bytes.
    assert.equal(current.preview, 'current');
    assert(
        current.problems.some((problem) => problem.from === 0),
        JSON.stringify(current.problems),
    );
    await command('export');
    const invalidExport = current;
    const invalidSaved = await post('project-snapshot', { snapshot: current.snapshot });
    const invalidProject = await decodeProject(Buffer.from(invalidSaved.project, 'base64'));
    assert.deepEqual(
        invalidProject.entries.get('source.litryn'),
        Buffer.from(invalidExport.source, 'base64'),
    );
    assert.deepEqual(invalidProject.assets, project.assets);
    assert.equal(host.snapshot().steps, invalidExport.steps);
    await command('undo');
    current = await post('render', { sections: true });
    assert.equal(current.preview, 'current');
    assert.equal(current.source, exported.source);
    {
        // A relative leading (LANGUAGE §6) reaches the style record as relative, its em
        // written in Source; an absolute one as its exact length.
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: Buffer.from(
                source.replace('\\page(', '\\style(body,font-size:18pt,leading:1.4em)\n\\page('),
            ).toString('base64'),
            name: 'Relative leading.litryn',
        });
        assert.equal(current.status, 0);
        const body = (await post('publishing-state')).publishing.styles.find(
            (s) => s.id === 'body',
        ).paragraph;
        assert.equal(body.specified & 1, 1);
        assert.deepEqual(body.lengths[0], {
            numerator: '0',
            denominator: '1',
            negative: false,
            relative: true,
        }); // The bundled Keeps example, its document style's leading in em, opens and reads so.
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: (await fs.readFile('examples/keeps.litryn')).toString('base64'),
            name: 'Keeps.litryn',
        });
        assert.equal(current.status, 0);
        const styles = (await post('publishing-state')).publishing.styles;
        assert.equal(styles.find((s) => s.id === '#document').paragraph.lengths[0].relative, true);
        assert.equal(styles.find((s) => s.id === 'notice').paragraph.keepWithNext, 0);
    }
    {
        // A rectangle newly drawn in the Blank starter writes no stroke, so a change to its outline
        // has no text of its own to replace. The rest of the source stays byte for byte.
        const blank = await fs.readFile('examples/starters/blank.litryn');
        const text = () => Buffer.from(current.source, 'base64').toString('utf8');
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: blank.toString('base64'),
            name: 'Blank.litryn',
        });
        // Blank designs no page, and only a designed page's shapes are edited here: one is typed.
        await command('source', {
            changes: [
                {
                    from: blank.length,
                    to: blank.length,
                    text: '\\page(sheet, width: 8in, height: 10in){\n}\n',
                },
            ],
        });
        const quantity = (numerator) => ({ numerator, denominator: '1', negative: false });
        await command('graphic-edit', {
            operation: 'create',
            graphicId: '',
            pageId: 'sheet',
            shape: 'rectangle',
            lengths: ['1', '1', '3', '2', '0'].map(quantity),
            rgb: [0, 0, 0],
        });
        assert.equal(current.status, 0);
        const drawn = text();
        const [head, tail, ...more] = drawn.split('\\rectangle(');
        assert(head.startsWith(blank.toString('utf8')) && !more.length);
        const changed = async (change, stroke) => {
            const state = (await post('publishing-state')).publishing;
            const told = JSON.stringify(change);
            const reply = await command('box-edit', {
                box: `#${state.graphics[0].node}`,
                ...change,
            });
            assert.equal(reply.status, 0, told);
            // On a line of its own, as the options written there are.
            assert.equal(text(), `${head}\\rectangle(\n    stroke: ${stroke},${tail}`, told);
            await command('undo');
            assert.equal(text(), drawn, told);
        };
        const edges = ['top', 'right', 'bottom', 'left'];
        const record = (edge, line) =>
            `(${edges.map((e) => `${e}: ${e === edge ? line : 'black'}`).join(', ')})`;
        for (const edge of edges) {
            await changed({ field: 'edge-paint', edge, value: 'white' }, record(edge, 'white'));
            await changed(
                { field: 'edge-width', edge, value: '2' },
                record(edge, '(paint: black, width: 2pt)'),
            );
            // `none` is written: the edge's own, standing over what a style gives.
            await changed({ field: 'edge-paint', edge, value: 'none' }, record(edge, 'none'));
        }
        await changed({ field: 'stroke', value: 'none' }, 'none');
    }
    {
        // Each field of Stroke on a shape written with no option list: the option goes in a list of
        // its own after the shape's name, before its body, and Undo gives back every byte.
        const text = () => Buffer.from(current.source, 'base64').toString('utf8');
        const fields = [
            ['width', '2', 'width: 2pt'],
            ['dash', 'dashed', 'dash: [3pt, 2pt]'],
            ['cap', 'round', 'cap: round'],
            ['join', 'round', 'join: round'],
            ['position', 'inside', 'position: inside'],
            ['start', 'arrow', 'start: arrow'],
            ['end', 'arrow', 'end: arrow'],
        ];
        // An open path has no inside, and a closed outline no ends.
        for (const [name, body, refused] of [
            ['\\dot', '', ['start', 'end']],
            ['\\path', '{\\to(x: 1in, y: 1in)}', ['position']],
            ['\\union', '{\\dot \\dot(x: 1in)}', ['start', 'end']],
        ]) {
            const head =
                    '\n\\paginate(text){}\n\\let(dot: \\ellipse(width: 1in, height: 1in))\n' +
                    `\\page(sheet, width: 8in, height: 10in){\n${name}`,
                tail = `${body}\n}\n`;
            current = await post('open', {
                sequence: String(BigInt(current.highWater) + 1n),
                bytes: Buffer.from(head + tail).toString('base64'),
                name: 'Bare.litryn',
            });
            for (const [part, value, written] of fields) {
                const state = (await post('publishing-state')).publishing;
                const graphic = `#${state.graphics[0].node}`;
                await command('graphic-line', { graphic, part, value });
                if (refused.includes(part)) {
                    assert.notEqual(current.status, 0, `${name} ${part}`);
                    assert.equal(text(), head + tail, `${name} ${part}`);
                    continue;
                }
                assert.equal(current.status, 0, `${name} ${part}`);
                assert.equal(text(), `${head}(stroke: (${written}))${tail}`);
                await command('undo');
                assert.equal(text(), head + tail, `${name} ${part}`);
            }
        }
    }
    {
        // Emptying the width a rectangle in text must have is refused for its reason, and the
        // session goes on: a reason the host could not read would end it, with its document.
        const text = () => Buffer.from(current.source, 'base64').toString('utf8');
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: Buffer.from(
                '\\paginate(text){\\rectangle(anchor: free, x: 9pt, y: 0pt, width: 1in, height: 1in)Unsaved words}\n',
            ).toString('base64'),
            name: 'Blank.litryn',
        });
        await command('source', { changes: [{ from: 0, to: 0, text: '\n' }] });
        current = await post('render', { sections: true });
        const unsaved = text();
        const set = (value) =>
            command('text-object-set', { story: 'text', figure: 0, options: [['width', value]] });
        await set('');
        assert.notEqual(current.status, 0);
        assert.equal(current.refusalProblem, 3014);
        assert.equal(text(), unsaved);
        await set('2in');
        assert.equal(current.status, 0);
        assert.equal(text(), unsaved.replace('width: 1in', 'width: 2in'));
        await command('undo');
        assert.equal(text(), unsaved);
        // An artwork's use and an image have a size of their own: emptied, the option goes.
        for (const [call, only] of [
            ['\\mark(anchor: above, width: 2in)', '\\mark(anchor: above)'],
            ['\\image("FILE", anchor: above, width: 2in)', '\\image("FILE", anchor: above)'],
        ]) {
            current = await post('open', {
                sequence: String(BigInt(current.highWater) + 1n),
                bytes: Buffer.from(
                    '\n\\paginate(text){Words}\n\\artwork(mark){\\rectangle(width: 1in, height: 1in)}\n' +
                        '\\page(sheet, width: 8in, height: 10in){\n}\n',
                ).toString('base64'),
                name: 'Blank.litryn',
            });
            await command('image-edit', { ...image, pageId: 'sheet' });
            assert.equal(current.status, 0);
            const file = text().match(/images\/[0-9a-f]+\.png/)[0];
            const at = text().indexOf('Words');
            await command('source', {
                changes: [{ from: at, to: at, text: call.replace('FILE', file) + '\n\n' }],
            });
            current = await post('render', { sections: true });
            const sized = text();
            await set('');
            assert.equal(current.status, 0, call);
            assert.equal(
                text(),
                sized.replace(call.replace('FILE', file), only.replace('FILE', file)),
            );
            await command('undo');
            assert.equal(text(), sized, call);
        }
    }
    console.log(
        'PASS portable project capture/Open: matching source/files/profile, explicit trust, no imported history, stale checkpoint refusal and invalid-render source saving',
    );
    console.log(
        'PASS recovery files and Open with files: one transaction, a refused file (no PNG, past the image limits, a library path, a project Open) named and the current document kept, exact replay, composes as Open then supply',
    );
    console.log(
        "PASS image host: strict acquisition fields and base64, one size, separate writer lease, native resource, fit, Fit once and crop of the image's group, trust, no-op/delete/Undo and current retained-resource publication",
    );
    console.log(
        'PASS shared graphic host: pageId preserves writer lease, strict fields, source-only journal, exact no-op/delete/Undo',
    );
    console.log(
        'PASS shared parent host: independent writer lease, real source/instance graph, native output, captured replay, changed duplicate, no-op, invalid fields, reset-before-parent and exact Undo/Redo',
    );
    console.log(
        'PASS shared publishing host: nonexecuting graph, explicit story/current-source render, authored policy, source/Undo, fresh lease authority, refusal/recovery and New reset',
    );
} finally {
    worker.close();
}
