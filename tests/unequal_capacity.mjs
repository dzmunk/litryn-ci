// A story set in a 4in and a 3in frame, no wrap: a paragraph inside one measure is set free, one
// crossing the change beside it (PARAGRAPH_OPTIMIZATION "What a paragraph set beside looks at"). A
// 250-word paragraph, a 750-word one, 2000 words in twenty paragraphs and a 2000-word paragraph
// crossing compose, justified and hyphenated. Paragraphs crossing late (a 4in frame of 70 or 180 lines
// beside or above a 3in one, 1000 and 2000 words, hyphenated; set start, centred and justified)
// compose, as do 2000 words justified and unhyphenated in a 4in frame of 149in beside a 3in one.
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
// Side by side: frames of equal height. Crossing: a 2in frame, then a tall one of the other
// measure below it, which a 2000-word paragraph crosses into after a dozen lines (both orders,
// justified and start-aligned).
const cases = [
    { name: 'paragraph-250', paragraphs: 1, words: 250, height: 11 },
    { name: 'paragraph-750', paragraphs: 1, words: 750, height: 30 },
    { name: 'story-2000', paragraphs: 20, words: 100, height: 150 },
];
for (const [a, b] of [
    [4, 3],
    [3, 4],
])
    for (const align of ['justify', 'start'])
        cases.push({ name: `crossing-${a}${b}-${align}`, paragraphs: 1, words: 2000, a, b, align });
// Crossing late: a 4in frame of `lines` lines of 12pt beside (`beside`) or above a 3in one.
for (const [lines, beside, align, count] of [
    [70, true, 'start', 1000],
    [70, true, 'center', 2000],
    [70, false, 'start', 2000],
    [180, true, 'start', 2000],
    [180, false, 'center', 2000],
    [180, true, 'justify', 2000],
])
    cases.push({
        name: `late-${lines}-${beside ? 'beside' : 'above'}-${align}-${count}`,
        paragraphs: 1,
        words: count,
        lines,
        beside,
        align,
    });
cases.push({
    name: 'beside-149-unhyphenated',
    paragraphs: 1,
    words: 2000,
    height: 150,
    hyphenate: false,
});
for (const {
    name,
    paragraphs,
    words: count,
    height,
    a,
    b,
    align,
    lines,
    beside,
    hyphenate,
} of cases) {
    const text = Array.from({ length: paragraphs }, () => `${prose(count)}.`).join('\n\n');
    const source = path.join(directory, `${name}.litryn`);
    const output = path.join(directory, `${name}.pdf`);
    const top = ((lines ?? 0) * 12) / 72;
    const frames = lines
        ? `\\page(p, width: 9in, height: ${top + 160}in){\n` +
          `  \\frame(a, x: 0.5in, y: 0.5in, width: 4in, height: ${top}in)\n` +
          (beside
              ? `  \\frame(b, x: 5in, y: 0.5in, width: 3in, height: 156in)\n}\n`
              : `  \\frame(b, x: 0.5in, y: ${top + 1}in, width: 3in, height: 156in)\n}\n`)
        : a
          ? `\\page(p, width: 9in, height: 160in){\n` +
            `  \\frame(a, x: 0.5in, y: 0.5in, width: ${a}in, height: 2in)\n` +
            `  \\frame(b, x: 0.5in, y: 3in, width: ${b}in, height: 156in)\n}\n`
          : `\\page(p, width: 8.5in, height: ${height}in){\n` +
            `  \\frame(a, x: 0.5in, y: 0.5in, width: 4in, height: ${height - 1}in)\n` +
            `  \\frame(b, x: 5in, y: 0.5in, width: 3in, height: ${height - 1}in)\n}\n`;
    await fs.writeFile(
        source,
        `\\style(body, font-family: "Tinos", font-size: 10pt, align: ${align ?? 'justify'}, hyphenate: ${hyphenate ?? true})\n` +
            `\\document(style: body)\n` +
            frames +
            `\\story(s, through: [a, b]){${text}}\n`,
    );
    const began = performance.now();
    const result = spawnSync(
        litryn,
        ['compile', source, '-o', output, '--font-dir', path.resolve('dependencies/fonts/tinos')],
        { encoding: 'utf8', maxBuffer: 1 << 26 },
    );
    assert.equal(result.status, 0, `${name}: ${result.stderr}`);
    console.log(`${name}: ${((performance.now() - began) / 1000).toFixed(2)} s`);
}
await fs.rm(directory, { recursive: true, force: true });
console.log('PASS unequal capacity');
