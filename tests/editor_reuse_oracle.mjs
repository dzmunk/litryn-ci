// Plan reuse is unobservable: the same open and edits with reuse off and on paint and inspect
// the same bytes. The snapshot section differs only by the reuse counters it reports.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { pageStates, sections } from '../apps/editor/host/sections.mjs';

const worker = path.resolve(process.argv[2]);
const fonts = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
);
const examples = ['examples/continuation.litryn', 'examples/editor-typography.litryn'];

// What a response's publication took from the last one (native_presentation.h `page_reuse`), and
// how many pages it has.
function reused(r) {
    const { snapshot, pageTable } = sections(Buffer.from(r.sections));
    const [, total, matched, records, lines, cells, , pieces] = JSON.parse(
        snapshot.toString(),
    ).pageReuse;
    return { total, matched, records, lines, cells, pieces, pages: pageStates(pageTable).length };
}

// The bytes of some of a response's units, and of those of them that arrived with it: the host
// marks the units it copied from the last response.
const weighed = (units) => ({
    bytes: units.reduce((n, u) => n + u.bytes.length, 0),
    arrived: units.filter((u) => !u.referenced).reduce((n, u) => n + u.bytes.length, 0),
});

async function render(file, reuse) {
    const previous = process.env.LITRYN_NATIVE_PLAN_REUSE;
    process.env.LITRYN_NATIVE_PLAN_REUSE = reuse;
    const w = new EditorWorker(worker, ['Tinos', ...fonts]);
    if (previous === undefined) delete process.env.LITRYN_NATIVE_PLAN_REUSE;
    else process.env.LITRYN_NATIVE_PLAN_REUSE = previous;
    try {
        const source = await fs.readFile(file);
        let r = await w.request(1, 1, 0, 0, source);
        r = await w.request(8, 1, 1, 1);
        r = await w.request(19, 1, 0, 1);
        assert.equal(r.status, 0);
        // Three edits inside paragraphs, the last one long enough to change line counts.
        const text = source.toString('latin1');
        const spots = [0.6, 0.3, 0.6].map(
            (f) => text.indexOf('. ', Math.floor(text.length * f)) + 2,
        );
        let revision = 1;
        for (let k = 0; k < spots.length; k++) {
            assert(spots[k] > 1, 'a sentence end to edit at');
            const insert =
                k === 2
                    ? 'A longer inserted sentence that runs on and changes how many lines this paragraph takes. '
                    : 'x';
            r = await w.request(
                2,
                1,
                2 + k,
                revision,
                encodeChanges([{ from: spots[k], to: spots[k], text: insert }]),
                1,
            );
            assert.equal(r.status, 0);
            revision++;
            r = await w.request(19, 1, 0, revision);
            assert.equal(r.status, 0);
        }
        // A letter replaced by another of the same length keeps every break position: only a key
        // that holds the paragraph's text tells the paragraphs apart.
        const edited = Buffer.from(r.source, 'base64').toString('latin1');
        const word = edited.slice(spots[1] + 4).search(/[a-z]{4}/) + spots[1] + 4;
        const letter = edited[word + 1] === 'w' ? 'm' : 'w';
        r = await w.request(
            2,
            1,
            9,
            revision,
            encodeChanges([{ from: word + 1, to: word + 2, text: letter }]),
            1,
        );
        assert.equal(r.status, 0);
        revision++;
        r = await w.request(19, 1, 0, revision);
        assert.equal(r.status, 0);
        assert(r.sections, `${file}: the last render produced no sections`);
        return sections(Buffer.from(r.sections));
    } finally {
        w.close?.();
    }
}

for (const file of examples) {
    const off = await render(file, 'off');
    const on = await render(file, 'on');
    assert(off.body.equals(on.body), `${file}: painted body differs with plan reuse`);
    assert(off.packet.equals(on.packet), `${file}: inspection packet differs with plan reuse`);
}
console.log(
    'PASS plan reuse is unobservable: edits with reuse off and on give equal body and packet bytes',
);

