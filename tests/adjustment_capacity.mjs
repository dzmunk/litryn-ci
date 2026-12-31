// Justified, hyphenated prose of long words at the scale untracked prose composes: 2000 words in
// one paragraph and a story of ten 100-word paragraphs, untracked and with each adjustment that
// can narrow a line as it grows (negative tracking, glyph scaling, letter spacing, a desired letter
// spacing, all of them with word spacing down to 50%). Each composes, and each setting moves the
// page against none (TEXT_COMPOSITION, "Fixed tracking"; PARAGRAPH_OPTIMIZATION, "Width
// retirement").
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
const settings = {
    none: '',
    tracking: ', tracking: -0.05em',
    scaling: ', glyph-scaling: (min: 98%, max: 102%)',
    letters: ', letter-spacing: (min: -5%, max: 5%)',
    desired: ', letter-spacing: (min: -1%, desired: -0.5%, max: 1%)',
    all:
        ', word-spacing: (min: 50%), tracking: -0.1em, letter-spacing: (min: -5%, max: 5%), ' +
        'glyph-scaling: (min: 98%, max: 102%)',
};
const shapes = {
    paragraph: () => `${prose(2000)}.`,
    story: () => Array.from({ length: 10 }, () => `${prose(100)}.`).join('\n\n'),
};
const texts = Object.fromEntries(Object.entries(shapes).map(([name, make]) => [name, make()]));
const pdfs = {};
for (const [shape, text] of Object.entries(texts)) {
    for (const [name, extra] of Object.entries(settings)) {
        const source = path.join(directory, `${shape}-${name}.litryn`);
        const output = path.join(directory, `${shape}-${name}.pdf`);
        await fs.writeFile(
            source,
            `\\style(body, font-family: "Tinos", font-size: 10pt, align: justify, hyphenate: true${extra})\n` +
                `\\document(style: body)\n` +
                `\\paginate(m, width: 4in, height: 11in, margin: 0.5in){${text}}\n`,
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
        const seconds = (performance.now() - began) / 1000;
        assert.equal(result.status, 0, `${shape} ${name}: ${result.stderr}`);
        console.log(`${shape} ${name}: ${seconds.toFixed(2)} s`);
        pdfs[`${shape}-${name}`] = await fs.readFile(output);
    }
    for (const name of Object.keys(settings).filter((name) => name !== 'none')) {
        assert(
            !pdfs[`${shape}-${name}`].equals(pdfs[`${shape}-none`]),
            `${shape} ${name} moves the page`,
        );
    }
}
await fs.rm(directory, { recursive: true, force: true });
console.log('PASS adjustment capacity');
