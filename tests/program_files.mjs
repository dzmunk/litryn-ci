// The programs' files beside them (DEVELOPMENT "The programs' files"): `litryn` and its folder
// `litryn-data`, copied to an empty folder, compile and make starters as where they were built,
// with every path of the build in the copy pointing nowhere. Without that folder it finds nothing.
//   node program_files.mjs LITRYN CHECKOUT FONT_BUNDLE
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { temporaryDirectory } from './temporary_directory.mjs';

const [built, checkout, bundle] = process.argv.slice(2);
const directory = temporaryDirectory('litryn-program-files-');
const data = path.join(path.dirname(built), 'litryn-data');
const name = path.basename(built);

// The program with each of the build's folders named as long, where nothing is. Their first name is
// changed, not the last: a linker keeps `font-bundle` as the end of a longer text that ends so.
const bytes = fs.readFileSync(built);
for (const folder of [checkout, bundle]) {
    const from = folder.indexOf('/') + 1;
    const to = folder.indexOf('/', from);
    const nowhere = folder.slice(0, from) + 'x'.repeat(to - from) + folder.slice(to);
    let found = 0;
    for (let at = bytes.indexOf(folder); at >= 0; at = bytes.indexOf(folder, at)) {
        bytes.write(nowhere, at);
        ++found;
    }
    assert(found, `the program names ${folder}`);
    assert(!fs.existsSync(nowhere));
}
const place = (folder) => {
    const at = path.join(directory, folder, name);
    fs.mkdirSync(path.dirname(at));
    fs.writeFileSync(at, bytes, { mode: 0o755 });
    // A changed program needs its signature again before macOS runs it.
    if (process.platform === 'darwin')
        assert.equal(spawnSync('codesign', ['--force', '--sign', '-', at]).status, 0);
    return at;
};
const alone = place('alone');
const moved = place('moved');
fs.cpSync(data, path.join(path.dirname(moved), 'litryn-data'), { recursive: true });

const documents = {
    plain: '\\paginate(a){Plain text.}\n',
    // A catalogue family, maths, words broken by a pack, and what only the release's fallback has.
    all:
        '\\document(font-family: "EB Garamond", language: de, hyphenate: true)\n' +
        '\\paginate(a, width: 3in){' +
        'Donaudampfschifffahrtsgesellschaft. '.repeat(20) +
        '\\(x^2 + y\\)\n\n' +
        (fs.existsSync(bundle) ? '\\format(language: ar){سلام}\n\n' : '') +
        'End.}\n',
};
const run = (program, args) =>
    spawnSync(program, args, { encoding: 'utf8', cwd: directory, maxBuffer: 1 << 26 });
for (const [title, source] of Object.entries(documents)) {
    fs.writeFileSync(path.join(directory, `${title}.litryn`), source);
    const results = [built, moved].map((program, i) => {
        const output = path.join(directory, `${title}-${i}.pdf`);
        const result = run(program, ['compile', `${title}.litryn`, '-o', output]);
        assert.equal(result.status, 0, `${title}: ${result.stderr}`);
        return fs.readFileSync(output);
    });
    assert(results[0].equals(results[1]), `${title}: the same PDF from the moved program`);
    const lost = run(alone, ['compile', `${title}.litryn`, '-o', 'lost.pdf']);
    assert.notEqual(lost.status, 0, `${title}: nothing beside the program`);
    assert.match(lost.stderr, /missing font/);
}

const starter = fs.readFileSync(path.join(checkout, 'examples/starters/editorial.litryn'));
let result = run(moved, ['new', 'made.litryn', '--starter', 'editorial']);
assert.equal(result.status, 0, result.stderr);
assert(fs.readFileSync(path.join(directory, 'made.litryn')).equals(starter));
result = run(alone, ['new', 'lost.litryn', '--starter', 'editorial']);
assert.equal(result.status, 1, result.stderr);

// A link to the program finds what is beside the program.
if (process.platform !== 'win32') {
    const link = path.join(directory, 'link');
    fs.symlinkSync(moved, link);
    result = run(link, ['compile', 'plain.litryn', '-o', 'linked.pdf']);
    assert.equal(result.status, 0, result.stderr);
}
console.log('PASS a program moved with its folder finds its fonts, packs and starters');
