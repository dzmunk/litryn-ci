// A story of forty pages threaded through a frame on each page, composed with one wrap on its last
// page, one in its middle and one on every fourth page, through the same route as any document:
// the paragraphs ahead of a wrap merge their window's states, so each composes as the same
// story with no wrap does, in about its time, and the pages before its wrap
// set exactly the story's lines with no wrap (read back with pdftotext where it is installed). A
// shaped frame on the last page, a page of text inside an ellipse, a wrap on the second of two
// pages and the Text wrap example compose too, and so does the story holding inline maths and
// groups in every sentence beside wraps, also composed line by line; the complete search, too
// slow for these, is flow_capacity.mjs's on smaller generated stories.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { temporaryDirectory } from './temporary_directory.mjs';

const litryn = path.resolve(process.argv[2]);
// At the sanitizer size (LITRYN_TEST_SIZE=reduced, docs/VALIDATION.md "Sanitizer sizes") these
// compiles are left out: the others reach every line and branch of src/, app/ and cli/ they do.
const left = new Set(
    process.env.LITRYN_TEST_SIZE === 'reduced'
        ? [
              'last page',
              'every fourth page',
              'shaped last page',
              'two pages, four paragraphs',
              'two pages, eight paragraphs',
              'two pages, eight paragraphs, both sides',
              'two pages, eight paragraphs, footnotes',
              'every fourth page, both sides',
              'objects, every fourth page',
              'every fourth page, line by line',
          ]
        : [],
);
const directory = temporaryDirectory('litryn-wrap-capacity-');
const paragraph = (
    'The harbour is sheltered by two breakwaters, the north one running out from the ' +
    'lighthouse and the south one from the old customs house, and between their heads the ' +
    'fairway is buoyed on both sides. '
).repeat(3);
const pages = 40;
const story = (wrapped) =>
    [
        '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt)',
        '\\document(style:b)',
        ...Array.from(
            { length: pages },
            (_, p) =>
                `\\page(p${p},width:6in,height:9in){\n` +
                `  \\frame(f${p},x:0.75in,y:0.75in,width:4.5in,height:7.5in)` +
                (wrapped(p)
                    ? '\n  \\rectangle(x:2.5in,y:3in,width:2in,height:1.5in,' +
                      'fill:(r:200,g:180,b:150),wrap:bounds)'
                    : '') +
                '\n}',
        ),
        `\\story(s,through:[${Array.from({ length: pages }, (_, p) => `f${p}`).join(',')}]){` +
            `${Array(pages * 4)
                .fill(paragraph)
                .join('\n\n')}}`,
        '',
    ].join('\n');
// Footnotes beside a wrap: a mark in every third paragraph, the notes at each page's foot,
// their paragraphs searched in windows as without them.
const noted = (text) => {
    let n = 0;
    return text.replaceAll('the lighthouse and', () =>
        n++ % 9
            ? 'the lighthouse and'
            : 'the lighthouse\\footnote{The light is shown from a white tower, eighteen ' +
              'metres above high water.} and',
    );
};
// The Text wrap example's photograph resolves in examples/.
const compile = (input, output) =>
    spawnSync(
        litryn,
        [
            'compile',
            input,
            '-o',
            output,
            '--font-dir',
            path.resolve('dependencies/fonts/tinos'),
            '--library-root',
            path.resolve('examples'),
            '--math-font',
            path.resolve('dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'),
            '--verbose',
        ],
        { encoding: 'utf8', maxBuffer: 1 << 26 },
    );
