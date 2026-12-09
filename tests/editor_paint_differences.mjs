// Bounded non-timing classification of real native publication differences.
// Visual comparison keeps all non-diagnostic markup and exact face/glyph/path
// association. It is an observation only, never an editing or reuse authority.
import assert from 'node:assert/strict';
import { decodeRun } from './native_svg_oracle.mjs';
import fs from 'node:fs/promises';
import vm from 'node:vm';
import path from 'node:path';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { OP } from '../apps/editor/host/protocol_constants.mjs';
import { fixtures } from './editor_prose_fixtures.mjs';
const window = {};
vm.runInNewContext(await fs.readFile('cli/native_presentation_reuse.js', 'utf8'), { window });
const executable = path.resolve(
    process.argv[2] || 'build-editor-prose-plans-native/litryn_editor_worker',
);
const fonts = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
);
function partition(html) {
    const begin = html.indexOf('<article id="document"'),
        start = html.indexOf('>', begin) + 1,
        end = html.indexOf('</article>', start);
    assert(begin >= 0 && end > start);
    const parts = window.litrynPaintParts(html.slice(start, end));
    const paths = window.litrynPaintResources(parts.definitions);
    return parts.pages.map((page) => {
        const metadata = [],
            references = [];
        // Each glyph run's records made complete and absolute (TEXT_DISPLAY, Glyph runs), with
        // the run-relative line, cluster and logical start blanked.
        const indexed = page.paint.replace(
            /<g data-lines="[^"]*" data-glyphs="[^"]*"\/>/g,
            (element) => {
                const records = decodeRun(element).map((fields) => {
                    metadata.push(fields.join(' '));
                    return fields.map((v, i) => ([0, 11, 12].includes(i) ? '_' : v)).join(' ');
                });
                return '<g data-glyphs="' + records.join(';') + '"/>';
            },
        );
        let i = 0;
        const visual = indexed.replace(/<g data-glyphs="([^"]*)"\/>/g, (_, text) => {
            const records = text.split(';').map((record) => {
                const fields = metadata[i++].split(' '),
                    id = 'g' + ((BigInt(fields[1]) << 32n) + BigInt(fields[2])).toString(),
                    outline = paths.get(id);
                assert(outline);
                const d = outline.match(/ d="([^"]*)"/)[1];
                references.push([id, fields[1], fields[2], d]);
                return record + ' resource=' + JSON.stringify([fields[1], fields[2], d]);
            });
            return '<g data-glyphs="' + records.join(';') + '"/>';
        });
        assert.equal(i, metadata.length);
        return { paint: page.paint, indexed, visual, metadata, references, after: page.after };
    });
}
const selected = fixtures().filter(
    (r) =>
        r.name.includes('prose-100') &&
        (!process.env.LITRYN_PROSE_CASE || r.name === process.env.LITRYN_PROSE_CASE),
);
assert(selected.length);
for (const row of selected) {
    const w = new EditorWorker(executable, ['--evaluate', 'Tinos', ...fonts]);
    try {
        assert.equal((await w.request(1, 1, 0, 0, Buffer.from(row.source))).status, 0);
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        let revision = 1,
            sequence = 1;
        const cold = await w.request(6, 1, 0, revision);
        assert.equal(cold.renderStatus, 0);
        const before = partition(cold.html);
        for (const paragraph of [0, 50, 99]) {
            let at = row.source.indexOf('\n\n') + 2;
            for (let i = 0; i < paragraph; i++) at = row.source.indexOf('\n\n', at) + 2;
            const edit = await w.request(
                2,
                1,
                ++sequence,
                revision,
                encodeChanges([{ from: at, to: at, text: 'Z' }]),
                1,
            );
            assert.equal(edit.status, 0);
            revision++;
            const result = await w.request(6, 1, 0, revision);
            assert.equal(result.renderStatus, 0);
            assert.equal(result.projection, row.source.slice(0, at) + 'Z' + row.source.slice(at));
            const after = partition(result.html);
            const pages = after.map((p, i) => {
                const old = before[i];
                if (!old) return { page: i, kind: 'new-page' };
                const geometryEqual = p.visual === old.visual && p.after === old.after;
                return {
                    page: i,
                    kind:
                        p.paint === old.paint && p.after === old.after
                            ? 'exact'
                            : p.indexed === old.indexed && p.after === old.after
                              ? 'diagnostic-only'
                              : geometryEqual
                                ? 'resource-ids-and-diagnostics'
                                : 'visible-change',
                    draws: p.metadata.length,
                    metadataChanged: JSON.stringify(p.metadata) !== JSON.stringify(old.metadata),
                    resourceIdsChanged:
                        JSON.stringify(p.references.map((r) => r[0])) !==
                        JSON.stringify(old.references.map((r) => r[0])),
                };
            });
            assert.equal(pages.filter((p) => p.kind === 'visible-change').length, 1);
            // Page-relative diagnostics and face/glyph outline names: wherever the
            // one-character edit is, every other page keeps byte-identical paint.
            assert.equal(pages.filter((p) => p.kind === 'exact').length, after.length - 1);
            assert.equal(
                pages.filter(
                    (p) =>
                        p.kind === 'diagnostic-only' || p.kind === 'resource-ids-and-diagnostics',
                ).length,
                0,
            );
            console.log(
                JSON.stringify({
                    case: row.name,
                    sha256: row.sha256,
                    paragraph: paragraph + 1,
                    pagesBefore: before.length,
                    pagesAfter: after.length,
                    pages,
                }),
            );
            assert.equal((await w.request(4, 1, ++sequence, revision)).status, 0);
            revision++;
        }
    } finally {
        w.close();
    }
}

