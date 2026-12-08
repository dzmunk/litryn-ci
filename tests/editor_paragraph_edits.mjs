// The paragraph-local fast path (PUBLISHING "The paragraph-local edit"): typing one
// character into a plain paragraph whose lines keep their count and extents takes the edit as
// that paragraph's, its composition composing that paragraph alone, and its render is the full
// build's. Under LITRYN_PUBLICATION_REUSE=verify
// every taken stage is checked against its full computation; LITRYN_PARAGRAPH_EDITS=full and the
// cold route paint, inspect and snapshot the same bytes. An edit the proof cannot take names why.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { sections } from '../apps/editor/host/sections.mjs';

const worker = path.resolve(process.argv[2]);
const fonts = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
);
// litryn_paragraph_edit_outcome, in order.
const OUTCOMES = [
    'none',
    'taken',
    'paragraphs',
    'records',
    'contexts',
    'content',
    'lines',
    'placement',
];
// litryn_paragraph_splice, in order: how the story's composition took the edit, after them.
const SPLICES = ['none', 'taken', 'store', 'flow', 'placement'];
// litryn_paragraph_stage, in order: the stages that took the rest of the story, after them.
const STAGES = ['targets', 'pages', 'display', 'realization', 'view', 'faces'];

function start(environment) {
    const saved = Object.keys(environment).map((name) => [name, process.env[name]]);
    Object.assign(process.env, environment);
    const w = new EditorWorker(worker, ['Tinos', ...fonts]);
    for (const [name, value] of saved)
        if (value === undefined) delete process.env[name];
        else process.env[name] = value;
    return w;
}

// The snapshot's facts: everything but the diagnostic counters, which differ by design.
function facts(snapshot) {
    const data = JSON.parse(snapshot.toString());
    for (const name of ['planReuse', 'storyReuse', 'pageReuse', 'paragraphEdits', 'optimizerCpu'])
        delete data[name];
    return JSON.stringify(data);
}

