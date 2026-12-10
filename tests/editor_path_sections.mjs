// Text on a path through the worker's section transport (STATUS "Text on a path"): the Text on a
// path example prepared as sections, then each path frame's side flipped by a source edit and its
// sections prepared again, retained stories on the same page beside it. Every response arrives
// (the worker stays: the transport once refused a page whose path lines had no region), and its
// sections are well formed against a fresh worker's shell for the same source. A line on a path
// with no ink (an empty frame's) is among them.
// argv: worker.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { fullPublication, shell, verifySections } from '../apps/editor/host/sections.mjs';

const executable = process.argv[2];
const fonts = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
    (f) => `tests/fonts/tinos/Tinos-${f}.ttf`,
);
const example = await fs.readFile('examples/text-on-a-path.litryn', 'utf8');
// An empty frame on the basin's path too: its line holds no glyph.
const source = example.replace(
    '\\frame(notice,',
    '\\frame(rim, x: 30mm, y: 95mm, along: \\ellipse(width: 88mm, height: 50mm)){}\n  \\frame(notice,',
);
assert.notEqual(source, example);
const flips = [
    'along: harbour-arc, path-align: descender, stroke: rust',
    'along: quay-line, path-effect: skew, stroke: sea',
];
const worker = new EditorWorker(executable, ['--evaluate', 'Tinos', ...fonts]);
try {
    assert.equal((await worker.request(1, 1, 0, 0, Buffer.from(source))).status, 0);
    assert.equal((await worker.request(8, 1, 1, 1)).status, 0);
    const first = await worker.request(19, 1, 0, 1);
    assert.equal(first.renderStatus, 0);
    let current = source,
        sequence = 1,
        revision = 1;
    for (const [k, written] of [...flips, ...flips].entries()) {
        const bottom = written.replace(',', ', path-side: bottom,');
        const was = k < flips.length ? written : bottom;
        const now = k < flips.length ? bottom : written;
        const from = current.indexOf(was);
        assert(from >= 0, was);
        const edit = { from, to: from + was.length, text: now };
        const r = await worker.request(2, 1, ++sequence, revision, encodeChanges([edit]), 1);
        assert.equal(r.status, 0);
        assert(r.committed);
        revision++;
        current = current.slice(0, from) + now + current.slice(from + was.length);
        const update = await worker.request(19, 1, 0, revision);
        assert.equal(update.renderStatus, 0, `sections after flip ${k}`);
        assert(update.sections, `sections after flip ${k}`);
        const fresh = new EditorWorker(executable, ['--evaluate', 'Tinos', ...fonts]);
        try {
            assert.equal((await fresh.request(1, 1, 0, 0, Buffer.from(current))).status, 0);
            assert.equal((await fresh.request(8, 1, 1, 1)).status, 0);
            const full = await fresh.request(6, 1, 0, 1);
            assert.equal(full.renderStatus, 0);
            const template = shell(full.html);
            // Sections well formed against a fresh worker's shell for the same source; their
            // identities are this worker's, so the bytes are compared by the paint that changed.
            verifySections(update.sections, template);
            const rebuilt = fullPublication(update.sections, template);
            assert.equal(rebuilt.length > 0, true);
        } finally {
            fresh.close();
        }
    }
} finally {
    worker.close();
}
console.log(
    'PASS text on a path through the section transport: four side flips beside retained stories, ' +
        'each answered with well-formed sections',
);
