// What the paragraph-edit journeys share (editor_paragraph_edits.mjs, editor_page_foot_edits.mjs):
// a worker opened on a source, the edits typed into it, and each render's account of how the
// story took its edit, compared with the full build's and the cold route's.
import assert from 'node:assert/strict';
import path from 'node:path';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { sections } from '../apps/editor/host/sections.mjs';
import { OP } from '../apps/editor/host/protocol_constants.mjs';

const worker = path.resolve(process.argv[2]);
const fonts = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
);
// litryn_paragraph_edit_outcome, in order.
const OUTCOMES = [
    'none',
    'taken',
    'rebuilt',
    'unmapped',
    'unchanged',
    'reads',
    'lines',
    'placement',
];
// litryn_paragraph_splice, in order: how the story's composition took the edit, after them.
const SPLICES = ['none', 'taken', 'store', 'flow', 'placement'];
// litryn_paragraph_stage, in order: the stages that took the rest of the story, after them; then
// the face selection taken, and the compile composing with the graph at the last counts alone
// (no minimum graph built).
const STAGES = [
    'targets',
    'pages',
    'display',
    'realization',
    'view',
    'semantics',
    'faces',
    'graph',
];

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
    for (const name of [
        'planReuse',
        'shapeReuse',
        'storyReuse',
        'pageReuse',
        'paragraphEdits',
        'optimizerCpu',
    ])
        delete data[name];
    return JSON.stringify(data);
}

const pagesIn = (body) => body.toString().split('<section data-page=').length - 1;

// Opens `source`, then applies each edit and renders: per render, how the story took its edit
// and the sections it published.
export async function typed(source, edits, environment) {
    const w = start(environment);
    try {
        assert.equal((await w.request(1, 1, 0, 0, source)).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        const opened = await w.request(19, 1, 0, 1);
        assert.equal(opened.status, 0);
        let pages = pagesIn(sections(Buffer.from(opened.sections)).body);
        const renders = [];
        for (const [k, change] of edits.entries()) {
            const edited = await w.request(2, 1, 2 + k, 1 + k, encodeChanges([change]), 1);
            assert.equal(edited.status, 0, `edit ${k}`);
            const r = await w.request(19, 1, 0, 2 + k);
            assert.equal(r.status, 0, `render ${k}`);
            const s = sections(Buffer.from(r.sections));
            const snapshot = JSON.parse(s.snapshot.toString());
            const publication = Buffer.alloc(8);
            publication.writeBigUInt64BE(BigInt(r.publication));
            // What the publication answers for the text, mappings and contexts its sections leave.
            const answer = await w.request(OP.inspection, 1, 0, 2 + k, publication);
            assert.equal(answer.status, 0, `inspection ${k}`);
            const counts = snapshot.paragraphEdits.slice(1);
            assert.equal(r.renderStatus ?? 0, 0, `render ${k} verified`);
            const before = pages;
            pages = pagesIn(s.body);
            renders.push({
                pagesStand: pages === before,
                // The plain units (header, section tags, the snapshot's frame) that arrived.
                plain: r.sectionUnits
                    .filter((u) => u.kind === 0 && !u.referenced && u.end > u.start)
                    .map((u) => Buffer.from(u.bytes).subarray(0, 40).toString()),
                outcome: OUTCOMES.filter((_, i) => counts[i]).join(','),
                composed: SPLICES.filter((_, i) => counts[OUTCOMES.length + i]).join(','),
                stages: STAGES.filter((_, i) => counts[OUTCOMES.length + SPLICES.length + i]).join(
                    ',',
                ),
                pageReuse: snapshot.pageReuse,
                body: s.body,
                packet: s.packet,
                facts: facts(s.snapshot),
                inspection: answer.json,
            });
        }
        return renders;
    } finally {
        w.close?.();
    }
}

export async function compare(label, source, edits, expected, composed, stages) {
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
    // snapshot's frame around its units (before the edit targets, and between them and the stories'
    // components): every other page's tag is the last one's, unless a page more or fewer numbers
    // them again.
    for (const [k, r] of verify.entries())
        if (r.outcome === 'taken' && r.pagesStand)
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
            assert.equal(
                r.inspection,
                other.inspection,
                `${label}: edit ${k} answers for its text as the full build`,
            );
        }
}
