// Two fresh native workers give identical publication identities. A page rebuilt from sections is
// compared with the complete file byte for byte, and its snapshot, which leaves out what only an
// inspection reads, with what its publication answers for that.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import {
    pageStates,
    sections,
    shell,
    fullPublication,
    verifySections,
} from '../apps/editor/host/sections.mjs';
import { documentSource, fixtures, variedParagraph } from './editor_prose_fixtures.mjs';
import { archive } from './editor_archive_fixture.mjs';
import { pageUnit, snapshotRows } from './native_packet_oracle.mjs';
import { LIMIT, OP } from '../apps/editor/host/protocol_constants.mjs';
const executable = process.argv[2];
// The part of these checks to run (ctest runs each apart, in parallel; with none named, as the
// acceptance suites run it, every part in turn): the identities of whole and
// sectioned publications, the pages left pending, and the letters at paragraph ends with reuse in
// every document and under verify in each document apart, verify making every publication again.
const parts = [
    'identity',
    'pending',
    'letters-on',
    'letters-text-verify',
    'letters-frames-verify',
    'letters-notes-verify',
];
const part = process.argv[3];
// `--parts` and the parts the build runs: they are these, each once.
if (part === '--parts') {
    assert.deepEqual(process.argv.slice(4), parts);
    console.log(`PASS the build runs every part of the sections checks: ${parts.join(', ')}`);
    process.exit(0);
}
if (part !== undefined && !parts.includes(part))
    throw Error(`Name a part to run: ${parts.join(', ')}`);
