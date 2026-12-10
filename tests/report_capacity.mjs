// An ordinary report of over a hundred 6in by 9in pages, composed with the paragraph composer it
// declares by default, through the same route as any document, and line by line; a report holding
// inline maths and an inline group in every sentence. Refusals stay precise past the new ceiling.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { temporaryDirectory } from './temporary_directory.mjs';

const litryn = path.resolve(process.argv[2]);
const directory = temporaryDirectory('litryn-report-capacity-');
const paragraph = (i) =>
    (
        `Paragraph ${i} of the report sets a measured argument across a few lines of ordinary ` +
        'text, with enough words to wrap, and to give the line breaking a real choice of break ' +
        'points on each line. '
    ).repeat(2);
const paragraphs = Array.from({ length: 1400 }, (_, i) => paragraph(i));
const report = path.join(directory, 'report.litryn');
await fs.writeFile(
    report,
    `\\paginate(r, width: 6in, height: 9in){\n${paragraphs.slice(0, 660).join('\n\n')}\n}\n`,
);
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
            '--math-font',
            path.resolve('dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'),
            '--verbose',
        ],
        { encoding: 'utf8', maxBuffer: 1 << 26 },
    );
try {
    // A folio on every page is a repeated story per page, past any small fixed story count.
    const folios = path.join(directory, 'folios.litryn');
    await fs.writeFile(
        folios,
        `\\artwork(p){\\frame(folio,x:0.75in,y:8.4in,width:4.5in,height:0.3in){\\page-number{}}}\n` +
            `\\paginate(r, width: 6in, height: 9in, decorations:[p]){\n${paragraphs.slice(0, 660).join('\n\n')}\n}\n`,
    );
    const folioResult = compile(folios, path.join(directory, 'folios.pdf'));
    assert.equal(folioResult.status, 0, folioResult.stderr);
    assert(Number(/pages=(\d+)/.exec(folioResult.stderr)?.[1]) >= 100);
    const pdf = path.join(directory, 'report.pdf');
    const began = performance.now();
    const result = compile(report, pdf);
    const elapsed = performance.now() - began;
    assert.equal(result.status, 0, result.stderr);
    const pages = Number(/pages=(\d+)/.exec(result.stderr)?.[1]);
    assert(pages >= 100, `${pages} pages`);
    assert.match(result.stderr, /composer=paragraph/);
    const bytes = await fs.readFile(pdf);
    assert(bytes.subarray(0, 5).toString() === '%PDF-');
    // Line by line (`composer: line`): a line's candidates are measured through the search's
    // index; composed exactly, they spent the allowance a quarter of the way through
    // (PARAGRAPH_OPTIMIZATION, "Authored line-oriented selection").
    const timed = {};
    const lined = path.join(directory, 'lined.litryn');
    await fs.writeFile(
        lined,
        `\\style(lined,composer:line)\n\\document(style:lined)\n` +
            `\\paginate(r, width: 6in, height: 9in){\n${paragraphs.slice(0, 660).join('\n\n')}\n}\n`,
    );
    // Inline maths, two formulas and a group in every sentence, as the editor's capacity journey
    // writes its maths report: the index certifies the lines holding them.
    const objects = path.join(directory, 'objects.litryn');
    const sentence = (i) =>
        `Paragraph ${i} of the report sets a measured argument \\(x_{i}^2 + y_{i}^2 = r^2\\) ` +
        'across a few lines of ordinary text, with enough words to wrap ' +
        '\\(\\sum_{k=1}^{n} k = \\frac{n(n+1)}{2}\\), and to give the line breaking a real ' +
        'choice \\group(width:3mm,height:5mm,anchor:inline){\\can} of break points on each line. ';
    await fs.writeFile(
        objects,
        '\\artwork(can){\\rectangle(x:0in,y:0in,width:3mm,height:5mm,fill:(r:180,g:80,b:40))}\n' +
            `\\paginate(r, width: 6in, height: 9in){\n${Array.from({ length: 200 }, (_, i) => sentence(i).repeat(2)).join('\n\n')}\n}\n`,
    );
    for (const [name, file, least, composer] of [
        ['line by line', lined, 100, 'line'],
        ['inline objects', objects, 40, 'paragraph'],
    ]) {
        const start = performance.now();
        const run = compile(file, path.join(directory, 'more.pdf'));
        timed[name] = Math.round(performance.now() - start);
        assert.equal(run.status, 0, `${name}: ${run.stderr}`);
        assert(Number(/pages=(\d+)/.exec(run.stderr)?.[1]) >= least, `${name}: ${run.stderr}`);
        assert.match(run.stderr, new RegExp(`composer=${composer}`), name);
    }
    console.log(
        JSON.stringify({ pages, pdfBytes: bytes.length, elapsedMs: Math.round(elapsed), timed }),
    );
} finally {
    await fs.rm(directory, { recursive: true, force: true });
}
