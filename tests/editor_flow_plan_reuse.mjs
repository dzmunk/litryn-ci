// Continuing-flow selected-plan reuse against the same build with reuse off. The
// report's sizing and final passes each retain their own previous generation and consult
// each other's on a miss, so the opening's final pass replays what sizing searched and
// unchanged paragraphs reuse plans after a small edit, while every published packet,
// SVG, layout fact and logical search admission equals cold recomputation.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { canonicalSvg } from './native_svg_oracle.mjs';
import { packetOracle } from './native_packet_oracle.mjs';
const executable = path.resolve(process.argv[2]);
const fonts = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
);
const source = fs.readFileSync('tests/fixtures/flow/uniform-report.litryn', 'utf8');
const paragraphs = 86;
const snapshot = (r) =>
    JSON.parse(r.html.match(/<script[^>]*id="snapshot"[^>]*>([^]*?)<\/script>/)[1]);
const number = (n) => {
    const b = Buffer.alloc(8);
    b.writeBigUInt64BE(BigInt(n));
    return b;
};
const spawn = () =>
    ['off', 'on'].map((mode) => {
        const prior = process.env.LITRYN_NATIVE_PLAN_REUSE;
        process.env.LITRYN_NATIVE_PLAN_REUSE = mode;
        const w = new EditorWorker(executable, ['Tinos', ...fonts]);
        if (prior === undefined) delete process.env.LITRYN_NATIVE_PLAN_REUSE;
        else process.env.LITRYN_NATIVE_PLAN_REUSE = prior;
        return w;
    });
let workers = spawn();
let revision = 1,
    sequence = 1,
    current = source;
