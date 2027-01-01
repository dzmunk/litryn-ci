// Each "not implemented" claim LANGUAGE makes carries a sample, `<!-- refused CODE: SOURCE -->`
// (tools/spec_checks.py requires one per claim): `litryn compile --check` must refuse that source
// with the claimed problem. A problem's code is read from its text, the catalogue's
// (protocol/problems.txt), as `litryn compile` prints it after the file's line and column. A sample
// written to pass and one claiming the wrong code fail, so the check cannot pass vacuously.
//
// Each option a form row (a `| Command | Options | Meaning |` table) names is one the command takes:
// written alone on the command, it is no unknown option (3018). An unknown name in the same place
// must be 3018, so a place that refuses before options are read cannot pass. tools/spec_checks.py
// checks the other way, that each row names every option the value matrix gives its command.
//
// README's examples are whole documents: each compiles as it stands, with no option and no problem.
// argv: litryn CLI.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import path from 'node:path';
import { temporaryDirectory } from './temporary_directory.mjs';

const litryn = path.resolve(process.argv[2]);
const directory = temporaryDirectory('litryn-language-claims-');
const language = await fs.readFile('docs/LANGUAGE.md', 'utf8');
const catalogue = (await fs.readFile('protocol/problems.txt', 'utf8'))
    .split('\n')
    .map((line) => /^(\d+) (?:\[[a-z]+\] )?(.*)$/.exec(line))
    .filter(Boolean)
    .map(([, code, text]) => ({ code: Number(code), text }));

/** The codes of the problems `litryn compile --check` reports for `source`, each matched by the
 * longest catalogue text its message starts with (a hint may follow the text). */
async function problems(name, source, flags = ['--evaluate']) {
    const input = path.join(directory, `${name}.litryn`);
    await fs.writeFile(input, source);
    const result = spawnSync(litryn, ['compile', input, '--check', ...flags], {
        encoding: 'utf8',
    });
    const codes = [];
    for (const line of result.stderr.split('\n')) {
        const message = /^.*\.litryn:\d+:\d+: (?!warning: )(.*)$/.exec(line)?.[1];
        if (message === undefined) continue;
        let best = null;
        for (const entry of catalogue) {
            if (message.startsWith(entry.text) && (!best || entry.text.length > best.text.length)) {
                best = entry;
            }
        }
        codes.push(best ? best.code : message);
    }
    return { status: result.status, codes, stderr: result.stderr };
}

// A table row's `|` divides its cells, so a sample there writes its own `|` as `\|`.
const samples = [...language.matchAll(/<!-- refused (\d+): (.*?) -->/gs)].map((m) => {
    const line = language.slice(0, m.index).split('\n').length;
    const inRow = language.split('\n')[line - 1].startsWith('|');
    const source = inRow ? m[2].replaceAll('\\|', '|') : m[2];
    return { line, code: Number(m[1]), source: source.replaceAll('\\n', '\n') + '\n' };
});
assert(samples.length >= 20, `only ${samples.length} samples: the claims lost them`);
let at = 0;
for (const sample of samples) {
    const found = await problems(`claim-${++at}`, sample.source);
    assert.notEqual(found.status, 0, `LANGUAGE.md:${sample.line}: its sample is not refused`);
    assert(
        found.codes.includes(sample.code),
        `LANGUAGE.md:${sample.line}: its sample is refused with ${found.codes.join(', ')}, ` +
            `not ${sample.code}\n${found.stderr}`,
    );
}
console.log(`PASS each of ${samples.length} not-implemented samples refuses as LANGUAGE claims`);

// Negative controls: a document that composes is no refusal, and a refusal is read as its own
// code, never another the claim names.
const accepted = await problems('control-accepted', '\\paginate(a){Text.}\n');
assert.equal(accepted.status, 0, accepted.stderr);
assert.deepEqual(accepted.codes, []);
const unknown = await problems('control-code', '\\paginate(a){\\nosuch{x}}\n');
assert.notEqual(unknown.status, 0);
assert(unknown.codes.includes(2005) && !unknown.codes.includes(3035), unknown.stderr);
console.log('PASS a composing document and a refusal of another code fail a claim');

