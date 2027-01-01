// Compare the executable's vocabulary with the card it ships. Compile each displayed sample
// with its own receiver and project assets, independently of other samples.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { LanguageClient } from './lsp_client.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const litryn = path.resolve(process.argv[2]);
const run = (...args) => spawnSync(litryn, args, { encoding: 'utf8' });
function lookup(...args) {
    const result = run('lookup', ...args);
    assert.equal(result.status, 0, result.stderr);
    assert.equal(result.stderr, '');
    return result.stdout;
}

const card = lookup('--card');
assert.equal(card, await fs.readFile('docs/AI_CARD.md', 'utf8'));
const guide = lookup();
assert(guide.startsWith(card));
const catalogue = guide.slice(card.length);
assert.match(catalogue, /## Built-in commands/);
const names = [...catalogue.matchAll(/^\\([a-z][a-z0-9-]*) /gm)].map((m) => m[1]);
const commands = new Set([...card.matchAll(/\\([a-z][a-z0-9-]*)/g)].map((m) => m[1]));
for (const math of ['sqrt', 'frac']) commands.delete(math);
assert(names.length > 50);
assert.deepEqual([...commands].sort(), names.sort());
const fragments = new Map();
for (const name of names) {
    const answer = lookup(name);
    assert(answer.startsWith('\\' + name), answer);
    assert(answer.includes('Place: '));
    assert(answer.includes('Example\n  \\' + name), name);
    fragments.set(name, answer.split('Example\n  ')[1].trim());
}
assert.equal(lookup('table'), lookup('\\table'));
assert.match(lookup('table'), /column-widths/);
assert.match(fragments.get('table'), /column-align: \[left, right\]/);
assert.match(fragments.get('align'), /^\\align\(center\)/);
assert.match(lookup('image', 'alt'), /picture/);
assert.match(lookup('image', 'width'), /Length/);
assert.match(lookup('heading', 'level'), /Default: 1/);
assert.match(lookup('item'), /inside \\list/);
for (const args of [['unknown'], ['frame', 'bogus'], [''], ['a', 'b', 'c']]) {
    const result = run('lookup', ...args);
    assert.equal(result.status, 2);
    assert.equal(result.stdout, '');
    assert(result.stderr.length);
}
const dir = temporaryDirectory('litryn-card-');
const client = new LanguageClient(litryn);
await client.start();
const uri = pathToFileURL(path.join(dir, 'sample.litryn')).href;
client.open(uri, '\\paginate{\n\\heading{Schedule}\n}');
try {
    const hover = await client.request('textDocument/hover', {
        textDocument: { uri },
        position: { line: 1, character: 2 },
    });
    assert(hover.contents.value.includes(fragments.get('heading')), hover.contents.value);
} finally {
    assert.equal(await client.stop(), 0);
}
await fs.mkdir(path.join(dir, 'images'));
await fs.mkdir(path.join(dir, 'fonts'));
await fs.copyFile('examples/resources/river.png', path.join(dir, 'images/river.png'));
for (const face of ['Regular', 'Bold']) {
    await fs.copyFile(
        'dependencies/fonts/tinos/Tinos-' + face + '.ttf',
        path.join(dir, 'fonts/House-' + face + '.ttf'),
    );
}
const samples = [...card.matchAll(/^~~~litryn\r?\n(.*?)\r?\n~~~$/gms)].map((m) => m[1]);
assert(samples.length >= 10);
assert(samples.some((s) => s.includes('\\line(from: read, to: check')));
assert(samples.some((s) => s.includes('\\align(center)')));
assert(samples.some((s) => /\\image\([^\n]*width: 50%/.test(s)));
const costs = samples.find((s) => s.startsWith('\\table('));
assert.match(costs, /column-align: \[left, right, right\]/);
assert.doesNotMatch(costs, /\\cell\(align:/);
for (const [i, sample] of samples.entries()) {
    let source = sample;
    if (/\\(page|paginate)[({]/.test(sample)) {
        assert(/\\title[({]|\\document\([^)]*\btitle:/.test(sample), sample);
    }
    if (sample.startsWith('\\font('))
        source += '\n\\document(font-family: "House Serif")\n\\paginate{The \\strong{hill}.}';
    else if (sample.startsWith('\\group(')) source = '\\page{\n' + sample + '\n}';
    else if (!/\\(page|paginate)[({]/.test(sample)) source = '\\paginate{\n' + sample + '\n}';
    const file = path.join(dir, i + '.litryn');
    await fs.writeFile(file, source);
    const result = run('compile', file, '--check');
    assert.equal(result.status, 0, source + '\n' + result.stderr);
    assert.equal(result.stderr, '');
}

// Help examples are fragments. Give each one a real receiver and check it independently.
await fs.copyFile('examples/resources/river.png', path.join(dir, 'map.png'));
await fs.copyFile('examples/resources/harbour.jpg', path.join(dir, 'cover.jpg'));
await fs.copyFile(path.join(dir, 'fonts/House-Regular.ttf'), path.join(dir, 'House-Regular.ttf'));
await fs.mkdir(path.join(dir, 'styles'));
await fs.writeFile(path.join(dir, 'styles/house.litryn'), '\\let(edition: "Winter")');
await fs.mkdir(path.join(dir, 'chapters'));
await fs.writeFile(path.join(dir, 'chapters/one.litryn'), '\\paginate{First}');
function inPlace(name, text) {
    const paginate = (body) => '\\paginate{' + body + '}';
    const page = (body) => '\\page{' + body + '}';
    const table = (row) => paginate('\\table(column-widths: [1fr, 1fr, 1fr]){' + row + '}');
    switch (name) {
        case 'document':
        case 'let':
        case 'style':
        case 'command':
        case 'lua':
        case 'use':
            return text + '\n' + paginate('Visit');
        case 'font':
            return text + '\n\\document(font-family: "House")\n' + paginate('Visit');
        case 'page':
        case 'paginate':
        case 'spread':
        case 'include':
            return text;
        case 'story':
            return (
                page(
                    '\\frame(left-column, width: 40mm, height: 40mm) \\frame(right-column, x: 50mm, width: 40mm, height: 40mm)',
                ) +
                '\n' +
                text
            );
        case 'frame':
        case 'group':
        case 'image':
        case 'rectangle':
        case 'ellipse':
        case 'path':
        case 'union':
        case 'intersect':
        case 'subtract':
            return page(text);
        case 'line':
            return page(
                '\\frame(draft, width: 20mm, height: 9mm){Draft} \\frame(print, x: 50mm, width: 20mm, height: 9mm){Print} ' +
                    text,
            );
        case 'move':
            return page('\\path{' + text + ' \\to(x: 12mm,y: 5mm)}');
        case 'to':
        case 'close':
            return page('\\path{\\move(x: 0mm, y: 1mm) \\to(x: 5mm, y: 10mm) ' + text + '}');
        case 'artwork':
            return text + '\n' + page('\\dot');
        case 'body':
            return (
                '\\artwork(box){\\frame(width: 40mm, height: 10mm){' +
                text +
                '}}\n' +
                page('\\box{Address}')
            );
        case 'choice':
            return (
                '\\artwork(dot, inputs: (kind: ' +
                text +
                ')){\\ellipse(width: 3mm,height: 3mm,fill: black)}\n' +
                page('\\dot')
            );
        case 'tint':
        case 'linear-gradient':
        case 'radial-gradient':
            return page('\\rectangle(width: 10mm, height: 20mm, fill: ' + text + ')');
        case 'item':
            return paginate('\\list{' + text + '}');
        case 'ref':
            return paginate('\\heading(costs){Costs}\nSee ' + text + '.');
        case 'caption':
            return paginate('\\figure{' + fragments.get('image') + ' ' + text + '}');
        case 'row':
            return table(text);
        case 'cell':
            return table('\\row{' + text + ' | £4}');
        case 'contents':
            return paginate(text + '\n\\heading{Soup}\nToday');
        case 'endnote':
            return paginate('Dates' + text + '\n\\endnotes');
        case 'endnotes':
            return paginate('Dates\\endnote{May}\n' + text);
        case 'space':
        case 'newline':
        case 'tab':
        case 'footnote':
            return paginate('First' + text + ' Second');
        case 'break':
        case 'blankline':
            return paginate('First\n\n' + text + '\n\nSecond');
        default:
            return paginate(text);
    }
}
const errors = [];
for (const [name, text] of fragments) {
    const file = path.join(dir, name + '.litryn');
    await fs.writeFile(file, inPlace(name, text));
    const result = run('compile', file, '--check', ...(name === 'lua' ? ['--evaluate'] : []));
    if (result.status !== 0) errors.push(result.stderr || name);
}
assert.equal(errors.length, 0, errors.join('\n'));
