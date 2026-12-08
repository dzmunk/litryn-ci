// Text against its paragraph's direction at the scale of ordinary text: 2000 words of Latin prose
// in one `direction: rtl` paragraph, justified and start-aligned, a story of ten 100-word such
// paragraphs, and 2000 words of Hebrew with a Latin phrase in every ten in either direction. Each
// composes (TEXT_COMPOSITION, "Writing direction"; PARAGRAPH_OPTIMIZATION, "Embedded levels"),
// and `rtl` moves the page against `ltr`.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import path from 'node:path';

const litryn = path.resolve(process.argv[2]);
const directory = path.resolve(process.argv[3]);
await fs.mkdir(directory, { recursive: true });
const latin = (
    'harbour lighthouse breakwater anchorage mooring navigation tarpaulin unloading quayside ' +
    'longshoreman composition typography justification hyphenation paragraph measure mysterious ' +
    'recommendation extraordinary circumstances neighbourhood responsibility independently ' +
    'characteristically, uncomfortable; interpretation. administration'
).split(' ');
const hebrew = 'שלום עולם ספר מילה כתיבה עברית דף שורה פסקה מכתב'.split(' ');
let seed = 7;
const next = () => {
    seed = (seed * 1103515245 + 12345) % 2147483648;
    return seed;
};
const prose = (count) =>
    Array.from({ length: count }, () => latin[next() % latin.length]).join(' ');
const mixed = (count) =>
    Array.from({ length: count }, (_, i) =>
        i % 10 === 9
            ? `${latin[next() % latin.length]} ${latin[next() % latin.length]}`
            : hebrew[next() % hebrew.length],
    ).join(' ');
const texts = {
    paragraph: `${prose(2000)}.`,
    story: Array.from({ length: 10 }, () => `${prose(100)}.`).join('\n\n'),
    mixed: `${mixed(2000)}.`,
};
const pdfs = {};
for (const [shape, text] of Object.entries(texts)) {
    for (const align of ['justify', 'start']) {
        for (const direction of ['ltr', 'rtl']) {
            const name = `${shape}-${align}-${direction}`;
            const source = path.join(directory, `${name}.litryn`);
            const output = path.join(directory, `${name}.pdf`);
            await fs.writeFile(
                source,
                `\\style(body, font-family: "Tinos", font-size: 10pt, align: ${align}, ` +
                    `hyphenate: true, direction: ${direction})\n` +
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
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            console.log(`${name}: ${seconds.toFixed(2)} s`);
            pdfs[name] = await fs.readFile(output);
        }
        assert(
            !pdfs[`${shape}-${align}-rtl`].equals(pdfs[`${shape}-${align}-ltr`]),
            `${shape} ${align}: rtl moves the page`,
        );
    }
}
await fs.rm(directory, { recursive: true, force: true });
console.log('PASS direction capacity');