const readme = await fs.readFile('README.md', 'utf8');
const examples = [...readme.matchAll(/^```litryn\n(.*?)^```$/gms)];
assert(examples.length, 'README shows no example: its fences were not read');
for (const [k, example] of examples.entries()) {
    const found = await problems(`readme-${k + 1}`, example[1], []);
    const line = readme.slice(0, example.index).split('\n').length;
    assert.equal(found.status, 0, `README.md:${line}: its example is refused\n${found.stderr}`);
    assert.equal(found.stderr, '', `README.md:${line}: its example is warned about`);
}
console.log(`PASS README's examples compile as they stand (${examples.length})`);

// Where each command is written to probe one option, `@` the option: a declaration at the root,
// anything else where its kind belongs, and an object both on a page and in text. A place whose
// unknown option is refused by its form instead (a value's or an atom's) names that code and a
// value its options take, so a known option is no problem there.
const P = '\\page(p, width: 4in, height: 4in)';
const shape = '\\rectangle(width: 1in, height: 1in)';
const text = (body) => `\\paginate(a){${body}}`;
const object = (call) => [`${P}{${call}}`, text(`x\n\n${call}\n\ny`)];
const places = {
    frame: [`${P}{\\frame(@){x}}`],
    image: object('\\image("a.png", @)'),
    rectangle: object('\\rectangle(@)'),
    ellipse: object('\\ellipse(@)'),
    line: object('\\line(@)'),
    path: object('\\path(@){\\move(x: 0in, y: 0in)\\to(x: 1in, y: 1in)}'),
    move: [`${P}{\\path{\\move(@)\\to(x: 1in, y: 1in)}}`],
    to: [`${P}{\\path{\\move(x: 0in, y: 0in)\\to(@)}}`],
    close: [`${P}{\\path{\\move(x: 0in, y: 0in)\\to(x: 1in, y: 0in)\\close(@)}}`],
    union: [`${P}{\\union(@){${shape}}}`],
    intersect: [`${P}{\\intersect(@){${shape}}}`],
    subtract: [`${P}{\\subtract(@){${shape}}}`],
    artwork: [`\\artwork(art, @){${shape}}`],
    choice: [`\\artwork(art, inputs: (side: \\choice(@))){${shape}}`],
    group: object(`\\group(@){${shape}}`),
    'linear-gradient': {
        at: ['\\let(g: \\linear-gradient(@))'],
        unknown: 3061,
        values: { stops: '[black, white]', angle: '90deg' },
        with: { angle: 'stops: [black, white], ' },
    },
    'radial-gradient': {
        at: ['\\let(g: \\radial-gradient(@))'],
        unknown: 3061,
        values: { stops: '[black, white]' },
    },
    tint: {
        at: ['\\let(t: \\tint(@))'],
        unknown: 3059,
        values: { color: 'black, amount: 40%', amount: '40%' },
        with: { amount: 'color: black, ' },
    },
    style: ['\\style(s, @)'],
    font: ['\\font(@)'],
    document: ['\\document(@)'],
    paginate: ['\\paginate(a, @){x}'],
    page: ['\\page(p, @){}'],
    spread: ['\\spread(@){\\page(p){}\\page(q){}}'],
    story: ['\\story(s, @){x}'],
    use: ['\\use(@)'],
    include: { at: ['\\include(@)'], unknown: 3123, values: { file: '"a.litryn"' } },
    heading: [text('\\heading(@){x}')],
    color: [text('\\color(@){x}')],
    format: [text('\\format(@){x}')],
    block: [text('\\block(@){x}')],
    quote: [text('\\quote(@){x}')],
    list: [text('\\list(@){\\item{x}}')],
    item: [text('\\list{\\item(@){x}}')],
    link: [text('\\link(@){x}')],
    ref: [text('\\ref(@)')],
    verb: [text('\\verb(@){x}')],
    verbatim: [text('\\verbatim(@){x}')],
    equation: [text('\\equation(@){x}')],
    figure: [text(`\\figure(@){${shape}}`)],
    caption: [text(`\\figure{${shape}\\caption(@){c}}`)],
    table: [text('\\table(@){\\row{a | b}}')],
    row: [text('\\table{\\row(@){a | b}}')],
    cell: [text('\\table{\\row{\\cell(@){a} | b}}')],
    contents: [text('\\contents(@)')],
    footnote: [text('x\\footnote(@){n}')],
    endnote: [text('x\\endnote(@){n}')],
    endnotes: [text('\\endnotes(@)')],
    space: { at: [text('a\\space(@)b')], unknown: 2, values: { kind: 'thin' } },
    break: [text('a\n\n\\break(@)\n\nb')],
    command: {
        at: ['\\command(@){return 1}\n' + text('x')],
        unknown: 3430,
        values: {
            name: 'k',
            inputs: '(a: number)',
            subject: 'a',
            takes: 'inline',
            returns: 'number',
        },
        with: {
            'no-such-option': 'k, ',
            inputs: 'k, ',
            subject: 'k, inputs: (a: number), ',
            takes: 'k, ',
            returns: 'k, ',
        },
        // A value function has no Lua.
        alone: { value: ['\\command(k, @)\n' + text('x')] },
    },
};