// Opens `source`, then applies each edit and renders: per render, how the story took its edit
// and the sections it published.
async function typed(source, edits, environment) {
    const w = start(environment);
    try {
        assert.equal((await w.request(1, 1, 0, 0, source)).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        assert.equal((await w.request(19, 1, 0, 1)).status, 0);
        const renders = [];
        for (const [k, change] of edits.entries()) {
            const edited = await w.request(2, 1, 2 + k, 1 + k, encodeChanges([change]), 1);
            assert.equal(edited.status, 0, `edit ${k}`);
            const r = await w.request(19, 1, 0, 2 + k);
            assert.equal(r.status, 0, `render ${k}`);
            const s = sections(Buffer.from(r.sections));
            const counts = JSON.parse(s.snapshot.toString()).paragraphEdits.slice(1);
            assert.equal(r.renderStatus ?? 0, 0, `render ${k} verified`);
            renders.push({
                // The plain units (header, section tags, the snapshot's frame) that arrived.
                plain: r.sectionUnits
                    .filter((u) => u.kind === 0 && !u.referenced && u.end > u.start)
                    .map((u) => Buffer.from(u.bytes).subarray(0, 40).toString()),
                outcome: OUTCOMES.filter((_, i) => counts[i]).join(','),
                composed: SPLICES.filter((_, i) => counts[OUTCOMES.length + i]).join(','),
                stages: STAGES.filter((_, i) => counts[OUTCOMES.length + SPLICES.length + i]).join(
                    ',',
                ),
                body: s.body,
                packet: s.packet,
                facts: facts(s.snapshot),
            });
        }
        return renders;
    } finally {
        w.close?.();
    }
}

async function compare(label, source, edits, expected, composed, stages) {
    const verify = await typed(source, edits, { LITRYN_PUBLICATION_REUSE: 'verify' });
    const full = await typed(source, edits, {
        LITRYN_PUBLICATION_REUSE: 'verify',
        LITRYN_PARAGRAPH_EDITS: 'full',
    });
    const cold = await typed(source, edits, { LITRYN_PUBLICATION_REUSE: 'off' });
    assert.deepEqual(
        verify.map((r) => r.outcome),
        expected,
        `${label}: how each edit was taken`,
    );
    assert.deepEqual(
        verify.map((r) => r.composed),
        composed,
        `${label}: how each edit's composition was taken`,
    );
    assert.deepEqual(
        verify.map((r) => r.stages),
        stages,
        `${label}: which stages took the rest of the story`,
    );
    // A taken edit sends of the plain units only its page's section tag, if that changed, and the
    // snapshot's frame around its chunks: every other page's tag is the last one's.
    for (const [k, r] of verify.entries())
        if (r.outcome === 'taken')
            assert(
                r.plain.filter((t) => t.startsWith('</section>')).length <= 1 &&
                    r.plain.length <= 3,
                `${label}: edit ${k} sends only its page's plain units: ${r.plain}`,
            );
    for (const r of full) assert.equal(r.outcome, 'none', `${label}: the control takes none`);
    for (const r of full) assert.equal(r.stages, '', `${label}: the control's stages take none`);
    for (const r of full) assert.equal(r.composed, 'none', `${label}: the control splices none`);
    for (const r of cold) assert.equal(r.outcome, 'none', `${label}: the cold route takes none`);
    for (const [k, r] of verify.entries())
        for (const other of [full[k], cold[k]]) {
            assert(r.body.equals(other.body), `${label}: edit ${k} paints the full build's body`);
            assert(r.packet.equals(other.packet), `${label}: edit ${k} inspects as the full build`);
            assert.equal(r.facts, other.facts, `${label}: edit ${k} snapshots as the full build`);
        }
}

// Plain paragraphs on several pages, each its own length: a letter typed mid-paragraph, a space
// (a word more), a second space beside it and that space deleted (the paragraph's bytes change and
// its plan inputs and lines do not, so its page is taken whole), then the first space deleted;
// then a paragraph break, which the full build takes,
// verifying every editing answer the taken edits kept (the paragraph's Text under a new token).
// The paragraph's nodes, made again in the shape they had, keep their handles, so every edit's
// realization and evaluated view take the last ones but for that paragraph.
const words = ['harbour', 'quiet', 'sorting', 'gulls', 'boats', 'rocked', 'grey', 'water'];
const paragraph = (n) =>
    Array.from({ length: 50 + n }, (_, i) => words[(i * 3 + n) % words.length]).join(' ') + '.';
const prose = Buffer.from(
    '\\style(body, font-family: "Tinos", font-size: 10pt)\n' +
        '\\document(style: body)\n' +
        '\\paginate(text, width: 5in, height: 7in, margin: 1in){\n' +
        Array.from({ length: 40 }, (_, n) => paragraph(n)).join('\n\n') +
        '\n}\n',
);
const middle = prose.indexOf(paragraph(20)) + 30;
const early = prose.indexOf(paragraph(10)) + 30;
await compare(
    'plain prose',
    prose,
    [
        { from: middle, to: middle, text: 'x' },
        { from: middle + 1, to: middle + 1, text: ' ' },
        { from: middle + 2, to: middle + 2, text: ' ' },
        { from: middle + 2, to: middle + 3, text: '' },
        { from: middle + 1, to: middle + 2, text: '' },
        { from: early, to: early, text: '\n\n' },
    ],
    ['taken', 'taken', 'taken', 'taken', 'taken', 'paragraphs'],
    ['taken', 'taken', 'taken', 'taken', 'taken', 'none'],
    [
        'targets,pages,display,realization,view,faces',
        'targets,pages,display,realization,view,faces',
        'targets,pages,display,realization,view,faces',
        'targets,pages,display,realization,view,faces',
        'targets,pages,display,realization,view,faces',
        'faces',
    ],
);
// A paragraph break changes the story's paragraphs; a long insertion its paragraph's lines, though
// its realization and evaluated view still take the last ones but for that paragraph. Each keeps
// the face selection, as does an accented letter Tinos holds; a letter typed after it does not,
// since a character across its edge could have changed (only an ASCII byte before an edit, and the
// start of a character after it, keep the release fallback's marks).
await compare(
    'refused',
    prose,
    [
        { from: middle, to: middle, text: '\n\n' },
        {
            from: early,
            to: early,
            text: ' and a phrase long enough to need lines of its own'.repeat(3),
        },
        { from: middle, to: middle, text: 'é' },
        // Offsets count UTF-16 units: one past the accented letter.
        { from: middle + 1, to: middle + 1, text: 'x' },
    ],
    ['paragraphs', 'lines', 'taken', 'taken'],
    ['none', 'placement', 'taken', 'taken'],
    [
        'faces',
        'realization,view,faces',
        'targets,pages,display,realization,view,faces',
        'targets,pages,display,realization,view',
    ],
);
// A letter replaced in each of many paragraphs in turn, under verify, which builds every taken
// stage again in full and refuses a difference: each layout takes the lines before and after its
// paragraph from the last one by reference, which held them from the ones before it, until there
// are too many such ranges and the records are copied into one.
const short = (n) =>
    Array.from({ length: 14 + (n % 5) }, (_, i) => words[(i * 3 + n) % words.length]).join(' ') +
    '.';
const many = Buffer.from(
    '\\style(body, font-family: "Tinos", font-size: 10pt)\n' +
        '\\document(style: body)\n' +
        '\\paginate(text, width: 5in, height: 7in, margin: 1in){\n' +
        Array.from({ length: 72 }, (_, n) => short(n)).join('\n\n') +
        '\n}\n',
);
const starts = [];
for (let at = many.indexOf('{\n') + 2, n = 0; n < 72; ++n) {
    starts.push(at);
    at = many.indexOf('\n\n', at) + 2;
}
const replaced = await typed(
    many,
    starts.map((at) => ({ from: at + 20, to: at + 21, text: 'x' })),
    { LITRYN_PUBLICATION_REUSE: 'verify' },
);
for (const [k, r] of replaced.entries()) {
    assert.deepEqual([r.outcome, r.composed], ['taken', 'taken'], `many paragraphs: edit ${k}`);
    // Each its paragraph's first: made again in its shape, it keeps its nodes' handles.
    assert(
        r.stages.endsWith('realization,view,faces'),
        `many paragraphs: edit ${k} takes the realization`,
    );
}
console.log(
    'PASS a paragraph-local edit renders as the full build, verified, and refusals name why',
);

// The bundled example's justified prose, whose paragraphs repeat: typed into in its middle, the
// lines around the edit are built as taking equal lines elsewhere would build them.
const example = await fs.readFile('examples/editor-prose-100.litryn');
const text = example.toString('latin1');
const at = text.indexOf('. ', Math.floor(text.length / 2)) + 2;
assert(at > 1, 'a sentence end to type at');
await compare(
    'examples/editor-prose-100.litryn',
    example,
    [
        { from: at, to: at, text: 'x' },
        { from: at, to: at + 1, text: '' },
    ],
    ['taken', 'taken'],
    ['taken', 'taken'],
    [
        'targets,pages,display,realization,view,faces',
        'targets,pages,display,realization,view,faces',
    ],
);
console.log("PASS typing into a bundled example takes the edit as its paragraph's");
