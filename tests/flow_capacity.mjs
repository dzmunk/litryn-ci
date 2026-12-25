// Frozen inputs. Each composes, and its painted bytes equal the complete reference search.
// Report, single and automatic are reconstructions; the unequal-frame example is the recovered
// original source. A hostile derivation composes the same on every run.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { fixtures } from './editor_prose_fixtures.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
const evaluate = (file) =>
    JSON.parse(
        execFileSync(process.argv[2], ['--evaluate-flow-capacity', file], {
            encoding: 'utf8',
            maxBuffer: 1048576,
        }),
    );
// At the sanitizer size (LITRYN_TEST_SIZE=reduced, docs/VALIDATION.md "Sanitizer sizes") only the
// evaluations named here run, the long article three times over in place of four (still past the
// diagnostics' line allowance): together they reach every line and branch of src/, app/ and cli/
// the whole corpus does. Every generator still draws each of its stories, so those that run are those
// of the full size.
const reduced = process.env.LITRYN_TEST_SIZE === 'reduced';
const sanitizerRuns = new Set([
    'uniform-report',
    'automatic-paragraph',
    'long-unequal',
    'accented NFD 5 2.4in',
    ...[0, 1].map((k) => `wrap-generated-${k}`),
    'wrap-both-4',
    ...[0, 1, 2, 3].map((k) => `wrap-shows-${k}`),
    ...[3, 6, 7].map((k) => `wrap-placed-${k}`),
    ...[0, 1, 2, 5, 7].map((k) => `wrap-noted-${k}`),
    ...[2, 4, 5, 7].map((k) => `wrap-edged-${k}`),
    ...[2, 3, 5].map((k) => `shaped-generated-${k}`),
    ...[1, 3].map((k) => `path-generated-${k}`),
    ...[3, 4, 7, 9, 11, 12, 13, 15].map((k) => `objects-generated-${k}`),
    'objects-unplaced',
    'objects-unequal',
    'formatting-leaves',
]);
const runs = (name) => !reduced || sanitizerRuns.has(name);
const cases = [
    {
        name: 'uniform-report',
        file: 'tests/fixtures/flow/uniform-report.litryn',
        sha256: 'c3a1e18245642e26d3100f8d8e6b723c3b9320b187a9c5824d8648ed3464383b',
        pages: 14,
        lines: 516,
    },
    {
        name: 'long-paragraph',
        file: 'tests/fixtures/flow/long-paragraph.litryn',
        sha256: 'df836e85b2c0db400fd1f5254c4e9753e08d87d7b563f01a85b84a218dfe0e79',
        pages: 2,
        lines: 53,
    },
    {
        name: 'automatic-paragraph',
        file: 'tests/fixtures/flow/automatic-paragraph.litryn',
        sha256: '7c29166176e6293fd735b4743d06a9c1866053b5c5d8d60a2d1695581e2a3e16',
        pages: 2,
        lines: 51,
    },
    {
        name: 'unequal-frames',
        file: 'examples/publishing-stories.litryn',
        sha256: '2ec22729557cef702b4af2d6f018da5c77d613cad61c9f1c49b81e78992e6dc4',
        pages: 2,
        lines: 13,
    },
];
for (const { name, file, sha256, pages, lines } of cases) {
    if (!runs(name)) continue;
    const source = await fs.readFile(file),
        hash = createHash('sha256').update(source).digest('hex');
    assert.equal(hash, sha256, name);
    const result = evaluate(file);
    assert.equal(result.bytes, source.length);
    assert.equal(result.sizing.status, 0, name);
    assert.equal(result.sizing.outcome, 0, name);
    assert(result.final.attempted, name);
    assert.equal(result.final.status, 0, name);
    assert.equal(result.pages, pages, name);
    assert.equal(result.lines, lines, name);
    // The reference inspects more than the bounded route and selects the same lines.
    assert(result.reference.equal, name);
    assert(result.reference.edges > result.final.edges, name);
    console.log(JSON.stringify({ name, sourceSha256: hash, ...result }));
}
// A hostile input: the formatting-leaf prose fixture, which composes the same on every run.
const directory = temporaryDirectory('litryn-flow-capacity-');
try {
    const stories = await fs.readFile('examples/publishing-stories.litryn', 'utf8'),
        article =
            /\\story\(article, through: \[[^\]]*\]\)\{\\block\(composer: paragraph\)\{([^}\\]*)/.exec(
                stories,
            )[1];
    const hostile = [
        [
            'formatting-leaves',
            fixtures().find((row) => row.name === 'formatting-leaves').source,
            'sizing',
        ],
    ];
    // The same article four times over, through frames of unequal measure, composes and equals
    // the complete search.
    if (runs('long-unequal')) {
        const file = path.join(directory, 'long-unequal.litryn');
        const copies = reduced ? 3 : 4;
        await fs.writeFile(file, stories.replace(article, Array(copies).fill(article).join(' ')));
        const result = evaluate(file);
        assert.equal(result.final.status, 0);
        assert(result.reference.equal);
        console.log(JSON.stringify({ name: 'long-unequal', ...result }));
    }
    // A hyphenated justified paragraph of accented words in narrow frames: each composes, equal
    // to the complete search, precomposed and with combining marks.
    {
        const words =
            "Extraordinarily unmanagéable circumstancés notwithstanding, the harbourmastér's " +
            'administrative responsibilitiés';
        for (const text of [words, words.normalize('NFD')])
            for (const copies of [5])
                for (const width of ['1.4in', '1.9in', '2.4in']) {
                    const name = `accented ${text === words ? 'NFC' : 'NFD'} ${copies} ${width}`;
                    if (!runs(name)) continue;
                    const file = path.join(directory, 'accented.litryn');
                    await fs.writeFile(
                        file,
                        '\\style(body, align: justify, hyphenate: true)\n' +
                            `\\paginate(s, width: ${width}, height: 6in, margin: 0.1in){` +
                            `\\block(body){${Array(copies).fill(text).join(' ')}}}\n`,
                    );
                    const result = evaluate(file);
                    assert.equal(result.final.status, 0, name);
                    assert(result.reference.equal, name);
                    console.log(JSON.stringify({ name, ...result }));
                }
    }
    // Beside a wrap and in shaped frames: generated stories, each equal to the
    // complete search. Larger stories, whose complete search is too slow to run here, are
    // wrap_capacity.mjs's.
    {
        // Generated stories beside a wrap, equal to the complete search: its top stepped down
        // the page across where paragraphs end, paragraphs of every length, a larger run in a
        // line, hyphenation, two columns, boxed paragraphs, frames of unequal widths and
        // justification. A fixed generator, so every run composes the same stories.
        let seed = 7;
        const next = (n) => {
            seed = (seed * 1103515245 + 12345) % 2147483648;
            return seed % n;
        };
        const words = (
            'harbour shelter breakwater north lighthouse customs fairway buoyed starboard ' +
            'pilots quay slipway fishing boats night office tide table door launch weather ' +
            'alongside moorings water hoses winter jetty'
        ).split(' ');
        for (let k = 0; k < 8; ++k) {
            const pages = 2 + next(2),
                columns = next(3) === 0 ? 2 : 1,
                mixed = next(3) === 0,
                boxed = next(5) === 0,
                unequal = next(4) === 0,
                wrapped = next(pages);
            const lines = [
                '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt' +
                    (next(5) < 2 ? ',hyphenate:true' : '') +
                    (next(5) === 0 ? ',align:justify' : '') +
                    ')',
                '\\document(style:b)',
                '\\style(boxy,fill:(r:240,g:230,b:210),inset:2mm)',
            ];
            for (let p = 0; p < pages; ++p) {
                const width = unequal && p % 2 ? '2.2in' : '2.6in';
                const gutter = columns === 2 ? ',columns:2,gutter:0.2in' : '';
                const shape =
                    p === wrapped
                        ? `\n  \\rectangle(x:${['0.3', '1.2', '1.6'][next(3)]}in,` +
                          `y:${(0.3 + next(30) * 0.05).toFixed(2)}in,width:1.1in,` +
                          `height:${['0.4', '0.7', '1.0'][next(3)]}in,fill:(r:200,g:180,b:150),` +
                          `wrap:${['bounds,wrap-side:largest', 'bounds,wrap-side:largest', 'jump'][next(3)]})`
                        : '';
                lines.push(
                    `\\page(p${p},width:3.2in,height:3.2in){\n  \\frame(f${p},x:0.3in,` +
                        `y:0.3in,width:${width},height:2.6in${gutter})${shape}\n}`,
                );
            }
            const paragraphs = Array.from({ length: 3 + next(4) }, () => {
                const w = Array.from({ length: 8 + next(28) }, () => words[next(words.length)]);
                if (mixed) w[2] = `\\format(font-size:15pt){${w[2]} ${w[3]}}`;
                const text = w.join(' ') + '.';
                return boxed && next(3) === 0 ? `\\block(boxy){${text}}` : text;
            });
            lines.push(
                `\\story(s,through:[${Array.from({ length: pages }, (_, p) => `f${p}`)}]){` +
                    `${paragraphs.join('\n\n')}}`,
            );
            if (!runs(`wrap-generated-${k}`)) continue;
            const file = path.join(directory, `wrap-generated-${k}.litryn`);
            await fs.writeFile(file, lines.join('\n') + '\n');
            const result = evaluate(file);
            assert.equal(result.final.status, 0, `generated ${k}`);
            assert(result.reference.equal, `generated ${k}`);
        }
        // Text on both sides: generated stories beside an object standing inside the column,
        // lines running from its left stretch into its right one; justified, two columns, a
        // larger run in a line; each equal to the complete search.
        let both = 11; /* Its own generator: the shaped stories below keep theirs. */
        const pick = (n) => {
            both = (both * 1103515245 + 12345) % 2147483648;
            return Math.floor(both / 65536) % n;
        };
        for (let k = 0; k < 8; ++k) {
            const next = pick;
            const pages = 2,
                columns = next(4) === 0 ? 2 : 1,
                mixed = next(3) === 0,
                wrapped = 0;
            const lines = [
                '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt' +
                    (next(5) < 2 ? ',align:justify' : '') +
                    ')',
                '\\document(style:b)',
            ];
            for (let p = 0; p < pages; ++p) {
                const gutter = columns === 2 ? ',columns:2,gutter:0.2in' : '';
                const shape =
                    p === wrapped
                        ? `\n  \\ellipse(x:${['1.1', '1.3', '1.5'][next(3)]}in,` +
                          `y:${(0.3 + next(30) * 0.05).toFixed(2)}in,width:${['0.6', '0.8'][next(2)]}in,` +
                          `height:${['0.4', '0.7', '1.0'][next(3)]}in,fill:(r:200,g:180,b:150),` +
                          `wrap:bounds${next(2) ? ',wrap-gap:0.05in' : ''})`
                        : '';
                lines.push(
                    `\\page(p${p},width:3.6in,height:3.2in){\n  \\frame(f${p},x:0.3in,` +
                        `y:0.3in,width:3in,height:2.6in${gutter})${shape}\n}`,
                );
            }
            const paragraphs = Array.from({ length: 3 + next(4) }, () => {
                const w = Array.from({ length: 12 + next(30) }, () => words[next(words.length)]);
                if (mixed) w[2] = `\\format(font-size:15pt){${w[2]} ${w[3]}}`;
                return w.join(' ') + '.';
            });
            lines.push(
                `\\story(s,through:[${Array.from({ length: pages }, (_, p) => `f${p}`)}]){` +
                    `${paragraphs.join('\n\n')}}`,
            );
            if (!runs(`wrap-both-${k}`)) continue;
            const file = path.join(directory, `wrap-both-${k}.litryn`);
            await fs.writeFile(file, lines.join('\n') + '\n');
            const result = evaluate(file);
            assert.equal(result.final.status, 0, `both sides ${k}`);
            assert(result.reference.equal, `both sides ${k}`);
        }
        // Wraps from what shows: a bar under a clipping group, a
        // group's own wrap around two shapes, an artwork's use whose input gives its width, and a
        // wrap beside a frame standing in a moved group; each equal to the complete search.
        let shows = 5; /* Its own generator: the stories above and below keep theirs. */
        const draw = (n) => {
            shows = (shows * 1103515245 + 12345) % 2147483648;
            return Math.floor(shows / 65536) % n;
        };
        for (let k = 0; k < 8; ++k) {
            const next = draw;
            const kind = k % 4,
                y = (0.4 + next(24) * 0.05).toFixed(2),
                x = ['0.3', '1.4', '1.7'][next(3)];
            const object = [
                `\\group(clip:\\rectangle(x:${x}in,y:0in,width:1in,height:3.2in)){\\rectangle(` +
                    `x:0.2in,y:${y}in,width:2.8in,height:0.6in,fill:(r:200,g:180,b:150),wrap:bounds)}`,
                `\\group(wrap:bounds${next(2) ? ',wrap-gap:0.05in' : ''}){\\rectangle(x:${x}in,` +
                    `y:${y}in,width:0.6in,height:0.4in,fill:(r:200,g:180,b:150)) \\ellipse(` +
                    `x:${x}in,y:${(Number(y) + 0.4).toFixed(2)}in,width:0.9in,height:0.4in,` +
                    'fill:(r:200,g:180,b:150))}',
                `\\tag(x:${x}in,y:${y}in,w:${['0.6', '0.9'][next(2)]}in,wrap:bounds)`,
                `\\rectangle(x:${x}in,y:${y}in,width:0.9in,height:0.6in,fill:(r:200,g:180,b:150),` +
                    'wrap:bounds)',
            ][kind];
            const lines = [
                '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt' +
                    (next(4) === 0 ? ',align:justify' : '') +
                    ')',
                '\\document(style:b)',
                '\\artwork(tag,inputs:(w:2in)){\\rectangle(x:0in,y:0in,width:w,height:0.7in,' +
                    'fill:(r:200,g:180,b:150))}',
            ];
            for (let p = 0; p < 2; ++p) {
                // The fourth kind's frames stand in a moved group.
                const frame = `\\frame(f${p},x:0.3in,y:0.3in,width:2.6in,height:2.6in)`;
                lines.push(
                    `\\page(p${p},width:3.2in,height:3.2in){\n  ` +
                        (kind === 3 ? `\\group(x:0.1in,y:0.05in){${frame}}` : frame) +
                        (p === 0 ? `\n  ${object}` : '') +
                        '\n}',
                );
            }
            const paragraphs = Array.from({ length: 3 + next(3) }, () =>
                Array.from({ length: 10 + next(26) }, () => words[next(words.length)]).join(' '),
            );
            lines.push(`\\story(s,through:[f0,f1]){${paragraphs.join('.\n\n')}.}`);
            if (!runs(`wrap-shows-${k}`)) continue;
            const file = path.join(directory, `wrap-shows-${k}.litryn`);
            await fs.writeFile(file, lines.join('\n') + '\n');
            const result = evaluate(file);
            assert.equal(result.final.status, 0, `shows ${k}`);
            assert(result.reference.equal, `shows ${k}`);
        }
        // Wraps inside artworks and on decorations: generated paginates
        // whose pages a decoration wraps (every page, its later pages, or its first), a use whose
        // artwork's own rectangle wraps, and a nested use's wrap; each on generated pages, equal
        // to the complete search.
        let placed = 17; /* Its own generator: the stories above and below keep theirs. */
        const place = (n) => {
            placed = (placed * 1103515245 + 12345) % 2147483648;
            return Math.floor(placed / 65536) % n;
        };
        for (let k = 0; k < 8; ++k) {
            const next = place;
            const kind = k % 4,
                y = (0.4 + next(24) * 0.05).toFixed(2),
                x = ['0.3', '1.4', '1.7'][next(3)];
            const keys = [
                '[\\bar(wrap:bounds)]',
                '(first:[],rest:[\\bar(wrap:bounds)])',
                '(first:[\\bar(wrap:jump)],rest:[])',
            ];
            const lines = [
                '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt' +
                    (next(4) === 0 ? ',align:justify' : '') +
                    ')',
                '\\document(style:b)',
                `\\artwork(bar){\\rectangle(x:${x}in,y:${y}in,width:0.9in,height:0.6in,` +
                    'fill:(r:200,g:180,b:150))}',
                '\\artwork(tag){\\rectangle(x:0in,y:0in,width:0.8in,height:0.5in,' +
                    `fill:(r:200,g:180,b:150),wrap:bounds${next(2) ? ',wrap-gap:0.05in' : ''})}`,
                '\\artwork(sign){\\tag(x:0.1in,y:0.1in,wrap:bounds)}',
            ];
            const paragraphs = Array.from({ length: 4 + next(4) }, () =>
                Array.from({ length: 12 + next(26) }, () => words[next(words.length)]).join(' '),
            );
            if (kind < 3) {
                lines.push(
                    `\\paginate(t,width:3.2in,height:3.2in,margin:0.3in,decorations:${keys[kind]}){` +
                        `${paragraphs.join('.\n\n')}.}`,
                );
            } else {
                for (let p = 0; p < 2; ++p) {
                    lines.push(
                        `\\page(p${p},width:3.2in,height:3.2in){\n  \\frame(f${p},x:0.3in,y:0.3in,` +
                            `width:2.6in,height:2.6in)\n  ` +
                            `\\${p ? 'sign' : 'tag'}(x:${x}in,y:${y}in)\n}`,
                    );
                }
                lines.push(`\\story(s,through:[f0,f1]){${paragraphs.join('.\n\n')}.}`);
            }
            if (!runs(`wrap-placed-${k}`)) continue;
            const file = path.join(directory, `wrap-placed-${k}.litryn`);
            await fs.writeFile(file, lines.join('\n') + '\n');
            const result = evaluate(file);
            assert.equal(result.final.status, 0, `placed ${k}`);
            assert(result.reference.equal, `placed ${k}`);
        }
        // Footnotes beside a wrap: generated stories whose marks stand
        // at words stepped through their paragraphs, notes of one to several lines in a style of
        // their own, beside a wrap on either page, in one or two columns, text on both sides of
        // it, a decorated paginate; each equal to the complete search.
        let noted = 23; /* Its own generator: the stories above and below keep theirs. */
        const note = (n) => {
            noted = (noted * 1103515245 + 12345) % 2147483648;
            return Math.floor(noted / 65536) % n;
        };
        for (let k = 0; k < 8; ++k) {
            const next = note;
            const columns = next(4) === 0 ? 2 : 1,
                both = next(4) === 0,
                decorated = k === 7,
                wrapped = next(2);
            const shape =
                `\\rectangle(x:${both ? '1.1' : ['0.3', '1.4'][next(2)]}in,` +
                `y:${(0.4 + next(16) * 0.05).toFixed(2)}in,width:${both ? '0.7' : '1.1'}in,` +
                `height:${['0.4', '0.6'][next(2)]}in,fill:(r:200,g:180,b:150),` +
                `wrap:${both ? 'bounds' : ['bounds,wrap-side:largest', 'bounds,wrap-side:largest', 'jump'][next(3)]})`;
            const lines = [
                '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt' +
                    (next(4) === 0 ? ',align:justify' : '') +
                    ')',
                '\\document(style:b)',
                `\\style(for: \\footnote, font-size: 8pt, leading: ${['9pt', '10pt', '12pt'][next(3)]})`,
                `\\artwork(bar){${shape}}`,
            ];
            const paragraphs = Array.from({ length: 4 + next(3) }, () =>
                Array.from({ length: 10 + next(24) }, () => words[next(words.length)]),
            );
            for (let n = 1 + next(3); n > 0; --n) {
                const w = paragraphs[next(paragraphs.length)];
                const at = next(w.length);
                if (!w[at].includes('\\footnote'))
                    w[at] +=
                        '\\footnote{' +
                        Array.from({ length: 4 + next(20) }, () => words[next(words.length)]).join(
                            ' ',
                        ) +
                        '.}';
            }
            const text = paragraphs.map((w) => w.join(' ')).join('.\n\n') + '.';
            if (decorated) {
                lines.push(
                    '\\paginate(t,width:3.2in,height:3.2in,margin:0.3in,decorations:[bar]){' +
                        `${text}}`,
                );
            } else {
                for (let p = 0; p < 2; ++p) {
                    const gutter = columns === 2 ? ',columns:2,gutter:0.2in' : '';
                    lines.push(
                        `\\page(p${p},width:3.2in,height:3.2in){\n  \\frame(f${p},x:0.3in,` +
                            `y:0.3in,width:2.6in,height:2.6in${gutter})` +
                            (p === wrapped ? `\n  \\bar` : '') +
                            '\n}',
                    );
                }
                lines.push(`\\story(s,through:[f0,f1]){${text}}`);
            }
            if (!runs(`wrap-noted-${k}`)) continue;
            const file = path.join(directory, `wrap-noted-${k}.litryn`);
            await fs.writeFile(file, lines.join('\n') + '\n');
            const result = evaluate(file);
            assert.equal(result.final.status, 0, `noted ${k}`);
            assert(result.reference.equal, `noted ${k}`);
        }
        // Objects at a column's top or bottom beside a wrap: generated
        // stories whose objects move lines; a move a wrap meets is a problem (3160), its text
        // set as if no wrap reached it, and every story composed without a problem is equal to
        // the complete search (at least 4 of 8).
        let edged = 29; /* Its own generator: the stories above and below keep theirs. */
        const edge = (n) => {
            edged = (edged * 1103515245 + 12345) % 2147483648;
            return Math.floor(edged / 65536) % n;
        };
        let composed = 0;
        for (let k = 0; k < 8; ++k) {
            const next = edge;
            const lines = [
                '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt)',
                '\\document(style:b)',
                '\\artwork(tag){\\rectangle(x:0in,y:0in,width:0.8in,height:0.4in,' +
                    'fill:(r:200,g:180,b:150))}',
            ];
            const wrapped = next(2);
            for (let p = 0; p < 2; ++p) {
                lines.push(
                    `\\page(p${p},width:3.2in,height:3.2in){\n  \\frame(f${p},x:0.3in,y:0.3in,` +
                        'width:2.6in,height:2.6in)' +
                        (p === wrapped
                            ? `\n  \\rectangle(x:1.6in,y:${(0.4 + next(40) * 0.05).toFixed(2)}in,` +
                              'width:1.3in,height:0.5in,fill:(r:200,g:180,b:150),wrap:bounds)'
                            : '') +
                        '\n}',
                );
            }
            const paragraphs = Array.from({ length: 3 + next(3) }, () =>
                Array.from({ length: 10 + next(20) }, () => words[next(words.length)]).join(' '),
            ).map((p) => `${p}.`);
            paragraphs.splice(
                1 + next(paragraphs.length - 1),
                0,
                `\\group(anchor:${next(2) ? 'top' : 'bottom'},width:0.8in,height:0.4in){\\tag}`,
            );
            lines.push(`\\story(s,through:[f0,f1]){${paragraphs.join('\n\n')}}`);
            if (!runs(`wrap-edged-${k}`)) continue;
            const file = path.join(directory, `wrap-edged-${k}.litryn`);
            await fs.writeFile(file, lines.join('\n') + '\n');
            const result = evaluate(file);
            if (result.final.status === 0) {
                assert(result.reference.equal, `edged ${k}`);
                ++composed;
            }
        }
        assert(composed >= 4, `edged: ${composed} of 8 composed`);
        // Shaped frames: generated stories through rectangles and shapes (an ellipse, a triangle, a notched outline whose
        // band holds two pieces, a rounded rectangle, a curved lens; columns, insets, a wrap
        // beside them), each equal to the complete search.
        {
            const outlines =
                '\\let(tri: \\path{\\to(x: 1.3in, y: 2.6in) \\to(x: -1.3in, y: 2.6in) \\close}, ' +
                'cup: \\path{\\to(x: 2.6in, y: 0in) \\to(x: 2.6in, y: 2.6in) \\to(x: 0in, y: 2.6in) ' +
                '\\to(x: 0in, y: 0in) \\to(x: 1in, y: 0in) \\to(x: 1in, y: 1in) \\to(x: 1.6in, y: 1in) ' +
                '\\to(x: 1.6in, y: 0in) \\close}, lens: \\path{\\to(x: 2.4in, y: 0in) ' +
                '\\to(x: 2in, y: 2.4in, via: (x: 2.8in, y: 1in)) \\to(x: 0.2in, y: 2.4in) \\close})';
            const shapes = [
                '\\ellipse(width:2.6in,height:2.6in)',
                'tri',
                'cup',
                '\\rectangle(width:2.6in,height:2.4in,corner:0.5in)',
                'lens',
            ];
            for (let k = 0; k < 6; ++k) {
                const pages = 1 + next(3),
                    two = next(3) === 0,
                    lines = [
                        outlines,
                        '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt' +
                            (next(5) < 2 ? ',hyphenate:true' : '') +
                            (next(5) === 0 ? ',align:justify' : '') +
                            ')',
                        '\\document(style:b)',
                    ];
                for (let p = 0; p < pages; ++p) {
                    const shape = next(5) < 3 ? shapes[next(shapes.length)] : null;
                    const geometry = shape ? `shape:${shape}` : 'width:2.6in,height:2.6in';
                    const wrap =
                        next(4) === 0
                            ? `\n  \\rectangle(x:${['0.3', '1.5'][next(2)]}in,` +
                              `y:${(0.4 + next(20) * 0.1).toFixed(1)}in,width:0.9in,height:0.6in,` +
                              'fill:(r:200,g:180,b:150),wrap:bounds)'
                            : '';
                    lines.push(
                        `\\page(p${p},width:3.2in,height:3.2in){\n  \\frame(f${p},` +
                            `x:${shape === 'tri' ? '1.6in' : '0.3in'},y:0.3in,${geometry}` +
                            `${two ? ',columns:2,gutter:0.2in' : ''}` +
                            `${next(2) ? ',inset:0.1in' : ''})${wrap}\n}`,
                    );
                }
                const paragraphs = Array.from({ length: 2 + next(5) }, () =>
                    Array.from({ length: 6 + next(24) }, () => words[next(words.length)]).join(' '),
                );
                lines.push(
                    `\\story(s,through:[${Array.from({ length: pages }, (_, p) => `f${p}`)}]){` +
                        `${paragraphs.join('.\n\n')}.}`,
                );
                if (!runs(`shaped-generated-${k}`)) continue;
                const shaped = path.join(directory, `shaped-generated-${k}.litryn`);
                await fs.writeFile(shaped, lines.join('\n') + '\n');
                const generated = evaluate(shaped);
                assert.equal(generated.final.status, 0, `shaped generated ${k}`);
                assert(generated.reference.equal, `shaped generated ${k}`);
            }
        }
        // Text on a path: generated stories threading through path
        // frames (an arc, a zigzag, a closed ellipse, a path from its origin, either side, a
        // reach) and rectangles, a line each on a path, each equal to the complete search.
        {
            const paths = [
                '\\path{\\move(x:0in,y:0.8in) \\to(x:2.6in,y:0.8in,via:(x:1.3in,y:0in))}',
                '\\path{\\move(x:0in,y:0in) \\to(x:0.9in,y:0.4in) \\to(x:1.8in,y:0in) \\to(x:2.6in,y:0.3in)}',
                '\\ellipse(width:2.4in,height:0.9in)',
                'tri',
            ];
            for (let k = 0; k < 4; ++k) {
                const pages = 1 + next(2),
                    lines = [
                        '\\let(tri: \\path{\\to(x: 1.3in, y: 0.8in) \\to(x: -1.3in, y: 0.8in) \\close})',
                        '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt' +
                            (next(4) === 0 ? ',hyphenate:true' : '') +
                            ')',
                        '\\document(style:b)',
                    ],
                    through = [];
                for (let p = 0; p < pages; ++p) {
                    const along = paths[next(paths.length)],
                        options =
                            (next(3) === 0 ? ',path-side:bottom' : '') +
                            (next(3) === 0 ? ',path-start:0.2in' : '');
                    lines.push(
                        `\\page(p${p},width:3.2in,height:3.2in){\n` +
                            `  \\frame(a${p},x:${along === 'tri' ? '1.6in' : '0.3in'},y:0.2in,` +
                            `along:${along}${options})\n` +
                            `  \\frame(r${p},x:0.3in,y:1.3in,width:2.6in,height:1.6in)\n}`,
                    );
                    through.push(`a${p}`, `r${p}`);
                }
                const paragraphs = Array.from({ length: 1 + next(3) }, () =>
                    Array.from({ length: 6 + next(18) }, () => words[next(words.length)]).join(' '),
                );
                lines.push(`\\story(s,through:[${through}]){${paragraphs.join('.\n\n')}.}`);
                if (!runs(`path-generated-${k}`)) continue;
                const along = path.join(directory, `path-generated-${k}.litryn`);
                await fs.writeFile(along, lines.join('\n') + '\n');
                const generated = evaluate(along);
                assert.equal(generated.final.status, 0, `path generated ${k}`);
                assert(generated.reference.equal, `path generated ${k}`);
            }
        }
    }
    // Inline objects (LANGUAGE §5, §12): generated stories holding inline groups of several
    // sizes, some taller than the text, and inline maths that breaks across lines, ragged and
    // justified, with glyph scaling and letter spacing ranges, optical alignment, hyphenation or
    // composed line by line, in one or two columns, beside a wrap (one side or both) or none;
    // each equal to the complete search. The index certifies a line
    // holding one: its width the object's advance, its height the object's box.
    {
        let held = 23; /* Its own generator: the stories above keep theirs. */
        const draw = (n) => {
            held = (held * 1103515245 + 12345) % 2147483648;
            return Math.floor(held / 65536) % n;
        };
        const words = (
            'harbour shelter breakwater north lighthouse customs fairway buoyed starboard ' +
            'pilots quay slipway fishing boats night office tide table door launch weather'
        ).split(' ');
        const maths = [
            '\\(x^2\\)',
            '\\(\\frac{a}{b}\\)',
            '\\(a + b + c + d = e + f + g\\)',
            '\\(x_{i}^2 + y_{i}^2 = r^2\\)',
            '\\(\\sum_{k=1}^{n} k = \\frac{n(n+1)}{2}\\)',
            '\\((a + b)^2 = a^2 + 2ab + b^2 + c^2 + 2bc\\)',
        ];
        const policies = [
            '',
            ',align:justify',
            ',align:justify,hyphenate:true',
            ',align:justify,glyph-scaling:(min:98%,max:102%),letter-spacing:(min:-1%,max:2%)',
            ',protrusion:true',
            ',align:justify,protrusion:true,word-spacing:(min:80%,max:150%)',
            ',composer:line',
            ',composer:line,align:justify',
        ];
        for (let k = 0; k < 16; ++k) {
            const next = draw;
            const columns = next(4) === 0 ? 2 : 1,
                wrap = next(3),
                policy = policies[k % policies.length];
            const lines = [
                `\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt${policy})`,
                '\\document(style:b)',
                '\\artwork(sq){\\rectangle(x:0in,y:0in,width:12mm,height:12mm,' +
                    'fill:(r:180,g:80,b:40))}',
            ];
            for (let p = 0; p < 2; ++p) {
                const gutter = columns === 2 ? ',columns:2,gutter:0.2in' : '';
                const shape =
                    p === 0 && wrap
                        ? `\n  \\rectangle(x:${['1.2', '1.5'][next(2)]}in,` +
                          `y:${(0.4 + next(16) * 0.05).toFixed(2)}in,width:${['0.6', '0.9'][next(2)]}in,` +
                          `height:${['0.5', '0.9'][next(2)]}in,fill:(r:200,g:180,b:150),` +
                          `wrap:bounds${wrap === 2 ? '' : ',wrap-side:largest'})`
                        : '';
                lines.push(
                    `\\page(p${p},width:3.6in,height:3.2in){\n  \\frame(f${p},x:0.3in,` +
                        `y:0.3in,width:3in,height:2.6in${gutter})${shape}\n}`,
                );
            }
            const paragraphs = Array.from({ length: 2 + next(3) }, () => {
                const w = Array.from({ length: 10 + next(20) }, () => words[next(words.length)]);
                for (let o = 1 + next(3); o > 0; --o) {
                    const at = 1 + next(w.length - 1);
                    w[at] = next(2)
                        ? maths[next(maths.length)]
                        : `\\group(width:${1 + next(8)}mm,height:${1 + next(7) * 2}mm,` +
                          `anchor:inline){\\sq}`;
                }
                return w.join(' ') + '.';
            });
            lines.push(`\\story(s,through:[f0,f1]){${paragraphs.join('\n\n')}}`);
            if (!runs(`objects-generated-${k}`)) continue;
            const file = path.join(directory, `objects-generated-${k}.litryn`);
            await fs.writeFile(file, lines.join('\n') + '\n');
            const result = evaluate(file);
            assert.equal(result.final.status, 0, `objects ${k}: ${JSON.stringify(result)}`);
            assert(result.reference.equal, `objects ${k}`);
        }
    }
    // Text of lines of many heights (inline objects of many sizes), set in no frame, through frames
    // of unequal measure or in a frame an outline cuts: an overfull line closes its start where it
    // overflows the widest measure, so the search composes a small share of the pairs of breaks the
    // complete search does, and the same lines: its work is bounded by that count, not by a clock.
    // Where it ends in the first frame it is searched at that one measure.
    const unequal = (height) =>
        `\\page(p, width: 8in, height: 11in){\n  \\frame(a, x: 1in, y: 1in, width: 3in, ` +
        `height: ${height})\n  \\frame(b, x: 4.5in, y: 1in, width: 2.5in, height: 9in)\n}\n`;
    const outlined =
        '\\page(p, width: 8in, height: 11in){\n  \\frame(a, x: 1in, y: 1in, width: 5in, height: 9in)\n' +
        '  \\ellipse(x: 4in, y: 2in, width: 2in, height: 2in, fill: black, wrap: outline)\n}\n';
    for (const [name, pages, frames, through] of [
        ['objects-unplaced', 0, '', 'nowhere'],
        ['objects-unequal', 1, unequal('3in'), 'a, b'],
        ['objects-first', 1, unequal('9in'), 'a, b'],
        ['objects-outlined', 1, outlined, 'a'],
    ]) {
        if (!runs(name)) continue;
        const sentence =
            'The card casts the default shadow and the photograph turned casts a softer one ' +
            'further away from its place on the page';
        const groups = Array.from(
            { length: 12 },
            (_, i) =>
                `${sentence} \\group(width: ${2 + (i % 5)}mm, height: ${2 + ((i * 3) % 7)}mm){\\dot}`,
        );
        const file = path.join(directory, `${name}.litryn`);
        await fs.writeFile(
            file,
            '\\artwork(dot){\\ellipse(width: 2mm, height: 2mm, fill: (r: 220, g: 70, b: 50))}\n' +
                frames +
                `\\story(s, through: [${through}]){${groups.join('\n')}}\n`,
        );
        const result = evaluate(file);
        assert.equal(result.final.status, 0, JSON.stringify(result));
        assert.equal(result.pages, pages, name);
        assert(result.reference.equal, name);
        assert(result.reference.edges > 3 * result.final.edges, JSON.stringify(result));
        console.log(JSON.stringify({ name, ...result }));
    }
    for (const [name, text, stage] of hostile) {
        if (!runs(name)) continue;
        const file = path.join(directory, `${name}.litryn`);
        await fs.writeFile(file, text);
        const first = evaluate(file),
            second = evaluate(file);
        assert.deepEqual(first, second, name);
        assert.equal(first[stage].status, 0, name);
        assert.equal(first.final.status, 0, name);
        console.log(JSON.stringify({ name, hostile: true, ...first }));
    }
} finally {
    await fs.rm(directory, { recursive: true });
}