try {
    const cases = [
        ['none', () => false],
        ['last page', (p) => p === pages - 1],
        ['middle page', (p) => p === pages / 2 - 1],
        ['every fourth page', (p) => p % 4 === 0],
    ];
    const times = {};
    const reader = spawnSync('pdftotext', ['-v'], { encoding: 'utf8' });
    const text = (pdf, last) =>
        spawnSync('pdftotext', ['-layout', '-f', '1', '-l', String(last), pdf, '-'], {
            encoding: 'utf8',
            maxBuffer: 1 << 26,
        }).stdout;
    for (const [name, wrapped] of cases) {
        if (left.has(name)) continue;
        const stem = name.replaceAll(' ', '-');
        const file = path.join(directory, `${stem}.litryn`);
        const pdf = path.join(directory, `${stem}.pdf`);
        await fs.writeFile(file, story(wrapped));
        const began = performance.now();
        const result = compile(file, pdf);
        times[name] = Math.round(performance.now() - began);
        assert.equal(result.status, 0, `${name}: ${result.stderr}`);
        assert.equal(Number(/pages=(\d+)/.exec(result.stderr)?.[1]), pages, name);
        assert.match(result.stderr, /composer=paragraph/);
        const first = Array.from({ length: pages }, (_, p) => p).find(wrapped);
        if (!reader.error && first) {
            const before = text(pdf, first);
            assert(before.length > 1000, name);
            assert.equal(before, text(path.join(directory, 'none.pdf'), first), name);
        }
    }
    // Shaped frames: the same story with its last frame an ellipse,
    // and a whole page of text inside one.
    {
        const shaped = story(() => false).replace(
            `\\frame(f${pages - 1},x:0.75in,y:0.75in,width:4.5in,height:7.5in)`,
            `\\frame(f${pages - 1},x:0.75in,y:0.75in,shape:\\ellipse(width:4.5in,height:7.5in))`,
        );
        assert.notEqual(
            shaped,
            story(() => false),
        );
        const page =
            '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt)\n\\document(style:b)\n' +
            '\\page(p,width:8.5in,height:11in){\n  \\frame(f,x:0.75in,y:0.75in,' +
            `shape:\\ellipse(width:7in,height:9.5in)){${Array(5).fill(paragraph).join('\n\n')}}\n}\n`;
        for (const [name, text, count] of [
            ['shaped last page', shaped, pages],
            ['page in an ellipse', page, 1],
        ]) {
            if (left.has(name)) continue;
            const file = path.join(directory, `${name.replaceAll(' ', '-')}.litryn`);
            await fs.writeFile(file, text);
            const began = performance.now();
            const result = compile(file, path.join(directory, 'shaped.pdf'));
            times[name] = Math.round(performance.now() - began);
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            assert.equal(Number(/pages=(\d+)/.exec(result.stderr)?.[1]), count, name);
        }
    }
    // Two pages, a wrap on the second: four paragraphs filling the first page, eight reaching
    // the wrap, also with text on both its sides; 40 pages with a wrap in the middle of every
    // fourth page's column; a page in a notched frame; a paragraph inside an ellipse; the Text
    // wrap example.
    {
        const two = (count) =>
            [
                '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt)',
                '\\document(style:b)',
                '\\page(p0,width:6in,height:9in){\n  \\frame(f0,x:0.75in,y:0.75in,width:4.5in,height:7.5in)\n}',
                '\\page(p1,width:6in,height:9in){\n  \\frame(f1,x:0.75in,y:0.75in,width:4.5in,height:7.5in)' +
                    '\n  \\rectangle(x:2.5in,y:3in,width:2in,height:1.5in,fill:(r:200,g:180,b:150),' +
                    'wrap:bounds)\n}',
                `\\story(s,through:[f0,f1]){${Array(count).fill(paragraph).join('\n\n')}}`,
                '',
            ].join('\n');
        const ellipse =
            '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt)\n\\document(style:b)\n' +
            '\\page(p,width:8.5in,height:11in){\n  \\frame(f,x:0.75in,y:0.75in,' +
            `shape:\\ellipse(width:3.5in,height:4in)){${paragraph}}\n}\n`;
        // Text on both sides: the rectangle in the middle of the column,
        // wrap-side: both; and a page in a frame with a notch, text on both its sides.
        const both = (text) =>
            text
                .replaceAll(
                    '\\rectangle(x:2.5in,y:3in,width:2in,',
                    '\\rectangle(x:2.25in,y:3in,width:1.5in,',
                )
                .replaceAll('wrap:bounds)', 'wrap:bounds,wrap-side:both)');
        assert.notEqual(both(two(8)), two(8));
        assert.notEqual(noted(two(6)), two(6));
        const notch =
            '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt)\n\\document(style:b)\n' +
            '\\let(slip:\\path{\\to(x:3in,y:0in) \\to(x:3in,y:4in) \\to(x:4in,y:4in) ' +
            '\\to(x:4in,y:0in) \\to(x:7in,y:0in) \\to(x:7in,y:9.5in) \\to(x:0in,y:9.5in) \\close})\n' +
            '\\page(p,width:8.5in,height:11in){\n  \\frame(f,x:0.75in,y:0.75in,' +
            `shape:slip){${Array(5).fill(paragraph).join('\n\n')}}\n}\n`;
        for (const [name, text, count] of [
            ['two pages, four paragraphs', two(4), 2],
            ['two pages, eight paragraphs', two(8), 2],
            ['two pages, eight paragraphs, both sides', both(two(8)), 2],
            ['two pages, six paragraphs, a footnote', noted(two(6)), 2],
            ['two pages, eight paragraphs, footnotes', noted(two(8)), 2],
            ['every fourth page, footnotes', noted(story((p) => p % 4 === 0)), pages],
            ['every fourth page, both sides', both(story((p) => p % 4 === 0)), pages],
            ['a page in a notched frame', notch, 1],
            ['a paragraph in an ellipse', ellipse, 1],
            ['Text wrap example', await fs.readFile('examples/text-wrap.litryn', 'utf8'), 5],
        ]) {
            if (left.has(name)) continue;
            const file = path.join(directory, `${name.replace(/[^a-z]+/gi, '-')}.litryn`);
            await fs.writeFile(file, text);
            const began = performance.now();
            const result = compile(file, path.join(directory, 'small.pdf'));
            times[name] = Math.round(performance.now() - began);
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            assert.equal(Number(/pages=(\d+)/.exec(result.stderr)?.[1]), count, name);
        }
    }
    // Where lines actually fall: stories with an object at a column's top or bottom and a
    // wrap, each composed one read back with pdftotext -bbox, no word inside the wrap's box (a
    // move a wrap meets is refused, 3160, and not read; a wrapped page the story does not reach
    // is not counted).
    if (!reader.error) {
        let seed = 7;
        const next = (n) => {
            seed = (seed * 1103515245 + 12345) % 2147483648;
            return Math.floor(seed / 65536) % n;
        };
        let read = 0;
        for (let k = 0; k < 12; ++k) {
            const top = 0.6 + next(24) * 0.1;
            const tall = [0.3, 0.5, 0.8][next(3)];
            const left = [0.5, 1.5, 2.5][next(3)];
            const wrapped = next(2);
            const sentences = Array.from({ length: 3 + next(3) }, () =>
                paragraph.slice(0, 60 + next(200)).trim(),
            );
            sentences.splice(
                next(sentences.length + 1),
                0,
                `\\group(anchor:${next(2) ? 'top' : 'bottom'},width:1in,height:0.5in){\\tag}`,
            );
            const text =
                '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt)\n\\document(style:b)\n' +
                '\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,' +
                'fill:(r:90,g:120,b:200))}\n' +
                [0, 1]
                    .map(
                        (p) =>
                            `\\page(p${p},width:5in,height:4in){\n` +
                            `  \\frame(f${p},x:0.5in,y:0.5in,width:4in,height:3in)` +
                            (p === wrapped
                                ? `\n  \\rectangle(x:${left}in,y:${top.toFixed(1)}in,width:2in,` +
                                  `height:${tall}in,wrap:bounds)`
                                : '') +
                            '\n}\n',
                    )
                    .join('') +
                `\\story(s,through:[f0,f1]){${sentences.join('\n\n')}}\n`;
            const file = path.join(directory, `edged-${k}.litryn`);
            const pdf = path.join(directory, `edged-${k}.pdf`);
            await fs.writeFile(file, text);
            const result = compile(file, pdf);
            if (result.status !== 0) {
                assert.match(result.stderr, /moves that column's lines|overset/, `edged ${k}`);
                continue;
            }
            const boxes = spawnSync(
                'pdftotext',
                ['-bbox', '-f', `${wrapped + 1}`, '-l', `${wrapped + 1}`, pdf, '-'],
                { encoding: 'utf8' },
            ).stdout;
            const [x0, y0, x1, y1] = [left * 72, top * 72, (left + 2) * 72, (top + tall) * 72];
            let words = 0;
            for (const m of boxes.matchAll(
                /xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" yMax="([\d.]+)"/g,
            )) {
                const [l, t, r, b] = m.slice(1).map(Number);
                ++words;
                assert(
                    !(r > x0 + 0.5 && l < x1 - 0.5 && b > y0 + 1 && t < y1 - 1),
                    `edged ${k}: a word at ${l}..${r}, ${t}..${b} in the wrap`,
                );
            }
            read += words > 0;
        }
        assert(read >= 4, `edged: ${read} of 12 read`);
        times['objects at an edge beside a wrap, read'] = read;
    }
    // Inline objects (LANGUAGE §5, §12): the story with two formulas and a group taller than
    // the text in every sentence, beside a wrap on every fourth page, on one side and on both,
    // and composed line by line; the plain story line by line too. The search's index certifies
    // their lines (PARAGRAPH_OPTIMIZATION, "Interactive safe-edge engine"): composed exactly for
    // each place the search reached.
    {
        const sentence =
            'The harbour is sheltered by two breakwaters \\(x_{i}^2 + y_{i}^2 = r^2\\), the north ' +
            'one running out from the lighthouse \\group(width:3mm,height:5mm,anchor:inline){\\can} ' +
            'and the south one from the customs house \\(\\sum_{k=1}^{n} k = \\frac{n(n+1)}{2}\\), ' +
            'and between their heads the fairway is buoyed on both sides. ';
        const objects = (text) =>
            text
                .replace(
                    '\\document(style:b)',
                    '\\document(style:b)\n\\artwork(can){\\rectangle(x:0in,y:0in,width:3mm,' +
                        'height:5mm,fill:(r:180,g:80,b:40))}',
                )
                .replaceAll(paragraph, sentence.repeat(2));
        const line = (text) => text.replace('leading:13pt)', 'leading:13pt,composer:line)');
        const both = (text) =>
            text
                .replaceAll(
                    '\\rectangle(x:2.5in,y:3in,width:2in,',
                    '\\rectangle(x:2.25in,y:3in,width:1.5in,',
                )
                .replaceAll('wrap:bounds)', 'wrap:bounds,wrap-side:both)');
        const fourth = (p) => p % 4 === 0;
        assert.notEqual(objects(story(fourth)), story(fourth));
        for (const [name, text] of [
            ['objects, every fourth page', objects(story(fourth))],
            ['objects, every fourth page, both sides', both(objects(story(fourth)))],
            ['objects, every fourth page, line by line', line(objects(story(fourth)))],
            ['every fourth page, line by line', line(story(fourth))],
        ]) {
            if (left.has(name)) continue;
            assert.notEqual(text, story(fourth), name);
            const file = path.join(directory, `${name.replace(/[^a-z]+/gi, '-')}.litryn`);
            await fs.writeFile(file, text);
            const began = performance.now();
            const result = compile(file, path.join(directory, 'objects.pdf'));
            times[name] = Math.round(performance.now() - began);
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            assert.equal(Number(/pages=(\d+)/.exec(result.stderr)?.[1]), pages, name);
        }
    }
    // A paginate whose decoration wraps every page it generates: no route is uniform, and
    // each page's paragraphs meet the wrap, so it takes more pages than the same 60 paragraphs
    // with the decoration unwrapped; 200 such paragraphs compose too.
    {
        const paginated = (entry, paragraphs = 60) =>
            '\\style(b,font-family:"Tinos",font-size:10pt,leading:13pt)\n\\document(style:b)\n' +
            '\\artwork(bar){\\rectangle(x:2.5in,y:3in,width:2in,height:1.5in,' +
            'fill:(r:200,g:180,b:150))}\n' +
            `\\paginate(t,width:6in,height:9in,margin:0.75in,decorations:[${entry}]){` +
            `${Array(paragraphs).fill(paragraph).join('\n\n')}}\n`;
        const counts = [];
        for (const [name, entry, notes] of [
            ['paginate, no wrap', 'bar', false],
            ['paginate, a decoration wrapping every page', '\\bar(wrap:bounds)', false],
            ['paginate, wrapped every page, footnotes', '\\bar(wrap:bounds)', true],
        ]) {
            const file = path.join(directory, `${name.replace(/[^a-z]+/gi, '-')}.litryn`);
            const text = paginated(entry);
            await fs.writeFile(file, notes ? noted(text) : text);
            const began = performance.now();
            const result = compile(file, path.join(directory, 'paginated.pdf'));
            times[name] = Math.round(performance.now() - began);
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            counts.push(Number(/pages=(\d+)/.exec(result.stderr)?.[1]));
        }
        assert(
            counts[0] > 10 && counts[1] > counts[0] && counts[2] >= counts[1],
            `pages ${counts}`,
        );
        times['paginate pages, unwrapped and wrapped'] = counts;
        const long = path.join(directory, 'paginate-long.litryn');
        await fs.writeFile(long, paginated('\\bar(wrap:bounds)', 200));
        const began = performance.now();
        const result = compile(long, path.join(directory, 'paginated.pdf'));
        times['paginate, 200 paragraphs, wrapped every page'] = Math.round(
            performance.now() - began,
        );
        assert.equal(result.status, 0, `200 paragraphs: ${result.stderr}`);
        assert(Number(/pages=(\d+)/.exec(result.stderr)?.[1]) > 40, result.stderr);
    }
    console.log(JSON.stringify({ pages, elapsedMs: times }));
} finally {
    await fs.rm(directory, { recursive: true, force: true });
}
