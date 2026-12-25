// Retained packet bytes are let go after each response and made again from the publication's
// records when a response writes them literally (litryn_native_publication_release_units; the
// session test released_units_restored writes whole outputs). Three workers take the same requests:
// the default, which releases; LITRYN_RETAINED_BYTES=keep, the same-build control that keeps them;
// and LITRYN_PUBLICATION_REUSE=verify, which makes every released unit again and compares it with
// the bytes retained at the time, refusing the next render on a difference. A retained unit stands
// for one by proof alone, never by comparing bytes, so every render's sections, and how many of
// their bytes were references, are equal across the three: through
// reused pages, pages added and removed, pending pages completed, and a selected story's sections
// between the stream's. A command's lost response, replayed after one more edit and its render,
// carries the receipt first sent and the session's state now: a render is never replayed, and a
// render of an older revision is refused.
import assert from 'node:assert/strict';
import path from 'node:path';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { OP } from '../apps/editor/host/protocol_constants.mjs';
import { documentSource, variedParagraph } from './editor_prose_fixtures.mjs';

const executable = path.resolve(process.argv[2]);
const fonts = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
);

function start(environment) {
    const saved = Object.keys(environment).map((name) => [name, process.env[name]]);
    Object.assign(process.env, environment);
    const w = new EditorWorker(executable, ['Tinos', ...fonts]);
    for (const [name, value] of saved)
        if (value === undefined) delete process.env[name];
        else process.env[name] = value;
    return w;
}

// A reply as the host reads it, without the receive times.
function reply(r) {
    const { timing, ...rest } = r;
    return JSON.stringify(rest, (_, v) =>
        typeof v === 'bigint'
            ? `${v}n`
            : v && v.type === 'Buffer'
              ? Buffer.from(v.data).toString('base64')
              : v,
    );
}

// What a reply measures (time and memory), and the session's state it reports, not its receipt.
const MEASURED = new Set(['commandCpuUs', 'liveBytes', 'peakBytes']);
const STATE = new Set([
    'revision',
    'content',
    'cursor',
    'steps',
    'highWater',
    'units',
    'source',
    'projection',
]);

const body = Array.from({ length: 40 }, (_, i) => variedParagraph(i)).join('\n\n');
const source = Buffer.from(documentSource(body));
const middle = source.indexOf(variedParagraph(20));
const early = source.indexOf(variedParagraph(3));
const added = `\n\n${Array.from({ length: 12 }, (_, i) => variedParagraph(i + 1)).join('\n\n')}`;
const select = Buffer.concat([Buffer.from([0, 0, 0, 0, 0, 0, 0, 1]), Buffer.from('text')]);

const workers = [{}, { LITRYN_RETAINED_BYTES: 'keep' }, { LITRYN_PUBLICATION_REUSE: 'verify' }].map(
    start,
);
try {
    // Each step on every worker: its replies, which must agree.
    const all = async (label, step) => {
        const out = [];
        for (const w of workers) out.push(await step(w));
        for (const [k, r] of out.entries()) {
            assert.equal(r.status, 0, `${label}: worker ${k}`);
            if ('renderStatus' in r) assert.equal(r.renderStatus, 0, `${label}: worker ${k}`);
        }
        return out;
    };
    const rendered = async (label, step) => {
        const out = await all(label, step);
        const sections = out.map((r) => Buffer.from(r.sections));
        assert(sections[0].length > 0, label);
        for (let k = 1; k < out.length; ++k) {
            assert(sections[k].equals(sections[0]), `${label}: sections of worker ${k}`);
            assert.equal(out[k].sectionReusedBytes, out[0].sectionReusedBytes, label);
        }
        return out[0];
    };
    let revision = 1;
    let sequence = 2;
    await all('open', (w) => w.request(OP.open, 1, 0, 0, source));
    await all('trust', (w) => w.request(OP.trust, 1, 1, 1));
    const first = await rendered('first render', (w) => w.request(OP.prepare_sections, 1, 0, 1));
    const edit = async (label, change) => {
        const out = await all(label, (w) =>
            w.request(OP.source_edit, 1, sequence, revision, encodeChanges([change]), 1),
        );
        ++sequence;
        ++revision;
        const r = await rendered(`${label} render`, (w) =>
            w.request(OP.prepare_sections, 1, 0, revision),
        );
        return { edited: out, rendered: r };
    };
    // Typing: most pages and lines are the last render's units, referred to.
    const typed = await edit('typing', { from: middle, to: middle, text: 'x' });
    assert(typed.rendered.sectionReusedBytes > 0, 'a typed render refers to retained units');
    const lostSequence = sequence;
    const lost = await edit('typing again', { from: middle + 1, to: middle + 1, text: 'y' });
    // Pages added before the rest, then removed: every later page's units move.
    const grown = await edit('pages added', { from: early, to: early, text: added });
    const pages = (r) =>
        (
            Buffer.from(r.sections)
                .toString('latin1')
                .match(/data-page="/g) ?? []
        ).length;
    assert(pages(grown.rendered) > pages(first), 'added text adds pages');
    await edit('pages removed', { from: early, to: early + Buffer.byteLength(added), text: '' });
    // The lost response of `typing again`, replayed after one more edit and its render.
    const more = await edit('one more', { from: middle + 2, to: middle + 2, text: 'z' });
    const replayed = await all('replay', (w) =>
        w.request(
            OP.source_edit,
            1,
            lostSequence,
            lostSequence - 1,
            encodeChanges([{ from: middle + 1, to: middle + 1, text: 'y' }]),
            1,
        ),
    );
    for (const [k, r] of replayed.entries()) {
        assert(r.replayed, `replay on worker ${k}`);
        // Its receipt is the one first sent; the state it reports is the session's now, as the
        // last edit's reply gave it (EDITOR_APP "Operations").
        const again = JSON.parse(reply(r)),
            sent = JSON.parse(reply(lost.edited[k])),
            now = JSON.parse(reply(more.edited[k]));
        for (const key of Object.keys(sent)) {
            if (MEASURED.has(key)) continue;
            const expected = STATE.has(key) ? now[key] : key === 'replayed' ? true : sent[key];
            assert.deepEqual(again[key], expected, `replay of worker ${k}: ${key}`);
        }
    }
    // Pages left pending, then completed: their units are the last whole publication's.
    for (const w of workers) w.viewport = [0, 1];
    await edit('pending pages', { from: middle, to: middle, text: 'w' });
    for (const w of workers) w.viewport = [0, 0];
    await rendered('completed', (w) => w.request(OP.complete, 1, 0, revision, Buffer.alloc(8)));
    // A selected story's sections are its own publication's, whole; the stream goes on after it.
    await rendered('selected story', (w) => w.request(OP.prepare_story, 1, 0, revision, select));
    await edit('after the selected story', { from: middle, to: middle, text: 'v' });
    const stale = await workers[0].request(OP.prepare_sections, 1, 0, revision - 1);
    assert.notEqual(stale.status, 0, 'a render of an older revision is refused');
    assert.equal(stale.sections, null);
    console.log(JSON.stringify({ case: 'retained bytes', renders: 9, replayExact: true }));
} finally {
    for (const w of workers) w.close();
}
