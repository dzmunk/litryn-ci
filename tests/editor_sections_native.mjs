// Two fresh native workers give identical publication identities. Compare exact
// reconstructed full bytes, not a normalized answer from the new decoder.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { sections, shell, fullPublication, verifySections } from '../apps/editor/host/sections.mjs';
import { documentSource, fixtures, variedParagraph } from './editor_prose_fixtures.mjs';
import { archive } from './editor_archive_fixture.mjs';
const executable = process.argv[2];
const incompatible = new EditorWorker(executable, [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
        (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
    ),
]);
// Deliberately send a version other than the wire's; the native worker must refuse it.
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
    // A document with no story: its pages carry the publication's identity as any other's.
    {
        name: 'story-less page',
        source: '\\page(p, width: 3in, height: 2in){\\rectangle(x: 1in, y: 0.5in, width: 1in, height: 1in, fill: (r: 200, g: 40, b: 20))}\n',
        sha256: null,
    },
];
for (const row of rows) {
    const workers = [0, 1].map(
        () =>
            new EditorWorker(executable, [
                'Tinos',
                ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
                    (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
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
        // Each page names the resources the inspection packet does, which the preview checks
        // before installing it (app/native_geometry.js); the publication is named once, by the
        // snapshot, so a page kept from the last publication keeps its bytes.
        const pages = [...full.html.matchAll(/<section data-page="\d+" data-resource="(\d+)"/g)];
        assert(pages.length > 0, row.name);
        assert(!full.html.includes('data-publication'), row.name);
        for (const page of pages) assert.equal(page[1], String(data.native.resources), row.name);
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
// A packet of any size: one story of 24,000 words in short paragraphs publishes whole, its
// inspection packet past 16,000,000 bytes.
{
    const w = new EditorWorker(executable, [
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
            (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
        ),
    ]);
    try {
        const text = ('Word '.repeat(40) + '\n\n').repeat(600);
        assert.equal(
            (await w.request(1, 1, 0, 0, Buffer.from(`\\paginate(s){${text}}\n`))).status,
            0,
        );
        const full = await w.request(6, 1, 0, 1);
        assert.equal(full.renderStatus, 0);
        const data = JSON.parse(
            full.html.match(
                /<script type="application\/json" id="snapshot">([\s\S]*?)<\/script>/,
            )[1],
        );
        const packet = Buffer.from(data.native.packet, 'base64');
        assert(packet.length > 16000000, `packet of ${packet.length} bytes`);
        console.log(JSON.stringify({ case: 'large packet', packetBytes: packet.length }));
    } finally {
        w.close();
    }
}
// Completing pages left pending (PUBLISHING "Pending pages"): with the viewport on the first page,
// a publication of a painted document leaves every later page pending in its page table; op 101
// `complete` makes it exact through the pages it asks for, the viewport's at least, and through
// every page when it asks for 0. A completion of another revision, or without its stop, refuses.
{
    // Varied prose: in repeated prose, whose three-line paragraphs no page splits, every later
    // page stands as one before it did and is taken whole.
    const row = rows.find((r) => r.name === 'varied-prose-100');
    const w = new EditorWorker(executable, [
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
            (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
        ),
    ]);
    const exact = (reply) => {
        const table = sections(reply.sections).pageTable;
        return Array.from(
            { length: (table.length - 16) / 40 },
            (_, i) => table.readUInt32BE(16 + 40 * i + 4) & 1,
        );
    };
    const stop = (n) => {
        const b = Buffer.alloc(8);
        b.writeBigUInt64BE(BigInt(n));
        return b;
    };
    try {
        assert.equal((await w.request(1, 1, 0, 0, Buffer.from(row.source))).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        const whole = await w.request(19, 1, 0, 1);
        const pages = exact(whole).length;
        assert(pages >= 3, `${pages} pages`);
        assert.deepEqual(exact(whole), Array(pages).fill(1));
        // An edit on the first page that moves every later line: its publication is exact
        // through the edit's and the caret's page, the viewport's being the first. (A page the
        // edit leaves as it stood would be taken whole, and exact.)
        const at = row.source.indexOf('Composition begins');
        const added =
            'Words added here make the paragraph longer by more than two whole lines of its ' +
            'page, so that every later line moves down and each later page changes with it. ';
        const edited = await w.request(
            2,
            1,
            2,
            1,
            encodeChanges([{ from: at, to: at, text: added }]),
            1,
        );
        assert.equal(edited.status, 0);
        const revision = Number(edited.revision);
        w.viewport = 1;
        const stopped = await w.request(19, 1, 0, revision);
        const first = exact(stopped).indexOf(0);
        assert(first >= 1 && first < pages - 1, `exact through ${first} of ${pages}`);
        assert.deepEqual(exact(stopped), [
            ...Array(first).fill(1),
            ...Array(pages - first).fill(0),
        ]);
        const batch = await w.request(101, 1, 0, revision, stop(first + 1));
        assert.equal(batch.renderStatus, 0);
        assert.deepEqual(exact(batch), [
            ...Array(first + 1).fill(1),
            ...Array(pages - first - 1).fill(0),
        ]);
        assert.notEqual(batch.publication, stopped.publication);
        const completed = await w.request(101, 1, 0, revision, stop(0));
        assert.deepEqual(exact(completed), Array(pages).fill(1));
        for (const [stale, payload] of [
            [revision + 1, stop(0)],
            [revision, Buffer.alloc(0)],
        ]) {
            const refused = await w.request(101, 1, 0, stale, payload);
            assert.notEqual(refused.status, 0);
            assert.equal(refused.sections, null);
        }
        console.log(
            JSON.stringify({ case: 'completion', pages, stopped: first, completedWhole: true }),
        );
    } finally {
        w.close();
    }
}
// A selected story's sections carry a page table of the pages they hold, each exact.
{
    const source = await fs.readFile('examples/publishing-stories.litryn', 'utf8');
    const w = new EditorWorker(executable, [
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
            (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
        ),
    ]);
    try {
        assert.equal((await w.request(1, 1, 0, 0, Buffer.from(source))).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        const story = Buffer.alloc(8 + 'article'.length);
        story.writeBigUInt64BE(1n);
        story.write('article', 8, 'ascii');
        const shown = await w.request(23, 1, 0, 1, story);
        assert.equal(shown.renderStatus, 0);
        const parts = sections(shown.sections);
        const pages = (parts.body.toString().match(/<section data-page=/g) || []).length;
        assert(pages >= 1);
        assert.equal(parts.pageTable.readBigUInt64BE(0), BigInt(pages));
        for (let i = 0; i < pages; i++) assert.equal(parts.pageTable.readUInt32BE(20 + 40 * i), 1);
        console.log(JSON.stringify({ case: 'selected story', pages, pageTable: true }));
    } finally {
        w.close();
    }
}
// Letters typed at the end of every paragraph: the page after a paragraph that ends its page reads
// that paragraph's end, so it is not the last one's, yet all its lines but the first are, and are
// referred to. Such a letter sends about what one in the next paragraph sends; verify, whose units
// are compared by their bytes, proves the same lines.
{
    const count = 45;
    const texts = Array.from({ length: count }, (_, i) => variedParagraph(i));
    const frames = Array.from({ length: 8 }, (_, i) => `column-${i}`);
    const head =
        '\\style(basic, font-family: "Tinos", font-size: 12pt, language: "en-us", align: justify)\n\\document(style: basic)\n';
    const noted = texts.map((text, i) =>
        text.replace('. ', `\\footnote{Note ${i} says where this came from.}. `),
    );
    const cases = {
        text: [texts, documentSource(texts.join('\n\n'))],
        frames: [
            texts,
            `${head}\\story(tale, through: [${frames.join(', ')}]){${texts.join('\n\n')}}\n${frames
                .map(
                    (frame, i) =>
                        `\\page(p${i}, width: 6in, height: 9in){\\frame(${frame}, x: 1in, y: 1in, width: 4in, height: 7in)}\n`,
                )
                .join('')}`,
        ],
        notes: [noted, documentSource(noted.join('\n\n'))],
    };
    for (const [name, [paragraphs, source]] of Object.entries(cases))
        for (const reuse of ['on', 'verify']) {
            // The worker reads its control from the environment it is started in.
            const control = process.env.LITRYN_PUBLICATION_REUSE;
            process.env.LITRYN_PUBLICATION_REUSE = reuse;
            const w = new EditorWorker(executable, [
                'Tinos',
                ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
                    (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
                ),
            ]);
            if (control === undefined) delete process.env.LITRYN_PUBLICATION_REUSE;
            else process.env.LITRYN_PUBLICATION_REUSE = control;
            try {
                assert.equal((await w.request(1, 1, 0, 0, Buffer.from(source))).status, 0);
                assert.equal((await w.request(8, 1, 1, 1)).status, 0);
                w.viewport = 4;
                assert.equal((await w.request(19, 1, 0, 1)).renderStatus, 0);
                const sent = [];
                let revision = 1,
                    typed = 0,
                    end = 0;
                for (const text of paragraphs) {
                    end = source.indexOf(text, end) + text.length;
                    for (let key = 0; key < 2; ++key, ++typed) {
                        const at = Buffer.byteLength(source.slice(0, end)) + typed;
                        const change = encodeChanges([{ from: at, to: at, text: 'i' }]);
                        const edit = await w.request(2, 1, 2 + typed, revision, change, 1);
                        assert.equal(edit.status, 0);
                        revision = Number(edit.revision);
                        const reply = await w.request(19, 1, 0, revision);
                        assert.equal(reply.renderStatus, 0);
                        if (key)
                            sent.push(
                                reply.sectionUnits.filter((u) => !u.referenced && u.kind === 2)
                                    .length,
                            );
                    }
                }
                for (let i = 0; i + 1 < count; ++i)
                    assert(
                        sent[i] <= sent[i + 1] + 6,
                        `${name}, ${reuse}: a letter ending paragraph ${i + 1} sent ${sent[i]} packet units, of ${sent}`,
                    );
                console.log(JSON.stringify({ case: `letters at ends, ${name}, ${reuse}`, sent }));
            } finally {
                w.close();
            }
        }
}