async function compare(label, minimumHits) {
    const rs = [];
    for (const w of workers) {
        const r = await w.request(6, 1, 0, revision);
        assert.equal(r.renderStatus, 0, label);
        assert.equal(r.projection, current);
        assert.equal(r.flow.outcome, 'ready');
        const facts = await w.request(44, 1, 0, revision, number(r.publication));
        rs.push({ ...r, facts: facts.facts });
    }
    assert.deepEqual(packetOracle(snapshot(rs[0]).native), packetOracle(snapshot(rs[1]).native));
    assert.deepEqual(canonicalSvg(rs[0].html), canonicalSvg(rs[1].html));
    assert.equal(rs[0].facts, rs[1].facts, 'Layout facts equal cold recomputation');
    assert.deepEqual({ ...rs[0].flow, passes: 0 }, { ...rs[1].flow, passes: 0 });
    const reuse = snapshot(rs[1]).planReuse;
    assert.deepEqual(snapshot(rs[0]).planReuse.slice(1), [0, 0, 0, 0, 0, 0]);
    const [, captured, retained] = snapshot(rs[1]).storyReuse;
    assert.equal(captured + retained, 1);
    assert.deepEqual(snapshot(rs[0]).storyReuse.slice(1), [1, 0], 'Cache off retains nothing');
    if (retained) {
        // Nothing in the story changed, so it composed nothing and no plan was asked for.
        assert.equal(reuse[1] + reuse[2], 0);
        console.log(JSON.stringify({ label, revision, retained }));
        return;
    }
    // Every paragraph is asked for at least once; a widow's cut or a keep's move asks its group
    // again, where it now stands.
    assert(reuse[1] + reuse[2] >= paragraphs, `${label}: ${reuse[1] + reuse[2]} asked`);
    assert(reuse[2] <= paragraphs - minimumHits + 1, `${label}: ${reuse[2]} misses`);
    assert(reuse[3] < 8 * 1024 * 1024, 'Compact exact keys stay below the store cap');
    assert(reuse[1] >= minimumHits, `${label}: ${reuse[1]} hits`);
    console.log(JSON.stringify({ label, revision, reuse, lines: rs[1].usage.lines }));
}
async function change(label, from, to, text, minimumHits) {
    for (const w of workers) {
        const r = await w.request(
            2,
            1,
            sequence + 1,
            revision,
            encodeChanges([{ from, to, text }]),
            1,
        );
        assert.equal(r.status, 0);
        assert(r.committed);
    }
    sequence++;
    revision++;
    current = current.slice(0, from) + text + current.slice(to);
    await compare(label, minimumHits);
}
async function undo(label, previous, minimumHits) {
    for (const w of workers)
        assert.equal((await w.request(4, 1, sequence + 1, revision)).status, 0);
    sequence++;
    revision++;
    current = previous;
    await compare(label, minimumHits);
}
const prose = (paragraph) => {
    let at = current.indexOf('\n\n') + 2;
    for (let i = 0; i < paragraph; i++) at = current.indexOf('\n\n', at) + 2;
    return current.indexOf(' ', at) + 1;
};
try {
    assert(/^[\x00-\x7f]*$/.test(source), 'String offsets are byte offsets');
    for (const w of workers) {
        assert.equal((await w.request(1, 1, 0, 0, Buffer.from(source))).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
    }
    // The final pass finds every paragraph in the sizing pass's store.
    await compare('cold', paragraphs);
    await compare('same-revision', 0);
    for (const paragraph of [0, 43, 85]) {
        const at = prose(paragraph);
        // One inserted letter keeps the line count: only the edited paragraph misses.
        await change('letter-' + paragraph, at, at, 'x', paragraphs - 1);
        await undo('undo-' + paragraph, source, paragraphs - 1);
    }
    // A new line moves every later paragraph's incoming cursor. In one measure their breaks do
    // not depend on it: they reuse their plans, placed again, and only the edited one misses.
    const at = prose(25);
    const words = ' with enough inserted words to lengthen this paragraph by a whole line';
    await change('line-added', at, at, words, paragraphs - 1);
    await undo('line-removed', source, paragraphs - 1);

    // Stories: an edit in the first moves every later story's bytes. Those stay retained, and what
    // they publish, source offsets included, equals evaluating and capturing them cold.
    const stories = ['one', 'two', 'three']
        .map(
            (id) =>
                `\\paginate(${id}){${Array.from({ length: 20 }, (_, i) => `The ${id} story has a paragraph ${i} that wraps across its generated pages.`).join('\n\n')}}\n`,
        )
        .join('');
    const publish = async () => {
        const out = [];
        for (const w of workers) {
            const r = await w.request(6, 1, 0, revision);
            assert.equal(r.renderStatus, 0);
            const facts = await w.request(44, 1, 0, revision, number(r.publication));
            out.push({ r, facts: facts.facts, data: snapshot(r) });
        }
        return out;
    };
    const held = (data) => {
        const copy = JSON.parse(JSON.stringify(data));
        for (const name of [
            'planReuse',
            'shapeReuse',
            'storyReuse',
            'pageReuse',
            'paragraphEdits',
            'optimizerCpu',
        ])
            delete copy[name];
        return JSON.stringify(copy).replace(/"evaluation":\d+/g, '"evaluation":0');
    };
    const equal = (label, [off, on], retained) => {
        assert.deepEqual(on.data.storyReuse.slice(1), [3 - retained, retained], label);
        assert.equal(off.data.storyReuse[2], 0, label);
        assert.deepEqual(packetOracle(off.data.native), packetOracle(on.data.native), label);
        assert.deepEqual(canonicalSvg(off.r.html), canonicalSvg(on.r.html), label);
        assert.equal(off.facts, on.facts, label);
        assert.equal(held(off.data), held(on.data), label);
    };
    for (const w of workers) w.close();
    workers = spawn();
    for (const w of workers) {
        assert.equal((await w.request(1, 1, 0, 0, Buffer.from(stories))).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
    }
    revision = 1;
    sequence = 1;
    current = stories;
    equal('stories cold', await publish(), 0);
    for (const [label, needle, text, retained] of [
        ['first', 'The one', 'Edit ', 2],
        ['middle', 'The two', 'Edit ', 2],
        ['last', 'The three', 'Edit ', 2],
    ]) {
        const at = current.indexOf(needle);
        for (const w of workers) {
            const r = await w.request(
                2,
                1,
                sequence + 1,
                revision,
                encodeChanges([{ from: at, to: at, text }]),
                1,
            );
            assert(r.committed);
        }
        sequence++;
        revision++;
        current = current.slice(0, at) + text + current.slice(at);
        equal(label, await publish(), retained);
    }
} finally {
    for (const w of workers) w.close();
}
