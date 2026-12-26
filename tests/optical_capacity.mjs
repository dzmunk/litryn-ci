// `kerning: optical` (LANGUAGE §6) at capacity: a 2000-word justified, hyphenated paragraph
// crossing from a 4in frame into a 3in one (unequal_capacity.mjs's crossing case) composes with
// its pairs spaced by their outlines within the work budgets it has with the face's kerning or
// none (the CLI refuses with exit 6 past them); the times are printed for the record. A pair is
// unsafe to break only between its own two glyphs, so every other break stays as cheap as shaped.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import path from 'node:path';

const litryn = path.resolve(process.argv[2]);
const directory = path.resolve(process.argv[3]);
await fs.mkdir(directory, { recursive: true });
const words = (
    'harbour lighthouse breakwater anchorage mooring navigation tarpaulin unloading quayside ' +
    'longshoreman composition typography justification hyphenation paragraph measure mysterious ' +
    'recommendation extraordinary circumstances neighbourhood responsibility independently ' +
    'characteristically, uncomfortable; interpretation. administration'
).split(' ');
let seed = 7;
const next = () => {
    seed = (seed * 1103515245 + 12345) % 2147483648;
    return seed;
};
const prose = (count) =>
    Array.from({ length: count }, () => words[next() % words.length]).join(' ');
const text = `${prose(2000)}.`;
const times = {};
for (const kerning of ['none', 'metrics', 'optical']) {
    const source = path.join(directory, `${kerning}.litryn`);
    const output = path.join(directory, `${kerning}.pdf`);
    await fs.writeFile(
        source,
        `\\style(body, font-family: "Tinos", font-size: 10pt, align: justify, hyphenate: true, ` +
            `kerning: ${kerning})\n\\document(style: body)\n` +
            `\\page(p, width: 9in, height: 160in){\n` +
            `  \\frame(a, x: 0.5in, y: 0.5in, width: 4in, height: 2in)\n` +
            `  \\frame(b, x: 0.5in, y: 3in, width: 3in, height: 156in)\n}\n` +
            `\\story(s, through: [a, b]){${text}}\n`,
    );
    const began = performance.now();
    const result = spawnSync(
        litryn,
        ['compile', source, '-o', output, '--font-dir', path.resolve('dependencies/fonts/tinos')],
        { encoding: 'utf8', maxBuffer: 1 << 26 },
    );
    assert.equal(result.status, 0, `${kerning}: ${result.stderr}`);
    times[kerning] = ((performance.now() - began) / 1000).toFixed(2);
}
await fs.rm(directory, { recursive: true, force: true });
console.log(
    `crossing 2000 words: none ${times.none} s, metrics ${times.metrics} s, optical ${times.optical} s`,
);
console.log('PASS optical kerning capacity');
