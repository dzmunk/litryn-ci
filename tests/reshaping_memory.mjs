// The line search's memory stays within its work budget when reshaped patches reach far past their
// lines. Source Serif 4 kerns with class pairs covering every glyph, so HarfBuzz marks no boundary
// of its runs safe to concatenate; the HarfBuzz adapter reports the marks of its shaping without
// its local kerning instead (TYPESETTING `local_kerning`), and a patch reaching past its line is charged
// as the lines it reshapes (PARAGRAPH_OPTIMIZATION "Reshaped patches"). Each paragraph below, up
// to 2000 words in one measure or crossing a measure change, kerned or not, composes under a 1 GiB
// address-space limit.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import path from 'node:path';

const litryn = path.resolve(process.argv[2]);
const directory = path.resolve(process.argv[3]);
await fs.mkdir(directory, { recursive: true });
await fs.copyFile(
    path.resolve('examples/resources/SourceSerifVariable-Roman.ttf'),
    path.join(directory, 'SourceSerifVariable-Roman.ttf'),
);
// An address-space limit would refuse a sanitizer's shadow memory: there the cases run unlimited.
// macOS enforces no address-space limit: there the peak resident size is held to the same 1 GiB.
// Windows has neither a shell's limit nor its reading of the peak: there they run unlimited too.
const sanitized = (await fs.readFile(litryn)).includes('__asan_init');
const windows = process.platform === 'win32';
const limit = sanitized ? '' : process.platform === 'darwin' ? '/usr/bin/time -l ' : '';
const addressLimit = !sanitized && !windows && process.platform !== 'darwin';
const words = (
    'harbour lighthouse breakwater anchorage mooring navigation tarpaulin unloading quayside ' +
    'longshoreman composition typography justification hyphenation paragraph measure mysterious ' +
    'recommendation extraordinary circumstances neighbourhood responsibility independently ' +
    'characteristically, uncomfortable; interpretation. administration a an the of to in it is'
).split(' ');
let seed = 11;
const next = () => {
    seed = (seed * 1103515245 + 12345) % 2147483648;
    return seed;
};
const prose = (count) =>
    Array.from({ length: count }, () => words[next() % words.length]).join(' ') + '.';
const cases = [];
for (const kerning of ['metrics', 'none'])
    for (const [count, a, b] of [
        [2000, 4, 3],
        [2000, 4, 4],
        [250, 4, 3],
    ])
        cases.push({ name: `${count}-${a}${b}-${kerning}`, count, a, b, kerning });
for (const { name, count, a, b, kerning } of cases) {
    const source = path.join(directory, `${name}.litryn`);
    const output = path.join(directory, `${name}.pdf`);
    await fs.writeFile(
        source,
        `\\font("Source Serif", file: "SourceSerifVariable-Roman.ttf")\n` +
            `\\style(body, font-family: "Source Serif", kerning: ${kerning}, font-size: 10pt, ` +
            `align: justify, hyphenate: true)\n` +
            `\\document(style: body)\n` +
            `\\page(p, width: 9in, height: 140in){\n` +
            `  \\frame(a, x: 0.5in, y: 0.5in, width: ${a}in, height: 2in)\n` +
            `  \\frame(b, x: 0.5in, y: 3in, width: ${b}in, height: 136in)\n}\n` +
            `\\story(s, through: [a, b]){${prose(count)}}\n`,
    );
    const began = performance.now();
    const options = { encoding: 'utf8', maxBuffer: 1 << 26, timeout: 120000 };
    const result = windows
        ? spawnSync(litryn, ['compile', source, '-o', output], options)
        : spawnSync(
              '/bin/sh',
              [
                  '-c',
                  `${addressLimit ? 'ulimit -v 1048576 && ' : ''}exec ${limit}"$0" compile "$1" -o "$2"`,
                  litryn,
                  source,
                  output,
              ],
              options,
          );
    assert.ok(
        result.status === 0,
        `${name}: exit ${result.status} ${result.signal ?? ''} ${result.stderr}`,
    );
    if (limit) {
        const peak = /(\d+)\s+maximum resident set size/.exec(result.stderr);
        assert.ok(peak, `${name}: no peak resident size in ${result.stderr}`);
        assert.ok(Number(peak[1]) <= 1 << 30, `${name}: peak resident size ${peak[1]} bytes`);
    }
    console.log(`${name}: composed in ` + `${((performance.now() - began) / 1000).toFixed(2)} s`);
}
await fs.rm(directory, { recursive: true, force: true });
console.log('PASS reshaping memory');
