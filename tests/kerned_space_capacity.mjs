// Ordinary paragraphs whose word spaces kern with the next letter (Tinos kerns " W", " T", " Y" and
// " A"), so every break before such a word needs reshaping, compose at the scale of ordinary text:
// 200 to 2000 words in measures of 1.5in to 4in on pages of 1.5in of text, ragged (start and
// centred) and justified, with and without hyphenation. A ragged one past about 200 words ran out
// of materializations while only documents with a justified paragraph prepared those breaks: width
// retirement then restarted without retirement and evaluated each from every earlier start
// (PARAGRAPH_OPTIMIZATION "Width retirement").
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import path from 'node:path';

const litryn = path.resolve(process.argv[2]);
const directory = path.resolve(process.argv[3]);
await fs.mkdir(directory, { recursive: true });
const texts = {
    sentence: 'Words run on to fill the page and the next.',
    names: 'We saw Ava, Tom and Yves walk to Washington. Very few would argue. A quiet evening followed.',
};
let slowest = 0;
let count = 0;
for (const [kind, sentence] of Object.entries(texts))
    for (const words of [200, 400, 1000, 2000])
        for (const measure of [1.5, 2.5, 4])
            for (const align of ['start', 'center', 'justify'])
                for (const hyphenate of [false, true]) {
                    const all = Array.from({ length: Math.ceil(words / 8) + 1 }, () => sentence)
                        .join(' ')
                        .split(' ');
                    const text = all.slice(0, words).join(' ');
                    const name = `${kind}-${words}-${measure}-${align}-${hyphenate ? 'h' : 'n'}`;
                    const source = path.join(directory, `${name}.litryn`);
                    const output = path.join(directory, `${name}.pdf`);
                    await fs.writeFile(
                        source,
                        `\\style(basic, align: ${align}, hyphenate: ${hyphenate})\n` +
                            `\\document(style: basic)\n` +
                            `\\paginate(t, width: ${measure + 1.5}in, height: 3in, margin: 0.75in){${text}}\n`,
                    );
                    const began = performance.now();
                    const result = spawnSync(
                        litryn,
                        [
                            'compile',
                            source,
                            '-o',
                            output,
                            '--font-dir',
                            path.resolve('dependencies/fonts/tinos'),
                        ],
                        { encoding: 'utf8', maxBuffer: 1 << 26 },
                    );
                    assert.equal(result.status, 0, `${name}: ${result.stderr}`);
                    slowest = Math.max(slowest, performance.now() - began);
                    ++count;
                    await fs.rm(source);
                    await fs.rm(output);
                }
console.log(`${count} documents, the slowest ${(slowest / 1000).toFixed(2)} s`);
await fs.rm(directory, { recursive: true, force: true });
console.log('PASS kerned space capacity');