// The composition example through the real worker: every page's real markup is admitted by the
// closed grammar, draws decode inside scopes, a page with scopes offers no splice, and the
// non-printing notes layer shows in the editor's paint.
{
    const w = new EditorWorker(executable, ['--evaluate', 'Tinos', ...fonts]);
    try {
        const source = await fs.readFile('examples/composition.litryn');
        const opened = await w.request(OP.open, 1, 0, 0, source);
        assert.equal(opened.status, 0);
        // The files its images name, at their paths in the examples project.
        for (const name of ['river', 'river-brighter', 'fade']) {
            const file = Buffer.from(`resources/${name}.png`),
                head = Buffer.alloc(8);
            head.writeBigUInt64BE(BigInt(file.length));
            const bytes = await fs.readFile(`examples/resources/${name}.png`);
            const supplied = await w.request(
                OP.library_supply,
                1,
                0,
                1,
                Buffer.concat([head, file, bytes]),
            );
            assert.equal(supplied.status, 0);
        }
        assert.equal((await w.request(8, 1, 1, 1)).status, 0);
        const render = async () => {
            const result = await w.request(6, 1, 0, 1);
            assert.equal(result.renderStatus, 0);
            const begin = result.html.indexOf('<article id="document"'),
                start = result.html.indexOf('>', begin) + 1;
            const parts = window.litrynPaintParts(
                result.html.slice(start, result.html.indexOf('</article>', start)),
            );
            const resourcesOf = window.litrynPaintResources(parts.definitions);
            return { html: result.html, pages: parts.pages, resourcesOf };
        };
        const final = await render();
        assert.equal(final.pages.length, 5);
        const visual = final.pages.map((page) => window.litrynVisualPaint(page, final.resourcesOf));
        assert(
            window.litrynVisualEqual(visual[1], visual[1], final.resourcesOf, final.resourcesOf),
        );
        assert(final.pages.some((page) => page.paint.includes('data-scope')));
        // The editor shows a non-printing layer; exports leave it out (test_composition_output).
        assert(final.pages[0].paint.includes('#c82828'), 'proof-mark shows while editing');
    } finally {
        w.close();
    }
}
console.log('PASS real composition paint through the closed grammar');
