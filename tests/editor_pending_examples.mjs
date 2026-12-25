// Pending pages against whole ones (PUBLISHING "Pending pages"), over every example: one session
// states a viewport that moves, so it leaves pages pending, completes them in part and then whole;
// another, sent the same edits, never stops. Each answer has the whole session's status and page
// count, each exact page its paint, and a completion's pages their packet bytes too.
//
// node tests/editor_pending_examples.mjs WORKER [NAME...]
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { OP } from '../apps/editor/host/protocol_constants.mjs';
import { pageStates, sections } from '../apps/editor/host/sections.mjs';
import { openFilesPayload } from '../apps/editor/host/session.mjs';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';

const [executable, ...only] = process.argv.slice(2);
const EXAMPLES = 'examples';
const VIEWPORTS = [
    [0, 1],
    [1, 2],
    [0, 2],
    [2, 4],
];
const TYPED = ['Z', '\n\n', ' zz'];
const EDITS = 4;
// A capacity fixture; litryn.publication_locality holds the same at its size.
const CAPACITY = new Set(['editor-prose-100.litryn']);

const worker = () =>
    new EditorWorker(executable, [
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
            (face) => `dependencies/fonts/tinos/Tinos-${face}.ttf`,
        ),
        'dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf',
    ]);
const word = (n) => {
    const bytes = Buffer.alloc(8);
    bytes.writeBigUInt64BE(BigInt(n));
    return bytes;
};

// The files a document's quoted names reach, each at its path from the document's folder.
function filesOf(folder, source, found = new Map()) {
    for (const [, name] of source.matchAll(/"([\w./-]+\.\w+)"/g)) {
        const file = path.join(folder, name);
        if (found.has(name) || name.split('/').includes('..') || !fs.existsSync(file)) continue;
        const bytes = fs.readFileSync(file);
        found.set(name, bytes);
        if (name.endsWith('.litryn')) filesOf(folder, bytes.toString(), found);
    }
    return found;
}