// Page signatures: after an edit inside one paragraph the other pages of its story match its last
// display, every match checked field by field (verify refuses any that differs); without plan
// reuse no paragraph has an identity and nothing matches.
async function pages(file, plans) {
    const saved = [process.env.LITRYN_NATIVE_PLAN_REUSE, process.env.LITRYN_PUBLICATION_REUSE];
    process.env.LITRYN_NATIVE_PLAN_REUSE = plans;
    process.env.LITRYN_PUBLICATION_REUSE = 'verify';
    const w = new EditorWorker(worker, ['Tinos', ...fonts]);
    for (const [name, value] of [
        ['LITRYN_NATIVE_PLAN_REUSE', saved[0]],
        ['LITRYN_PUBLICATION_REUSE', saved[1]],
    ]) {
        if (value === undefined) delete process.env[name];
        else process.env[name] = value;
    }
    try {
        const source = await fs.readFile(file);
        assert.equal((await w.request(1, 1, 0, 0, source)).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        assert.equal((await w.request(19, 1, 0, 1)).status, 0);
        const text = source.toString('latin1');
        const at = text.indexOf('. ', Math.floor(text.length / 2)) + 2;
        assert(at > 1, `${file}: a sentence end to edit at`);
        // A digit, then another of the same advance in its place: the second edit keeps every
        // line's metrics, so only the paragraph's identity tells its page from the last one.
        const counts = [];
        for (const [k, change] of [
            { from: at, to: at, text: '1' },
            { from: at, to: at + 1, text: '2' },
        ].entries()) {
            const edited = await w.request(2, 1, 2 + k, 1 + k, encodeChanges([change]), 1);
            assert.equal(edited.status, 0);
            const r = await w.request(19, 1, 0, 2 + k);
            assert.equal(r.status, 0, `${file}: verified render`);
            assert(r.sections, `${file}: a matched page whose records differ refuses the render`);
            counts.push(reused(r));
        }
        return counts;
    } finally {
        w.close?.();
    }
}

for (const file of ['examples/editor-prose-100.litryn', 'examples/continuation.litryn']) {
    for (const { total, matched, records } of await pages(file, 'on')) {
        assert(
            total > 2 && matched >= total - 2 && matched < total,
            `${file}: ${matched}/${total}`,
        );
        // Their regions and cells come from the last capture too, verified against a cold one.
        assert.equal(records, matched, `${file}: ${records} of ${matched} with their records`);
    }
    // Without plan reuse no story is retained either, so every story's pages count.
    for (const { matched } of await pages(file, 'off')) assert.equal(matched, 0, `${file}: cold`);
}
console.log('PASS unchanged pages match their last display and capture, each match verified');

// Moved lines: an insertion long enough to push lines onto later pages changes every later page,
// yet each of their lines is the same plan's line. Those lines take their records from the last
// display, translated to where they now stand, each render checked against a cold one by verify.
const phrase = 'and an inserted phrase long enough to need a whole line of its own here ';
async function moved(file, plans, inserted = phrase, place = 1 / 3) {
    const saved = [process.env.LITRYN_NATIVE_PLAN_REUSE, process.env.LITRYN_PUBLICATION_REUSE];
    process.env.LITRYN_NATIVE_PLAN_REUSE = plans;
    process.env.LITRYN_PUBLICATION_REUSE = 'verify';
    const w = new EditorWorker(worker, ['Tinos', ...fonts]);
    for (const [name, value] of [
        ['LITRYN_NATIVE_PLAN_REUSE', saved[0]],
        ['LITRYN_PUBLICATION_REUSE', saved[1]],
    ]) {
        if (value === undefined) delete process.env[name];
        else process.env[name] = value;
    }
    try {
        const source = await fs.readFile(file);
        assert.equal((await w.request(1, 1, 0, 0, source)).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        assert.equal((await w.request(19, 1, 0, 1)).status, 0);
        const text = source.toString('latin1');
        const at = text.indexOf('. ', Math.floor(text.length * place)) + 2;
        assert(at > 1, `${file}: a sentence end to edit at`);
        const counts = [];
        for (const [k, change] of [
            { from: at, to: at, text: inserted },
            { from: at, to: at + inserted.length, text: '' },
        ].entries()) {
            const edited = await w.request(2, 1, 2 + k, 1 + k, encodeChanges([change]), 1);
            assert.equal(edited.status, 0);
            const r = await w.request(19, 1, 0, 2 + k);
            assert.equal(r.status, 0, `${file}: verified render`);
            assert.equal(r.renderStatus, 0, `${file}: edit ${k} verified against a cold render`);
            assert(r.sections, `${file}: a moved line whose records differ refuses the render`);
            counts.push({
                ...reused(r),
                // The packet's units after its bindings and components.
                packet: weighed(r.sectionUnits.filter((u) => u.kind === 2).slice(2)),
                snapshot: weighed(r.sectionUnits.filter((u) => u.kind === 3)),
            });
        }
        return counts;
    } finally {
        w.close?.();
    }
}

// Three lines' worth: a page a widow ended a line early takes one line in, its later pages unmoved.
const lines3 = phrase.repeat(3);
for (const file of ['examples/editor-prose-100.litryn', 'examples/continuation.litryn']) {
    for (const { total, matched, lines, cells, pieces, packet } of await moved(
        file,
        'on',
        lines3,
    )) {
        assert(
            matched < total - 1,
            `${file}: the insertion changes later pages (${matched}/${total})`,
        );
        assert(lines > 0, `${file}: lines on changed pages come from the last display`);
        // Their editing cells too, when their items are that line's moved.
        assert(cells > 0 && cells <= lines, `${file}: ${cells} of ${lines} lines' cells passed`);
        // And their pieces of their pages' semantic signatures, unread.
        assert(pieces > 0, `${file}: ${pieces} lines' semantic pieces taken`);
        // Their packet units are the last publication's, referred to: only the changed pages'
        // heads and the edited paragraph's lines arrive.
        const { arrived, bytes } = packet;
        console.log(`${file}: ${arrived} of ${bytes} packet bytes arrived`);
        assert(arrived * 5 < bytes, `${file}: ${arrived} of ${bytes} packet bytes arrived`);
    }
    for (const { lines, cells, pieces } of await moved(file, 'off', lines3)) {
        assert.equal(lines, 0, `${file}: cold`);
        assert.equal(cells, 0, `${file}: cold cells`);
        assert.equal(pieces, 0, `${file}: cold pieces`);
    }
}
console.log(
    'PASS lines moved to other places take their records and cells from the last capture, verified',
);

// Typing inside one long justified paragraph composes it again under a new plan, so its lines'
// signatures match nothing; yet every line before the edit, and after it once the breaks meet
// the last ones, is built with exactly the records taking its last line would give. Those lines
// match it, and their regions and cells pass on; each render is checked against a cold one.
async function typed(plans) {
    const words = [
        'harbour',
        'mending',
        'quiet',
        'sorting',
        'gulls',
        'against',
        'boats',
        'already',
        'rocked',
        'composition',
        'measure',
        'grey',
        'water',
        'before',
        'wooden',
        'interpretation',
    ];
    const body = Array.from({ length: 420 }, (_, i) => words[(i * 7 + (i >> 4)) % words.length]);
    body[210] = 'zqinside';
    const source = Buffer.from(
        '\\style(body, font-family: "Tinos", font-size: 10pt, align: justify, hyphenate: true)\n' +
            '\\document(style: body)\n' +
            '\\paginate(text, width: 6in, height: 9in, margin: 1in){\n' +
            `${body.join(' ')}.\n\nA short paragraph after.\n}\n`,
    );
    const saved = [process.env.LITRYN_NATIVE_PLAN_REUSE, process.env.LITRYN_PUBLICATION_REUSE];
    process.env.LITRYN_NATIVE_PLAN_REUSE = plans;
    process.env.LITRYN_PUBLICATION_REUSE = 'verify';
    const w = new EditorWorker(worker, ['Tinos', ...fonts]);
    for (const [name, value] of [
        ['LITRYN_NATIVE_PLAN_REUSE', saved[0]],
        ['LITRYN_PUBLICATION_REUSE', saved[1]],
    ]) {
        if (value === undefined) delete process.env[name];
        else process.env[name] = value;
    }
    try {
        assert.equal((await w.request(1, 1, 0, 0, source)).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        assert.equal((await w.request(19, 1, 0, 1)).status, 0);
        const at = source.indexOf('zqinside') + 'zqinside'.length;
        const counts = [];
        for (let k = 0; k < 3; ++k) {
            const change = encodeChanges([{ from: at, to: at, text: 'x' }]);
            assert.equal((await w.request(2, 1, 2 + k, 1 + k, change, 1)).status, 0);
            const r = await w.request(19, 1, 0, 2 + k);
            assert.equal(r.status, 0, 'verified render');
            assert.equal(r.renderStatus, 0, `typing ${k} verified against a cold render`);
            counts.push(reused(r));
        }
        return counts;
    } finally {
        w.close?.();
    }
}
for (const { total, lines, cells } of await typed('on')) {
    assert(total > 1, `the paragraph spans pages (${total})`);
    assert(lines > 20 && cells > 20 && cells <= lines, `${cells} of ${lines} lines' cells passed`);
}
for (const { cells } of await typed('off')) assert.equal(cells, 0, 'cold cells');
console.log(
    "PASS typing inside a long paragraph passes its unchanged lines' records and cells, verified",
);

// The same when the insertion adds pages and its removal takes them away: the composition at the
// last page counts is discarded, and the one accepted takes its moved lines from the last
// publication's capture, so their packet units are still referred to. So are those of the pages
// before the edit, whose lines stand where they stood: most of the text's with an edit near its
// end.
const pages20 = (phrase.repeat(3) + '\n\n').repeat(20);
for (const file of ['examples/editor-prose-100.litryn', 'examples/continuation.litryn'])
    for (const place of [1 / 3, 0.8]) {
        const [added, removed] = await moved(file, 'on', pages20, place);
        const at = `${file} at ${place.toFixed(1)}`;
        assert(
            added.pages > removed.pages,
            `${at}: the insertion adds pages (${removed.pages} to ${added.pages})`,
        );
        if (place < 0.5)
            assert(
                added.lines > 0 && removed.lines > 0,
                `${at}: moved lines come from the last display`,
            );
        // The inserted paragraphs' lines are new and arrive; of the rest, about the changed pages'
        // heads.
        const whole = removed.packet.bytes;
        const other = added.packet.arrived - (added.packet.bytes - whole);
        const back = removed.packet.arrived;
        console.log(
            `${at}: ${other} of ${whole} other packet bytes arrived adding pages, ${back} removing`,
        );
        assert(other * 5 < whole, `${at}: ${other} of ${whole} bytes arrived adding pages`);
        assert(back * 5 < whole, `${at}: ${back} of ${whole} bytes arrived removing pages`);
    }
console.log(
    'PASS lines moved by an edit that adds pages, and those before it, keep their packet units, verified',
);

// A paragraph inserted shifts every later snapshot unit: the worker still finds each equal one
// (by content between the common prefix and suffix), so only the changed paragraphs' arrive.
for (const file of ['examples/editor-prose-100.litryn', 'examples/continuation.litryn']) {
    for (const { snapshot } of await moved(file, 'on', '\n\nA paragraph of its own.\n\n')) {
        const { arrived, bytes } = snapshot;
        console.log(`${file}: ${arrived} of ${bytes} snapshot bytes arrived`);
        assert(arrived * 5 < bytes, `${file}: snapshot units resent`);
    }
}
console.log('PASS a paragraph inserted or removed resends only the changed snapshot units');

// A page added and removed: the stories' last results still supply proven pages when the page
// count changes, and the retained units still stand for the unchanged pages, so the pages before
// the edit are matched, not composed cold. Each render is checked against a cold one by verify.
async function paged(file) {
    const saved = process.env.LITRYN_PUBLICATION_REUSE;
    process.env.LITRYN_PUBLICATION_REUSE = 'verify';
    const w = new EditorWorker(worker, ['Tinos', ...fonts]);
    if (saved === undefined) delete process.env.LITRYN_PUBLICATION_REUSE;
    else process.env.LITRYN_PUBLICATION_REUSE = saved;
    try {
        const source = await fs.readFile(file);
        assert.equal((await w.request(1, 1, 0, 0, source)).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        let r = await w.request(19, 1, 0, 1);
        const before = reused(r).pages;
        const text = source.toString('latin1');
        // The last sentence end of the paginated text.
        const at = text.lastIndexOf('. ', text.indexOf('\n}', text.indexOf('\\paginate('))) + 2;
        assert(at > 1, `${file}: a sentence end to edit at`);
        // Short paragraphs, each within the paragraph search's allowance.
        const block = (
            'and an inserted phrase long enough to need a whole line of its own here '.repeat(3) +
            '\n\n'
        ).repeat(20);
        const counts = [];
        for (const [k, change] of [
            { from: at, to: at, text: block },
            { from: at, to: at + block.length, text: '' },
        ].entries()) {
            const edited = await w.request(2, 1, 2 + k, 1 + k, encodeChanges([change]), 1);
            assert.equal(edited.status, 0);
            r = await w.request(19, 1, 0, 2 + k);
            assert.equal(r.status, 0);
            assert.equal(r.renderStatus, 0, `${file}: edit ${k} verified against a cold render`);
            counts.push(reused(r));
        }
        return [before, ...counts];
    } finally {
        w.close?.();
    }
}

for (const file of ['examples/editor-prose-100.litryn', 'examples/continuation.litryn']) {
    const [before, added, removed] = await paged(file);
    const more = added.pages - before;
    assert(more > 0, `${file}: the insertion adds pages (${before} to ${added.pages})`);
    // Of the edited text's pages, the one edited, those added and what stood after them are laid
    // out anew.
    assert(
        added.matched >= added.total - more - 3,
        `${file}: ${added.matched} of ${added.total} pages matched after ${more} were added`,
    );
    assert.equal(removed.pages, before, `${file}: the removal restores the page count`);
    assert(
        removed.matched >= removed.total - 4,
        `${file}: ${removed.matched} of ${removed.total} pages matched after pages were removed`,
    );
}
console.log('PASS edits that change the page count keep matching the unchanged pages, verified');

// Kept records: unchanged paragraphs keep their itemization chunk, their view records, their
// shaping signature and their lines' protrusion from the last render. Under verify each is checked
// against a cold one, through a split, a join, a sentence deleted and restored, and a style value
// changed and changed back (contexts change, chunks do not).
async function kept(file) {
    const saved = process.env.LITRYN_PUBLICATION_REUSE;
    process.env.LITRYN_PUBLICATION_REUSE = 'verify';
    const w = new EditorWorker(worker, ['Tinos', ...fonts]);
    if (saved === undefined) delete process.env.LITRYN_PUBLICATION_REUSE;
    else process.env.LITRYN_PUBLICATION_REUSE = saved;
    try {
        const source = await fs.readFile(file);
        assert.equal((await w.request(1, 1, 0, 0, source)).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        let r = await w.request(19, 1, 0, 1);
        assert.equal(r.renderStatus, 0, `${file}: cold render`);
        const text = source.toString('latin1');
        // The first sentence end of the paginated text.
        const at = text.indexOf('. ', text.indexOf('\\paginate(')) + 2;
        const end = text.indexOf('. ', at) + 2;
        // A style's two-digit size: changed, then restored to its own digits.
        const sized = /font-size: ?\d\dpt/.exec(text);
        const size = sized ? sized.index + sized[0].length - 4 : -1,
            digits = sized ? text.slice(size, size + 2) : '';
        assert(at > 1 && end > at + 2, `${file}: places to edit`);
        const edits = [
            [{ from: at, to: at, text: '\n\n' }],
            [{ from: at, to: at + 2, text: '' }],
            [{ from: at, to: end, text: '' }],
            [{ from: at, to: at, text: text.slice(at, end) }],
            // A file that sets no two-digit size takes only the text edits.
            ...(size > 10
                ? [
                      [{ from: size, to: size + 2, text: digits === '13' ? '14' : '13' }],
                      [{ from: size, to: size + 2, text: digits }],
                  ]
                : []),
        ];
        let revision = 1;
        for (const [k, change] of edits.entries()) {
            const edited = await w.request(2, 1, 2 + k, revision, encodeChanges(change), 1);
            assert.equal(edited.status, 0);
            revision = edited.revision;
            r = await w.request(19, 1, 0, revision);
            assert.equal(r.status, 0);
            assert.equal(r.renderStatus, 0, `${file}: edit ${k} verified against a cold render`);
            assert(r.sections, `${file}: edit ${k} rendered`);
        }
    } finally {
        w.close?.();
    }
}

for (const file of ['examples/paragraph-typography.litryn', 'examples/editor-prose-100.litryn']) {
    await kept(file);
}
console.log('PASS kept chunks, view records, signatures and protrusion agree with cold, verified');

// Every bundled example: a keystroke's pages paint the records their displays keep, by reference;
// verify paints the same publication cold with every record copied into one view
// (litryn_text_svg_limits.copy_records) and refuses any byte that differs.
async function referred(file) {
    const saved = process.env.LITRYN_PUBLICATION_REUSE;
    process.env.LITRYN_PUBLICATION_REUSE = 'verify';
    const w = new EditorWorker(worker, ['Tinos', ...fonts]);
    if (saved === undefined) delete process.env.LITRYN_PUBLICATION_REUSE;
    else process.env.LITRYN_PUBLICATION_REUSE = saved;
    try {
        const source = await fs.readFile(file);
        assert.equal((await w.request(1, 1, 0, 0, source)).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        let r = await w.request(19, 1, 0, 1);
        if (r.renderStatus !== 0) return false; /* Nothing painted to compare. */
        const text = source.toString('latin1');
        const paginate = text.indexOf('\\paginate(');
        const at = paginate < 0 ? -1 : text.indexOf('. ', paginate) + 2;
        if (at < 2) return false;
        let revision = 1;
        for (const [k, change] of [
            [{ from: at, to: at, text: 'x' }],
            [{ from: at, to: at + 1, text: '\n\n' }],
        ].entries()) {
            const edited = await w.request(2, 1, 2 + k, revision, encodeChanges(change), 1);
            assert.equal(edited.status, 0);
            revision = edited.revision;
            r = await w.request(19, 1, 0, revision);
            assert.equal(r.status, 0);
            assert.equal(r.renderStatus, 0, `${file}: edit ${k} paints as the copied records do`);
        }
        return true;
    } finally {
        w.close?.();
    }
}

let compared = 0;
for (const name of (await fs.readdir('examples')).filter((f) => f.endsWith('.litryn')).sort()) {
    compared += await referred(path.join('examples', name));
}
assert(compared > 40, `${compared} examples compared`);
console.log(`PASS ${compared} examples paint their kept records as the copied ones, verified`);