/** Each command a form row names, with the options its Options cell writes for it. In a row of
 * parts (`\\figure` + `\\caption`) what comes before any command named is the first's; in a row
 * of alternatives (`\\link`, `\\ref`) it is every command's; `\\x`: or `\\x` also adds x's own, and
 * "a caption" is the caption's. A parenthesis of words alone, `(`row`, `column`)`, lists values. */
function formOptions() {
    const given = [];
    const lines = language.split('\n');
    let table = false;
    lines.forEach((line, index) => {
        if (/^\| Command \| Options \| Meaning \|/.test(line)) return void (table = true);
        if (!line.startsWith('|')) return void (table = false);
        if (!table || line.startsWith('| ---')) return;
        const [first, cell] = line
            .split(/(?<!\\)\|/)
            .slice(1, 3)
            .map((c) => c.trim());
        const commands = [...first.matchAll(/`\\([a-z-]+)/g)]
            .map((m) => m[1])
            .filter((c) => c in places);
        const parts = cell
            .replace(/a caption /g, '`\\caption`: ')
            .replace(/\((?:`[a-z-]+`(?:, )?)+\)/g, '')
            .split(/`\\([a-z-]+)`(?::| also)/);
        commands.forEach((command, position) => {
            let own = first.includes(' + ') && position > 0 ? '' : parts[0];
            for (let k = 1; k < parts.length; k += 2)
                if (parts[k] === command) own += ' ' + parts[k + 1];
            const options = new Set();
            for (const [, span] of own.matchAll(/`([^`]*)`/g)) {
                for (const part of span.split(/,\s*| or /)) {
                    const name = /^([a-z][a-z0-9-]*)/.exec(part.trim());
                    if (name) options.add(name[1]);
                }
            }
            given.push({ line: index + 1, command, options: [...options] });
        });
    });
    return given;
}

await fs.copyFile('dependencies/harfbuzz/HarfBuzz.png', path.join(directory, 'a.png'));
const forms = formOptions();
assert(forms.length >= 40, `only ${forms.length} commands in form rows: the tables were not read`);
let probes = 0;
const failures = [];
for (const { line, command, options } of forms) {
    const place = Array.isArray(places[command]) ? { at: places[command] } : places[command];
    const unknown = place.unknown ?? 3018;
    const write = (at, option, value) =>
        at.replace('@', (place.with?.[option] ?? '') + `${option}: ${value}`) + '\n';
    for (const at of place.at) {
        const control = await problems(`form-${command}-unknown`, write(at, 'no-such-option', '1'));
        if (!control.codes.includes(unknown)) {
            failures.push(
                `${command}: an unknown option at ${at} is not ${unknown}: ${control.stderr}`,
            );
        }
    }
    for (const option of options) {
        ++probes;
        const value = place.values?.[option] ?? '1';
        let taken = false;
        for (const [k, at] of (place.alone?.[option] ?? place.at).entries()) {
            const found = await problems(
                `form-${command}-${option}-${k}`,
                write(at, option, value),
            );
            taken ||= !found.codes.includes(unknown);
        }
        if (!taken) {
            failures.push(
                `LANGUAGE.md:${line}: \\${command} does not take \`${option}\`, which its form row names`,
            );
        }
    }
}
assert.deepEqual(failures, []);
console.log(`PASS each of ${probes} options the form rows name is one its command takes`);