// A page's paint, its graphics' sources (ordinals over the publication, so a pending page's are not
// counted) numbered from the page's first, in what its frames paint too.
function paintOf(section) {
    const sources = new Map(),
        own = (_, head, source) => {
            if (!sources.has(source)) sources.set(source, sources.size);
            return head + sources.get(source);
        };
    return section
        .replace(/(data-(?:graphic|image)="1 )(\d+)/g, own)
        .replace(/ data-frame-paints="[^"]*"/, (pairs) => pairs.replace(/(:)(\d+)/g, own));
}

// A reply's pages: each one's state, its paint, and its units' bytes in the packet.
function pagesOf(reply) {
    const part = sections(reply.sections),
        body = part.body.toString('latin1'),
        states = pageStates(part.pageTable),
        count = states.length;
    const starts = [...body.matchAll(/<section data-page="\d+"/g)].map((m) => m.index);
    assert.equal(starts.length, count, 'a section for each page of the table');
    const field = (i) => Number(part.packet.readBigUInt64LE(8 + i * 8));
    assert.equal(field(7), count, 'the packet has the page table’s pages');
    // After the packet's 152-byte head the components, 16 bytes each, then each page's head and
    // its lines' units (OUTPUT, publication packet): a head holds its lines and runs, its bindings,
    // 48 bytes a run, a run's line count and an entry a line, which counts its line's records.
    const framed = field(15) === 1,
        entry = (framed ? 40 : 0) + 68;
    const pages = [];
    let at = 152 + 16 * field(10);
    for (let i = 0; i < count; ++i) {
        const lines = part.packet.readUInt32LE(at + 64),
            runs = part.packet.readUInt32LE(at + 68),
            entries = at + 120 + 52 * runs;
        let length = 120 + 52 * runs + lines * entry;
        for (let k = 0; k < lines; ++k) {
            const [regions, contributors, cells, bends] = [52, 56, 60, 64].map((o) =>
                part.packet.readUInt32LE(entries + k * entry + (framed ? 40 : 0) + o),
            );
            length += regions * 52 + contributors * 4 + cells * 56 + bends * 64;
        }
        pages.push({
            state: states[i],
            paint: paintOf(body.slice(starts[i], starts[i + 1] ?? body.length)),
            units: part.packet.subarray(at, at + length),
        });
        at += length;
    }
    assert.equal(at, part.packet.length, 'the pages’ units end the packet');
    return pages;
}

// How the stopped session's pages differ from the whole session's, the first `first` and those in
// view exact, or null.
function difference(stopped, whole, complete, first = 0, view = [0, 0]) {
    if (stopped.length !== whole.length) return `${stopped.length} pages for ${whole.length}`;
    for (const [i, page] of stopped.entries()) {
        if (!(page.state & 1)) {
            if (complete || i < first || (i >= view[0] && i < view[1]))
                return `page ${i + 1} is pending`;
            continue;
        }
        if (page.paint !== whole[i].paint) return `page ${i + 1} is painted otherwise`;
        if (complete && !page.units.equals(whole[i].units)) return `page ${i + 1}’s packet differs`;
    }
    return null;
}

async function sweep(name) {
    const bytes = fs.readFileSync(path.join(EXAMPLES, name)),
        source = bytes.toString(),
        files = [...filesOf(path.dirname(path.join(EXAMPLES, name)), source)].map(
            ([file, held]) => ({ path: file, bytes: held.toString('base64') }),
        );
    const stopped = worker(),
        whole = worker(),
        both = [stopped, whole];
    let revision = 1,
        sequence = 2,
        pending = 0,
        turn = name.length;
    // The same answer from both, the stopped session's `ask`ed for.
    const compare = async (what, ask, complete = false, first = 0) => {
        const [a, b] = [await ask(), await whole.request(OP.prepare_sections, 1, 0, revision)];
        assert.equal(a.renderStatus, b.renderStatus, `${name}: ${what}: render status`);
        if (b.renderStatus || !b.sections) return null;
        const pages = [pagesOf(a), pagesOf(b)];
        assert.equal(
            difference(...pages, complete, first, stopped.viewport),
            null,
            `${name}: ${what}`,
        );
        pending += pages[0].filter((page) => !(page.state & 1)).length;
        return pages;
    };
    const prepare = () => stopped.request(OP.prepare_sections, 1, 0, revision);
    const complete = (pages) => stopped.request(OP.complete, 1, 0, revision, word(pages));
    const edit = async (from, to, text, to_ = both) => {
        for (const w of to_) {
            const reply = await w.request(
                OP.source_edit,
                1,
                sequence,
                revision,
                encodeChanges([{ from, to, text }]),
                1,
            );
            assert.equal(reply.status, 0, `${name}: the edit is taken`);
            assert.equal(Number(reply.revision), revision + 1);
        }
        ++sequence;
        ++revision;
    };
    try {
        for (const w of both) {
            const open = files.length ? OP.open_with_files : OP.open;
            const payload = files.length ? openFilesPayload(bytes, files) : bytes;
            assert.equal((await w.request(open, 1, 0, 0, payload)).status, 0, `${name}: opens`);
            assert.equal((await w.request(OP.trust, 1, 1, 1)).status, 0);
        }
        stopped.viewport = VIEWPORTS[0];
        const opened = await compare('open', prepare);
        assert(opened, `${name}: renders`);
        const places = [...source.matchAll(/[a-z] [a-z]/g)].map((m) => m.index + 1);
        for (let e = 0; e < EDITS && places.length; ++e) {
            // Spread over the source, the last near its end.
            const at = places[Math.ceil(((e + 1) * places.length) / EDITS) - 1],
                text = TYPED[(turn + e) % TYPED.length];
            stopped.viewport = VIEWPORTS[(turn + e) % VIEWPORTS.length];
            await edit(at, at, text);
            await compare(`edit ${e + 1}`, prepare);
            stopped.viewport = VIEWPORTS[(turn + e + 1) % VIEWPORTS.length];
            await compare(`edit ${e + 1}, scrolled`, prepare);
            if (e % 2) {
                const first = 1 + e;
                await compare(`edit ${e + 1}, part completed`, () => complete(first), false, first);
                await compare(`edit ${e + 1}, completed`, () => complete(0), true);
            }
            await edit(at, at + text.length, '');
            await compare(`edit ${e + 1} taken back`, prepare);
        }
        const last = await compare('completed', () => complete(0), true);
        return { pending, pages: last?.[0].length ?? 0, last };
    } finally {
        for (const w of both) w.close();
    }
}

const names = fs
    .readdirSync(EXAMPLES, { recursive: true })
    .filter((name) => name.endsWith('.litryn') && !CAPACITY.has(name))
    .sort();
const asked = only.length ? names.filter((name) => only.includes(name)) : names;
assert(asked.length, 'no such example');
let next = 0,
    pending = 0,
    stops = 0,
    control = null;
const run = async () => {
    while (next < asked.length) {
        const name = asked[next++];
        const found = await sweep(name);
        pending += found.pending;
        stops += found.pending > 0;
        if (!control && found.pages > 1) control = found.last;
    }
};
await Promise.all([run(), run()]);

// The comparison sees one changed byte of an exact page's paint and, completed, of its units, a
// page left pending and a page missing.
if (control) {
    const [stopped, whole] = control;
    const altered = (change) => stopped.map((page, i) => (i === 1 ? { ...page, ...change } : page));
    const units = Buffer.from(stopped[1].units);
    units[units.length - 1] ^= 1;
    assert.equal(difference(stopped, whole, true), null);
    for (const [pages, complete] of [
        [altered({ paint: stopped[1].paint.replace('<svg', '<svG') }), false],
        [altered({ units }), true],
        [altered({ state: 0 }), true],
        [stopped.slice(1), false],
    ])
        assert.notEqual(difference(pages, whole, complete), null, 'a difference is seen');
    const left = altered({ state: 0, paint: '' });
    assert.equal(difference(left, whole, false, 1), null);
    assert.notEqual(difference(left, whole, false, 2), null, 'a page asked for is seen pending');
    assert.notEqual(difference(left, whole, false, 0, [1, 2]), null, 'a page in view is too');
}
assert(only.length || (control && stops >= 30), `only ${stops} examples left pages pending`);
console.log(
    `PASS pending pages over ${asked.length} examples: ${stops} left pages pending, ${pending} ` +
        'page states, each exact page and each completion a whole session’s',
);
