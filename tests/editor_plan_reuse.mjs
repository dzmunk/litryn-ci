// Same-build cache-off/current-owner replay oracle. Every mutation uses the
// ordinary native source journal. No benchmark value is an acceptance assertion.
import assert from 'node:assert/strict';
import path from 'node:path';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { fixtures } from './editor_prose_fixtures.mjs';
import { canonicalSvg } from './native_svg_oracle.mjs';
import { packetOracle } from './native_packet_oracle.mjs';
const executable = path.resolve(
    process.argv[2] || 'build-editor-prose-plans-native/litryn_editor_worker',
);
const fonts = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
);
const selected = fixtures().filter(
    (r) =>
        r.name.includes('prose-100') &&
        (!process.env.LITRYN_PROSE_CASE || r.name === process.env.LITRYN_PROSE_CASE),
);
assert(selected.length);
const snapshot = (r) =>
    JSON.parse(r.html.match(/<script[^>]*id="snapshot"[^>]*>([^]*?)<\/script>/)[1]);
for (const row of selected) {
    const workers = ['off', 'on'].map((mode) => {
        const prior = process.env.LITRYN_NATIVE_PLAN_REUSE;
        process.env.LITRYN_NATIVE_PLAN_REUSE = mode;
        const w = new EditorWorker(executable, ['--evaluate', 'Tinos', ...fonts]);
        if (prior === undefined) delete process.env.LITRYN_NATIVE_PLAN_REUSE;
        else process.env.LITRYN_NATIVE_PLAN_REUSE = prior;
        return w;
    });
    try {
        for (const w of workers) {
            assert.equal((await w.request(1, 1, 0, 0, Buffer.from(row.source))).status, 0);
            assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        }
        let revision = 1,
            sequence = 1,
            current = row.source;
        async function compare(label) {
            const rs = [];
            for (const w of workers) {
                const t = performance.now();
                const r = await w.request(6, 1, 0, revision);
                assert.equal(r.projection, current);
                rs.push({ ...r, wall: performance.now() - t });
            }
            assert.equal(
                rs[0].renderStatus,
                rs[1].renderStatus,
                'Same-profile refusal equivalence',
            );
            assert.equal(Boolean(rs[0].html), Boolean(rs[1].html), 'Same publication availability');
            assert.equal(rs[0].documentOutcome, rs[1].documentOutcome);
            if (rs[0].renderStatus || !rs[0].html) {
                assert(
                    !['cold', 'same-revision'].includes(label) && !label.startsWith('paragraph-'),
                    'Required ordinary case must publish',
                );
                assert.equal(rs[0].usage.exhausted, rs[1].usage.exhausted);
                console.log(
                    JSON.stringify({
                        case: row.name,
                        label,
                        renderStatus: rs[0].renderStatus,
                        documentOutcome: rs[0].documentOutcome,
                        published: false,
                        diagnostic: rs[0].diagnostic,
                        exactSource: true,
                    }),
                );
                return;
            }
            assert.deepEqual(
                packetOracle(snapshot(rs[0]).native),
                packetOracle(snapshot(rs[1]).native),
            );
            assert.deepEqual(canonicalSvg(rs[0].html), canonicalSvg(rs[1].html));
            assert.deepEqual(
                rs[0].usage.searchUsed,
                rs[1].usage.searchUsed,
                'Cold logical admission is preserved',
            );
            const reuse = snapshot(rs[1]).planReuse;
            // An unchanged story is retained whole: it composes nothing and asks for no plan.
            const retained = snapshot(rs[1]).storyReuse[2] > 0;
            if (retained) assert.equal(reuse[1] + reuse[2], 0, 'A retained story composes nothing');
            else if (
                label === 'same-revision' ||
                label.startsWith('paragraph-') ||
                label.startsWith('undo-')
            )
                assert(reuse[1] > 0, 'Unchanged paragraphs must reuse owned plans');
            console.log(
                JSON.stringify({
                    case: row.name,
                    sha256: row.sha256,
                    label,
                    revision,
                    reuse,
                    ms: rs.map((r) => r.wall),
                    selectionUs: rs.map((r) => r.usage.cpuUs[4]),
                    physicalEdges: rs.map((r) => r.usage.edges),
                    searchUsed: rs[1].usage.searchUsed,
                    liveBytes: rs.map((r) => r.liveBytes),
                    peakBytes: rs.map((r) => r.peakBytes),
                    exactPacket: true,
                    exactSource: true,
                }),
            );
        }
        await compare('cold');
        await compare('same-revision');
        for (const paragraph of [0, 50, 99]) {
            let at = current.indexOf('\n\n') + 2;
            for (let i = 0; i < paragraph; i++) at = current.indexOf('\n\n', at) + 2;
            const edit = { from: at, to: at, text: 'Z' };
            for (const w of workers) {
                const r = await w.request(2, 1, sequence + 1, revision, encodeChanges([edit]), 1);
                assert.equal(r.status, 0);
                assert(r.committed);
            }
            sequence++;
            revision++;
            current = current.slice(0, at) + 'Z' + current.slice(at);
            await compare('paragraph-' + paragraph);
            for (const w of workers) {
                const r = await w.request(4, 1, sequence + 1, revision);
                assert.equal(r.status, 0);
            }
            sequence++;
            revision++;
            current = row.source;
            await compare('undo-' + paragraph);
        }
        const variants = [
            ['height', row.source.replace('\\paginate(text,', '\\paginate(text,height:10in,')],
            ['width', row.source.replace('\\paginate(text,', '\\paginate(text,width:6.25in,')],
            ['profile', row.source.replace('fit-first', 'score-only')],
            ['language', row.source.replace('"en-us"', '"da"')],
            ['size', row.source.replace('12pt', '11pt')],
            ['format', row.source.replace('begins', '\\strong{begins}')],
            ['split', row.source.replace(' A paragraph', '\n\nA paragraph')],
            ['merge', row.source.replace(/\n\n([^\n]*)\n\n/, '\n\n$1 ')],
        ];
        if (row.name === 'varied-prose-100-tracking') {
            const start = row.source.indexOf('\\paginate(text');
            const opening = row.source.slice(start, row.source.indexOf('{', start) + 1);
            const header = row.source.slice(0, start);
            const prose = row.source.split('\n\n')[1];
            variants.push([
                'invalid-source',
                row.source.replace('fit-first', 'unsupported-policy'),
            ]);
            for (const [label, expression, body] of [
                ['unique-forward', 'doc.forward(body)', prose],
                ['generated', 'doc.text(' + JSON.stringify(prose) + ')', 'ignored authored input'],
                ['repeated-forward', 'doc.content({doc.forward(body),doc.forward(body)})', prose],
            ])
                variants.push([
                    label,
                    header +
                        '\\command(sample, takes: inline){ return ' +
                        expression +
                        ' }\n' +
                        opening +
                        '\n\n' +
                        prose +
                        '\n\n\\sample{' +
                        body +
                        '}\n\n}\n',
                ]);
        }
        for (const [label, next] of variants) {
            assert.notEqual(next, row.source, label + ' changes its dependency');
            for (const w of workers) {
                const r = await w.request(
                    2,
                    1,
                    sequence + 1,
                    revision,
                    encodeChanges([{ from: 0, to: current.length, text: next }]),
                    1,
                );
                assert.equal(r.status, 0);
            }
            sequence++;
            revision++;
            current = next;
            await compare(label);
            for (const w of workers) {
                const r = await w.request(4, 1, sequence + 1, revision);
                assert.equal(r.status, 0);
            }
            sequence++;
            revision++;
            current = row.source;
            await compare('restored-' + label);
        }
    } finally {
        for (const w of workers) w.close();
    }
}