const wanted = (name) => part === undefined || name === part;
const SNAPSHOT = /<script type="application\/json" id="snapshot">([\s\S]*?)<\/script>/;
// What a publication answers for the parts its sections leave out of its snapshot.
function inspection(w, publication, revision = 1) {
    const payload = Buffer.alloc(8);
    payload.writeBigUInt64BE(BigInt(publication));
    return w.request(OP.inspection, 1, 0, revision, payload);
}
async function assertSameFile(w, update, full) {
    const template = shell(full.html);
    verifySections(update.sections, template);
    const rebuilt = fullPublication(update.sections, template);
    assert.equal(rebuilt.replace(SNAPSHOT, ''), full.html.replace(SNAPSHOT, ''));
    const reply = await inspection(w, update.publication, update.revision);
    assert.equal(reply.status, 0);
    const head = JSON.parse(rebuilt.match(SNAPSHOT)[1]),
        told = JSON.parse(reply.json);
    const stories = head.stories.map((story, i) => ({ ...story, ...told.stories[i] }));
    assert.deepEqual({ ...head, ...told, stories }, JSON.parse(full.html.match(SNAPSHOT)[1]));
}
// A forwarded input inserted before another and before a second story: every row after it stands
// further on, and the second story's are sent as they were held.
const forwarded = {
    name: 'forwarded inputs and empty gaps',
    source:
        '\\command(identity, takes: inline){return doc.forward(body)}\n' +
        "\\command(gap, takes: inline){return doc.content{'A', doc.forward(body), 'B'}}\n" +
        '\\paginate(first){\\identity{Prior}\n\n\\identity{Fixed input}}\n' +
        '\\paginate(second){\\identity{Stable words}\n\n\\gap{}}\n',
};
async function rowsStandFurther(workers, before) {
    const at = forwarded.source.indexOf('\\identity{Prior}');
    assert(at > 0);
    const change = encodeChanges([{ from: at, to: at, text: '\\identity{Inserted}\n\n' }]);
    for (const w of workers) {
        const typed = await w.request(OP.source_edit, 1, 2, 1, change, 1);
        assert.equal(typed.status, 0);
        assert.equal(typed.revision, '2');
    }
    const full = await workers[0].request(OP.prepare, 1, 0, 2);
    const update = await workers[1].request(OP.prepare_sections, 1, 0, 2);
    assert.equal(full.renderStatus, 0);
    assert.equal(update.renderStatus, 0);
    await assertSameFile(workers[1], update, full);
    const after = JSON.parse(full.html.match(SNAPSHOT)[1]),
        was = snapshotRows(before),
        now = snapshotRows(after),
        inserted = 'Inserted'.length;
    assert.deepEqual(now.targets, [
        [0, inserted],
        ...was.targets.map(([start, length], i) => [
            start + (i < before.stories[0].targets ? inserted : 0),
            length,
        ]),
    ]);
    assert.equal(now.components, was.components + 1);
    assert.deepEqual(after.native.edits.slice(-1 - after.stories[1].rows), [
        ...before.native.edits.slice(-1 - before.stories[1].rows),
    ]);
    const held = update.sectionUnits.filter(
        (u) => u.kind === 3 && u.referenced && Buffer.from(u.bytes).toString().startsWith('[12,'),
    );
    assert(held.length, 'the second story kept its row');
}
if (wanted('identity')) {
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
}
const rows = [
    ...fixtures().filter(
        (r) =>
            /prose-(1|100)(-tracking)?$/.test(r.name) ||
            ['english-book', 'danish-original', 'mixed-authority-control'].includes(r.name),
    ),
    archive,
    forwarded,
    // A document with no story: its pages carry the publication's identity as any other's.
    {
        name: 'story-less page',
        source: '\\page(p, width: 3in, height: 2in){\\rectangle(x: 1in, y: 0.5in, width: 1in, height: 1in, fill: (r: 200, g: 40, b: 20))}\n',
        sha256: null,
    },
];
if (wanted('identity')) {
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
            await assertSameFile(workers[1], update, full);
            const parts = sections(update.sections);
            const data = JSON.parse(full.html.match(SNAPSHOT)[1]);
            assert.deepEqual(parts.packet, Buffer.from(data.native.packet, 'base64'));
            // Each page names the resources the inspection packet does, which the preview checks
            // before installing it (app/native_geometry.js); the publication is named once, by the
            // snapshot, so a page kept from the last publication keeps its bytes.
            const pages = [
                ...full.html.matchAll(/<section data-page="\d+" data-resource="(\d+)"/g),
            ];
            assert(pages.length > 0, row.name);
            assert(!full.html.includes('data-publication'), row.name);
            for (const page of pages)
                assert.equal(page[1], String(data.native.resources), row.name);
            assert.equal(update.source, full.source);
            assert.equal(update.steps, full.steps);
            assert.equal(update.usage.totalOverflow, full.usage.totalOverflow);
            const retryFull = await workers[0].request(6, 1, 0, 1),
                retry = await workers[1].request(19, 1, 0, 1);
            await assertSameFile(workers[1], retry, retryFull);
            // Only the publication shown answers: the one it replaced, and one never made, do not.
            for (const other of [update.publication, BigInt(retry.publication) + 1n])
                assert.notEqual((await inspection(workers[1], other)).status, 0);
            assert.equal(retry.revision, '1');
            assert.equal(retry.steps, update.steps);
            assert.equal(retry.source, full.source);
            const stale = await workers[1].request(19, 1, 0, 2);
            assert.notEqual(stale.status, 0);
            assert.equal(stale.sections, null);
            if (row === forwarded) await rowsStandFurther(workers, data);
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
}
// A packet of any size: one story of 24,000 words in short paragraphs publishes whole, its
// inspection packet past 16,000,000 bytes.
if (wanted('identity')) {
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
        const data = JSON.parse(full.html.match(SNAPSHOT)[1]);
        const packet = Buffer.from(data.native.packet, 'base64');
        assert(packet.length > 16000000, `packet of ${packet.length} bytes`);
        console.log(JSON.stringify({ case: 'large packet', packetBytes: packet.length }));
    } finally {
        w.close();
    }
}
// Completing pages left pending (PUBLISHING "Pending pages"): with the viewport on the first page,
// a publication of a painted document leaves every later page pending in its page table; op 101
// `complete` makes those near the viewport exact when it states 1, a page its ask words name
// besides, and every page when it states 0. The next publication keeps those near the viewport
// alone. A completion of another revision, or without a statement, refuses.
if (wanted('pending')) {
    // Varied prose: in repeated prose, whose three-line paragraphs no page splits, every later
    // page stands as one before it did and is taken whole.
    const source = documentSource(
        Array.from({ length: 400 }, (_, i) => variedParagraph(i)).join('\n\n'),
    );
    const w = new EditorWorker(executable, [
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
            (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
        ),
    ]);
    const exact = (reply) => {
        return Array.from(pageStates(sections(reply.sections).pageTable), (state) => state & 1);
    };
    const state = (n) => {
        const b = Buffer.alloc(8);
        b.writeBigUInt64BE(BigInt(n));
        return b;
    };
    try {
        assert.equal((await w.request(1, 1, 0, 0, Buffer.from(source))).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        const whole = await w.request(19, 1, 0, 1);
        const pages = exact(whole).length;
        const near = 1 + LIMIT.near_pages;
        assert(pages > near + 2, `${pages} pages`);
        assert.deepEqual(exact(whole), Array(pages).fill(1));
        // An edit on the first page that moves every later line: its publication is exact
        // through the edit's and the caret's page, the viewport's being the first. (A page the
        // edit leaves as it stood would be taken whole, and exact.)
        const at = source.indexOf('Composition begins');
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
        w.viewport = [0, 1];
        const stopped = await w.request(19, 1, 0, revision);
        const first = exact(stopped).indexOf(0);
        assert(first >= 1 && first < near, `exact through ${first} of ${pages}`);
        assert.deepEqual(exact(stopped), [
            ...Array(first).fill(1),
            ...Array(pages - first).fill(0),
        ]);
        const batch = await w.request(101, 1, 0, revision, state(1));
        assert.equal(batch.renderStatus, 0);
        assert.deepEqual(exact(batch), [...Array(near).fill(1), ...Array(pages - near).fill(0)]);
        assert.notEqual(batch.publication, stopped.publication);
        // The last page asked for, as Go to page asks: exact besides the pages taken whole.
        w.ask = [pages - 1, pages];
        const asked = await w.request(101, 1, 0, revision, state(1));
        w.ask = [0, 0];
        assert.equal(asked.renderStatus, 0);
        assert.deepEqual(exact(asked), [...exact(batch).slice(0, pages - 1), 1]);
        const completed = await w.request(101, 1, 0, revision, state(0));
        assert.deepEqual(exact(completed), Array(pages).fill(1));
        const typed = encodeChanges([{ from: at, to: at, text: 'Z' }]);
        const next = Number((await w.request(2, 1, 3, revision, typed, 1)).revision);
        const kept = exact(await w.request(19, 1, 0, next));
        assert.equal(kept.lastIndexOf(1), near - 1, `${kept} kept of ${pages}`);
        for (const [stale, payload] of [
            [next + 1, state(0)],
            [next, Buffer.alloc(0)],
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
// Keys while pages are pending (PUBLISHING "Pending pages"): with the viewport on the first page, an
// edit there leaves later pages pending; two keys at the last page then each publish only what
// changed, referring to the units the last publication sent (a pending page's own packet unit,
// without runs, among them) rather than sending the sections whole; and after a completion a key is
// served.
if (wanted('pending')) {
    const row = rows.find((r) => r.name === 'varied-prose-100');
    const w = new EditorWorker(executable, [
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
            (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
        ),
    ]);
    let written = 0;
    w.child.stdout.on('data', (chunk) => (written += chunk.length));
    const pending = (reply) => {
        return pageStates(sections(reply.sections).pageTable).filter((state) => !(state & 1))
            .length;
    };
    try {
        assert.equal((await w.request(1, 1, 0, 0, Buffer.from(row.source))).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        assert.equal((await w.request(19, 1, 0, 1)).renderStatus, 0);
        let revision = 1,
            sequence = 2,
            source = row.source;
        const type = async (at, text) => {
            const typed = await w.request(
                2,
                1,
                sequence++,
                revision,
                encodeChanges([{ from: at, to: at, text }]),
                1,
            );
            assert.equal(typed.status, 0);
            revision = Number(typed.revision);
            source = source.slice(0, at) + text + source.slice(at);
            written = 0;
            const reply = await w.request(19, 1, 0, revision);
            assert.equal(reply.renderStatus, 0);
            return { reply, bytes: written };
        };
        w.viewport = [0, 1];
        const at = source.indexOf('Composition begins');
        const first = await type(
            at,
            'Words added here make the paragraph longer by more than two whole lines of its ' +
                'page, so that every later line moves down and each later page changes with it. ',
        );
        assert(pending(first.reply) > 0, 'later pages pending');
        const keys = [];
        for (let k = 0; k < 2; ++k) {
            const { reply, bytes } = await type(source.lastIndexOf('.'), 'Z');
            assert(pending(reply) > 0, 'pages stay pending');
            assert(bytes < reply.sections.length / 2, `${bytes} of ${reply.sections.length} sent`);
            keys.push([bytes, reply.sections.length]);
        }
        const stop = Buffer.alloc(8);
        assert.equal((await w.request(101, 1, 0, revision, stop)).renderStatus, 0);
        const after = await type(source.lastIndexOf('.'), 'Z');
        assert(after.bytes < after.reply.sections.length / 2);
        console.log(JSON.stringify({ case: 'keys while pending', keys }));
    } finally {
        w.close();
    }
}
// A selected story's sections carry a page table of the pages they hold, each exact.
if (wanted('pending')) {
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
        assert.deepEqual([...pageStates(parts.pageTable)], Array(pages).fill(1));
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
            if (!wanted(reuse === 'on' ? 'letters-on' : `letters-${name}-verify`)) continue;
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
                w.viewport = [0, 4];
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

// What a key sends with pages pending, as a count: typed far from the view (`first`) and where the
// view then is (`scroll`), in two bursts with a completion between, each burst's first key parting a
// paragraph. A key that makes no other page exact sends the units of the line it changed and what
// every publication sends anew, never a page that stands as it was, nor a pending page's own packet
// unit or a blank one's paint again; and every key's page is exact.
async function pendingBursts(mode, paragraphs) {
    const source = documentSource(
        Array.from({ length: paragraphs }, (_, i) => variedParagraph(i)).join('\n\n'),
    );
    const w = new EditorWorker(executable, [
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
            (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
        ),
    ]);
    const exact = (reply) => {
        return Array.from(pageStates(sections(reply.sections).pageTable)).flatMap((state, i) =>
            state & 1 ? [i] : [],
        );
    };
    // The pages whose own packet unit is sent.
    const pagesSent = (reply) => {
        const packet = reply.sectionUnits.filter((unit) => unit.kind === 2).slice(2);
        const sent = [];
        for (let at = 0, page = 0; at < packet.length; ++page) {
            if (!packet[at].referenced) sent.push(page);
            const { lines } = pageUnit(packet[at].bytes);
            at += lines.reduce((units, count) => units + 1 + count, 1);
        }
        return sent;
    };
    try {
        assert.equal((await w.request(1, 1, 0, 0, Buffer.from(source))).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        w.viewport = [0, 1];
        assert.equal((await w.request(19, 1, 0, 1)).renderStatus, 0);
        let revision = 1,
            at = source.indexOf(' ', source.length >> 1) + 1,
            edited = null,
            near = null;
        const steady = [];
        for (let key = 0, before = ''; key < 12; ++key) {
            const text = key % 6 ? 'Z' : '\n\n';
            if (mode === 'scroll') w.viewport = key % 6 > 1 ? near : [0, 1];
            const change = encodeChanges([{ from: at, to: at, text }]);
            const typed = await w.request(2, 1, 2 + key, revision, change, 1);
            assert.equal(typed.status, 0);
            revision = Number(typed.revision);
            at += text.length;
            const reply = await w.request(19, 1, 0, revision);
            assert.equal(reply.renderStatus, 0);
            const pages = exact(reply);
            // The pages the first key made exact past the view's, and the view about them.
            edited ??= pages.find((page) => page > 1);
            near ??= [edited - 1, pages.at(-1) + 1];
            assert(
                pages.includes(edited),
                `${mode}, key ${key + 1}: the edit's page is exact, of ${pages}`,
            );
            const sent = reply.sectionUnits.filter((unit) => !unit.referenced).length;
            if (pages.join() === before) {
                const targets = reply.sectionUnits.filter(
                    (u) => u.kind === 3 && u.referenced,
                ).length;
                assert(targets >= paragraphs - 1, `${mode}: only ${targets} snapshot units kept`);
                steady.push([sent, reply.sectionUnits.length]);
                const again = pagesSent(reply).filter((page) => !pages.includes(page));
                assert.deepEqual(
                    again,
                    [],
                    `${mode}, key ${key + 1}: pending pages' own units sent`,
                );
                // A blank page's paint is its empty svg alone, which it sent when it became blank.
                const blank = reply.sectionUnits.filter(
                    (unit) =>
                        !unit.referenced &&
                        /^<svg class="page"[^>]*><\/svg>$/.test(Buffer.from(unit.bytes).toString()),
                );
                assert.equal(blank.length, 0, `${mode}, key ${key + 1}: blank pages' paint sent`);
            }
            before = pages.join();
            if (key === 5) {
                const stop = Buffer.alloc(8);
                assert.equal((await w.request(101, 1, 0, revision, stop)).renderStatus, 0);
                before = '';
            }
        }
        assert(steady.length >= 6, `${mode}: ${steady.length} keys made no other page exact`);
        for (const [sent, units] of steady)
            assert(
                sent <= 40 && sent * 500 <= 40 * units,
                `${mode}: a key sent ${sent} of ${units} units`,
            );
        console.log(JSON.stringify({ case: `units sent a key, ${mode}`, paragraphs, steady }));
        return steady;
    } finally {
        w.close();
    }
}

if (wanted('pending')) {
    for (const mode of ['first', 'scroll']) {
        await pendingBursts(mode, 100);
        // Keep a large directory even when the update omits all inspection-only units.
        for (const [, units] of await pendingBursts(mode, 400))
            assert(units > 500, `${mode}: only ${units} units in the large directory`);
    }
}
// A key on the first page that brings a new last page: that page has no last picture, so it is
// pending and blank, and the key, the edit's splice still though its composition at the last page
// count was not kept, sends no more than the keys before it.
if (wanted('pending')) {
    const row = rows.find((r) => r.name === 'varied-prose-100');
    const w = new EditorWorker(executable, [
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
            (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
        ),
    ]);
    const states = (reply) => Array.from(pageStates(sections(reply.sections).pageTable));
    try {
        assert.equal((await w.request(1, 1, 0, 0, Buffer.from(row.source))).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        // Whole first, so that every page but a new one has a last picture.
        const first = await w.request(19, 1, 0, 1);
        const opened = states(first);
        const whole = first.sectionUnits.filter((unit) => !unit.referenced).length;
        assert(opened.every((state) => state & 1));
        w.viewport = [0, 1];
        let revision = 1,
            at = row.source.indexOf(' ', row.source.indexOf('\n\n') + 2) + 1,
            moved = 0;
        for (let key = 0; ; ++key) {
            assert(key < 60, 'no key brought a new last page');
            const change = encodeChanges([{ from: at, to: at, text: 'Z\n\n' }]);
            const typed = await w.request(2, 1, 2 + key, revision, change, 1);
            assert.equal(typed.status, 0);
            revision = Number(typed.revision);
            at += 3;
            const reply = await w.request(19, 1, 0, revision);
            assert.equal(reply.renderStatus, 0);
            const now = states(reply);
            const sent = reply.sectionUnits.filter((unit) => !unit.referenced).length;
            if (now.length > opened.length) {
                assert.equal(now.at(-1), 4, 'the new last page is pending and blank');
                assert(
                    key && sent <= moved,
                    `the key sent ${sent} units, the keys before it ${moved}, of ${whole}`,
                );
                console.log(
                    JSON.stringify({ case: 'units sent, a new last page', sent, moved, whole }),
                );
                break;
            }
            moved = Math.max(moved, sent);
        }
    } finally {
        w.close();
    }
}
