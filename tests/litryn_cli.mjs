// `litryn` at the command line as a person meets it (PUBLISHING_SDK "Compile flags and rendering
// entry points", VALIDATION "Standalone compile"): a document composes with no font option,
// in the release's default family or a catalogue family it names.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { spawn, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { temporaryDirectory } from './temporary_directory.mjs';
import { pdfGlyphs, pdfText } from './pdf_streams.mjs';

const litryn = path.resolve(process.argv[2]);
const directory = temporaryDirectory('litryn-cli-');
const run = (args, options = {}) =>
    spawnSync(litryn, args, { encoding: 'utf8', cwd: directory, ...options });
const write = async (name, text) => {
    const at = path.join(directory, name);
    await fs.mkdir(path.dirname(at), { recursive: true });
    await fs.writeFile(at, text);
    return at;
};
const exists = (at) =>
    fs.stat(at).then(
        () => true,
        () => false,
    );

// A shape half off its page is written whole; the PDF's media box is the page and its bleed, so
// a viewer and a printer keep only what lies within the bleed.
{
    await write(
        'off-page.litryn',
        '\\page(p, width: 4in, height: 4in, bleed: 3mm){\\rectangle(x: -1in, y: 1in, width: 2in, height: 1in, fill: black)}\n',
    );
    const result = run(['compile', 'off-page.litryn', '-o', 'off-page.pdf']);
    assert.equal(result.status, 0, result.stderr);
    assert.equal(result.stderr, '', 'a shape past its bleed gives no warning');
    const pdf = pdfText(await fs.readFile(path.join(directory, 'off-page.pdf')));
    assert.match(pdf, /\/MediaBox \[-8\.50393701 -8\.50393701 296\.50393701 296\.50393701 \]/);
    assert.match(pdf, /\/TrimBox \[0 0 288 288 \]/);
}

// In a body that holds parts and no text a comment stands behind its opening brace, behind any part
// and before its closing brace (LANGUAGE "Comments and escapes"): the PDF is that without it.
{
    const shape = (x) => `\\rectangle(x: ${x}mm, y: 5mm, width: 9mm, height: 9mm, fill: red)`;
    const outline = (x) => `\\rectangle(x: ${x}mm, y: 5mm, width: 9mm, height: 9mm)`;
    const page = (id, body) => `\\page(${id}, width: 100mm, height: 100mm){${body}}`;
    const onPage = (body) => page('p', body);
    const inText = (body) => `\\paginate(t){Before.\n\n${body}\n\nAfter.}`;
    const alone = (body) => body;
    const bodies = [
        ['\\page(p, width: 100mm, height: 100mm)', [shape(5), shape(30)], alone],
        ['\\spread', [page('p', shape(5)), page('q', shape(30))], alone],
        ['\\group(opacity: 50%)', [shape(5), shape(30)], onPage],
        [
            '\\artwork(art)',
            [shape(5), shape(30)],
            (body) => `${body}\n${onPage('\\art(x: 5mm, y: 5mm)')}`,
        ],
        ['\\list', ['\\item{One}', '\\item{Two}'], inText],
        ['\\table', ['\\row{a | b}', '\\row{c | d}'], inText],
        ['\\figure', ['\\rectangle(width: 9mm, height: 9mm)', '\\caption{A.}'], inText],
        [
            '\\path(x: 5mm, y: 5mm, fill: red)',
            ['\\to(x: 50pt, y: 0pt)', '\\to(x: 50pt, y: 50pt)', '\\close'],
            onPage,
        ],
        ...['union', 'intersect', 'subtract'].map((name) => [
            `\\${name}(fill: red)`,
            [outline(5), outline(9)],
            onPage,
        ]),
    ];
    const pdf = async (name, source) => {
        await write(`${name}.litryn`, `${source}\n`);
        const result = run(['compile', `${name}.litryn`, '-o', `${name}.pdf`]);
        assert.equal(result.status, 0, `${source}\n${result.stderr}`);
        return fs.readFile(path.join(directory, `${name}.pdf`));
    };
    for (const [at, [call, parts, document]] of bodies.entries()) {
        const plain = await pdf(`parts-${at}`, document(`${call}{\n${parts.join('\n')}\n}`));
        const lines = parts.map((part) => `${part} -- not \\item{x} | or }\n`).join('');
        const noted = document(`${call}{ --first\n${lines}--last\n}`);
        assert(plain.equals(await pdf(`noted-${at}`, noted)), `not as without comments: ${noted}`);
    }
}

// No font option: a document declaring no \font is set in the release's default family, read
// from the build's own release data, and a catalogue family it names composes too.
{
    await write('hello.litryn', '\\paginate{Hello.}\n');
    let result = run(['compile', 'hello.litryn', '-o', 'hello.pdf']);
    assert.equal(result.status, 0, result.stderr);
    const plain = await fs.readFile(path.join(directory, 'hello.pdf'));
    assert(plain.subarray(0, 5).equals(Buffer.from('%PDF-')));
    // --font-dir names the same faces elsewhere: the same bytes.
    const copy = path.join(directory, 'faces');
    await fs.mkdir(copy);
    for (const face of ['Regular', 'Bold', 'Italic', 'BoldItalic'])
        await fs.copyFile(
            path.resolve(`dependencies/fonts/tinos/Tinos-${face}.ttf`),
            path.join(copy, `Tinos-${face}.ttf`),
        );
    result = run(['compile', 'hello.litryn', '-o', 'copied.pdf', '--font-dir', copy]);
    assert.equal(result.status, 0, result.stderr);
    assert(plain.equals(await fs.readFile(path.join(directory, 'copied.pdf'))));
    // A directory without the faces is a missing dependency, named.
    result = run(['compile', 'hello.litryn', '-o', 'none.pdf', '--font-dir', directory]);
    assert.equal(result.status, 5, result.stderr);
    assert.match(result.stderr, /missing font: cannot read .*Tinos-Regular\.ttf/);
    assert.equal(await exists(path.join(directory, 'none.pdf')), false);

    await write(
        'catalogue.litryn',
        '\\style(body, font-family: "Source Serif 4")\n\\document(style: body)\n' +
            '\\paginate{Hello, catalogue.}\n',
    );
    result = run(['compile', 'catalogue.litryn', '-o', 'catalogue.pdf']);
    assert.equal(result.status, 0, result.stderr);
    assert.notDeepEqual(await fs.readFile(path.join(directory, 'catalogue.pdf')), plain);
}

// Quiet: a run that succeeds prints nothing; --verbose says what it used, and warnings print
// whatever is asked.
{
    let result = run(['compile', 'hello.litryn', '-o', 'quiet.pdf']);
    assert.equal(result.status, 0, result.stderr);
    assert.equal(result.stdout, '');
    assert.equal(result.stderr, '');
    result = run(['compile', 'hello.litryn', '-o', 'quiet.pdf', '--verbose']);
    assert.equal(result.status, 0, result.stderr);
    assert.match(result.stderr, /^litryn compile: exit=0 family=Tinos .*pages=1 .*format=pdf/);
    result = run([
        'compile',
        'hello.litryn',
        '-o',
        'quiet.pdf',
        '--embedding-licensed',
        'ab'.repeat(32),
    ]);
    assert.equal(result.status, 0, result.stderr);
    assert.match(result.stderr, /^litryn compile: warning: --embedding-licensed .* names no font/);
    assert.doesNotMatch(result.stderr, /exit=/);
    result = run(['compile', 'hello.litryn', '--check', '--json']);
    assert.equal(result.stderr, '');
    assert.equal(JSON.parse(result.stdout).pages, 1);
}

// --json's names and messages read as they are written, whatever their letters.
{
    const name = 'Übung – 10 €.litryn';
    const at = path.join(directory, name);
    const bytes = Buffer.concat([
        Buffer.from('\\paginate{Gr'),
        Buffer.from([0xfc]), // Latin-1's ü, which the message spells.
        Buffer.from('n.}\n'),
    ]);
    await fs.writeFile(at, bytes);
    const result = run(['compile', name, '--check', '--json']);
    assert.equal(result.status, 3, result.stderr);
    const report = JSON.parse(result.stdout);
    assert.equal(report.input, name);
    const { message } = report.diagnostics[0];
    assert.match(message, /ü/);
    assert(result.stderr.includes(message), 'the message stderr gives');
}

// The output is named after the input, beside it, unless -o names it; --check writes nothing, and
// -o - writes to standard output in the format --format names.
{
    await write('notes/notes.litryn', '\\paginate{Notes.}\n');
    const beside = (name) => exists(path.join(directory, 'notes', name));
    let result = run(['compile', 'notes/notes.litryn']);
    assert.equal(result.status, 0, result.stderr);
    assert.equal(result.stderr, '');
    assert(await beside('notes.pdf'), 'notes.litryn writes notes.pdf beside it');
    assert.equal(
        await exists(path.join(directory, 'notes.pdf')),
        false,
        'not in the directory run in',
    );
    const pdf = await fs.readFile(path.join(directory, 'notes', 'notes.pdf'));
    for (const [format, name] of [
        ['svg', 'notes.svg'],
        ['facts', 'notes.ltf'],
    ]) {
        result = run(['compile', 'notes/notes.litryn', '--format', format]);
        assert.equal(result.status, 0, result.stderr);
        assert(await beside(name), name);
    }
    await write('notes/plain', '\\paginate{Plain.}\n');
    assert.equal(run(['compile', 'notes/plain']).status, 0);
    assert(await beside('plain.pdf'), 'any other name takes the extension after it');
    await write('notes/checked.litryn', '\\paginate{Checked.}\n');
    assert.equal(run(['compile', 'notes/checked.litryn', '--check']).status, 0);
    assert.equal(await beside('checked.pdf'), false, '--check writes nothing');
    result = run(['compile', 'notes/checked.litryn', '-o', 'elsewhere.pdf']);
    assert.equal(result.status, 0, result.stderr);
    assert(await exists(path.join(directory, 'elsewhere.pdf')));
    assert.equal(await beside('checked.pdf'), false, '-o names the output');
    // Standard output: the same bytes, and nothing else on it.
    result = spawnSync(litryn, ['compile', 'notes/notes.litryn', '-o', '-', '--format', 'pdf'], {
        cwd: directory,
        maxBuffer: 1 << 26,
    });
    assert.equal(result.status, 0, String(result.stderr));
    assert(result.stdout.equals(pdf), 'the PDF on standard output is the file');
    result = run(['compile', 'notes/notes.litryn', '-o', '-']);
    assert.equal(result.status, 2);
    assert.match(result.stderr, /-o - writes to standard output and needs --format/);
    result = run(['compile', 'notes/notes.litryn', '-o', '-', '--format', 'pdf', '--json']);
    assert.equal(result.status, 2);
    assert.equal(result.stdout, '');
}

// A located problem shows its line with a caret under its range. Columns count bytes; the excerpt
// keeps a tab, gives a wide character two places and a malformed byte one (U+FFFD).
{
    const excerpt = async (name, text) => {
        await write(name, text);
        const result = run(['compile', name, '--check']);
        assert.notEqual(result.status, 0);
        return result.stderr.split('\n');
    };
    let lines = await excerpt('tab.litryn', '\\paginate{\n\tTab \\strng{a}\n}\n');
    assert.match(lines[0], /^tab\.litryn:2:6: /);
    assert.equal(lines[1], '    2 | \tTab \\strng{a}');
    assert.equal(lines[2], '      | \t    ^~~~~~~~~');
    lines = await excerpt('wide.litryn', '\\paginate{\n漢字 \\strng{a}\n}\n');
    assert.match(lines[0], /^wide\.litryn:2:8: /, 'the column counts bytes');
    assert.equal(lines[1], '    2 | 漢字 \\strng{a}');
    assert.equal(lines[2], '      |      ^~~~~~~~~');
    await fs.writeFile(
        path.join(directory, 'malformed.litryn'),
        Buffer.concat([Buffer.from('\\let(x'), Buffer.from([0xff]), Buffer.from(': 1pt)\n')]),
    );
    lines = run(['compile', 'malformed.litryn', '--check']).stderr.split('\n');
    assert.match(lines[0], /^malformed\.litryn:1:7: /);
    assert.equal(lines[1], '    1 | \\let(x\ufffd: 1pt)');
    assert.equal(lines[2], '      |       ^');
    // Each run of bytes that are not text is a problem at its first byte, saying what Latin-1
    // reads it as; the document composes, each run one U+FFFD, and is written with
    // --allow-problems.
    await fs.writeFile(
        path.join(directory, 'latin.litryn'),
        Buffer.concat([
            Buffer.from('\\paginate{Caf'),
            Buffer.from([0xe9]),
            Buffer.from(' and \\emph{na'),
            Buffer.from([0xef]),
            Buffer.from('ve}}\n'),
        ]),
    );
    const latin = run(['compile', 'latin.litryn', '--check']);
    assert.equal(latin.status, 3);
    lines = latin.stderr.split('\n');
    assert.match(
        lines[0],
        /^latin\.litryn:1:14: these bytes are not text: .*; did you mean `é`\?$/,
    );
    assert.equal(lines[1], '    1 | \\paginate{Caf\ufffd and \\emph{na\ufffdve}}');
    assert.equal(lines[2], '      |              ^');
    assert.match(
        lines[3],
        /^latin\.litryn:1:28: these bytes are not text: .*; did you mean `ï`\?$/,
    );
    assert.match(lines.at(-2), /^litryn compile: 2 problems: the document composes/);
    assert.equal(run(['compile', 'latin.litryn', '--check', '--allow-problems']).status, 0);
    // A run in a value is that value's error: its option is left out, the problem at the run,
    // and the document composes. In text a run stands as one U+FFFD wherever text is set.
    const values = [
        ['\\document(title: "Caf\xe9")\n\\paginate{Hi}\n', 22],
        ['\\let(greeting: "Caf\xe9")\n\\paginate{Hi}\n', 20],
        ['\\style(body, font-family: "Ti\xe9nos")\n\\paginate(text-style: body){Hi}\n', 30],
        ['\\style(for: \\list, marker: "\xe9")\n\\paginate{\\list{\\item{one}}}\n', 29],
        ['\\style(for: \\heading, numbering: "\xe9{n}")\n\\paginate{\\heading{One}}\n', 35],
        ['\\paginate{A \\link("https://ex\xe9mple.org"){link}}\n', 30],
        ['\\paginate{\\color("sp\xe9t"){x}}\n', 21],
        ['\\paginate{\\verb{a\xe9b}}\n', 18],
        ['\\paginate{\\verb{a\x1b\x7fb}}\n', 18],
        ['\\paginate{a \x00 b}\n', 13],
        ['\\paginate{a \\(\\text{n\xe9}\\) b}\n', 22],
        // Whether the face has a glyph for U+FFFD or not.
        ['\\paginate{\\format(font-family: "Source Serif 4"){a\xe9\x01b}}\n', 51],
        ['\\paginate{\\contents\n\n\\heading{Caf\x01}}\n', 13],
        ['\\paginate{x\\footnote{n\xe9}}\n', 23],
        ['\\paginate{x^{\xe9}}\n', 14],
        ['\\paginate{\\contents\n\n\\heading{Caf\xe9}}\n', 13],
        ['\\paginate{\\figure{\\image("river.png", alt: "a\xe9")}}\n', 46],
    ];
    await fs.copyFile(
        path.resolve('examples/starters/images/river.png'),
        path.join(directory, 'river.png'),
    );
    for (const [text, column] of values) {
        await fs.writeFile(path.join(directory, 'value.litryn'), Buffer.from(text, 'latin1'));
        const result = run(['compile', 'value.litryn', '--check']);
        assert.equal(result.status, 3, text);
        const problems = result.stderr.split('\n').filter((line) => /^value\.litryn:/.test(line));
        assert.equal(problems.length, 1, `${text}\n${result.stderr}`);
        assert.match(problems[0], /^value\.litryn:\d+:(\d+): these bytes are not text: /);
        assert.equal(Number(problems[0].split(':')[2]), column, `${text}\n${result.stderr}`);
        const allowed = run(['compile', 'value.litryn', '--check', '--allow-problems']);
        assert.equal(allowed.status, 0, `${text}\n${allowed.stderr}`);
    }
    // A path naming an included file names none when it holds such a run: the file is left out, as
    // a missing one is, the problem at the run.
    await fs.writeFile(
        path.join(directory, 'include.litryn'),
        Buffer.from('\\include("a\xe9.litryn")\n\\paginate{Hi}\n', 'latin1'),
    );
    for (const allowed of [false, true]) {
        const included = run([
            ...['compile', 'include.litryn', '--check'],
            ...(allowed ? ['--allow-problems'] : []),
        ]);
        assert.equal(included.status, allowed ? 0 : 3);
        assert.match(included.stderr, /^include\.litryn:1:12: .*these bytes are not text: /);
    }
    // A long line shows the part round the problem, cut where an ellipsis stands.
    const words = (word) => `${word} `.repeat(150);
    lines = await excerpt('long.litryn', `\\paginate{${words('ab')}\\strng{x} ${words('cd')}}\n`);
    assert.match(lines[0], /^long\.litryn:1:461: /);
    assert.equal(lines[1], `    1 | …${'ab '.repeat(40)}\\strng{x} ${words('cd').slice(0, 230)}…`);
    assert.equal(lines[2], `      |  ${' '.repeat(120)}^~~~~~~~~`);
}

// A name that names nothing suggests the closest current name in scope: a built-in or declared
// command, an option of the command it is written in, a declared style or shared value, a paint,
// the id of an element, a page, a frame or a text, a maths name. Nothing is suggested when no name
// is close.
{
    const suggests = async (text, expected, ...options) => {
        await write('suggest.litryn', text);
        const result = run(['compile', 'suggest.litryn', '--check', ...options]);
        assert.notEqual(result.status, 0);
        const problems = result.stderr
            .split('\n')
            .filter((line) => /^suggest\.litryn:\d+:\d+: (?!warning)/.test(line));
        const meant = problems.filter((line) => line.includes('did you mean'));
        assert(problems.length && meant.length === (expected ? 1 : 0), result.stderr);
        if (expected) assert(meant[0].endsWith(`; did you mean \`${expected}\`?`), meant[0]);
    };
    await suggests('\\paginate{Hello \\strng{world}.}\n', '\\strong');
    await suggests('\\paginate{\\Strong{x}}\n', '\\strong');
    await suggests('\\paginate{\\zzzzzz{x}}\n', null);
    await suggests('\\paginate{\\format(font-wieght: 700){x}}\n', 'font-weight');
    await suggests('\\style(body, font-size: 11pt)\n\\paginate{\\block(bdy){x}}\n', 'body');
    // Every option the value matrix gives a command, its x, y, width and height too.
    await suggests('\\style(body, font-sise: 12pt)\n\\paginate{\\block(body){x}}\n', 'font-size');
    await suggests('\\paginate{\\heading(font-sise: 20pt){x}}\n', 'font-size');
    await suggests(
        '\\page(p, width: 8in, height: 9in){\\rectangle(width: 1in, hieght: 1in, fill: black)}\n',
        'height',
    );
    await suggests('\\page(p, width: 8in, height: 9in){\\group(x: 1in, yy: 1in){}}\n', 'y');
    await suggests('\\font("F", sha265: "0", file: "f.ttf")\n\\paginate{x}\n', 'sha256');
    await suggests('\\let(gap: 4pt)\n\\paginate(t, margin: gapp * 2){x}\n', 'gap');
    await suggests(
        '\\let(accent: (r: 200, g: 0, b: 0))\n\\paginate{\\format(color: acent){x}}\n',
        'accent',
    );
    await suggests('\\paginate{\\format(color: blak){x}}\n', 'black');
    await suggests('\\paginate{\\heading(weir){The weir} See \\ref(wier).}\n', 'weir');
    await suggests(
        '\\paginate{See \\ref(show: page, target: bdoy).}\n\\paginate(body){x}\n',
        'body',
    );
    await suggests('\\paginate(notes){See \\link(note){these}.}\n', 'notes');
    await suggests('\\paginate{\\heading(weir){The weir} See \\ref(bridge).}\n', null);
    // A call in a value to no command takes a close command's name.
    await suggests(
        '\\style(body, color: \\tnit(black, 50%))\n\\paginate{\\block(body){x}}\n',
        '\\tint',
    );
    // Names of any length: a style, a declared command and its input past 64 bytes are
    // suggested whole, and a long option's takers are named whole.
    const long = 'house-' + 'very-long-name-'.repeat(6) + 'style';
    await suggests(
        `\\style(${long}, font-size: 11pt)\n\\paginate{\\block(${long.slice(0, -1)}){x}}\n`,
        long,
    );
    const command = 'emphasis-' + 'quite-long-part-'.repeat(5) + 'end';
    await suggests(
        `\\command(${command}, inputs: (${long}: 1pt)){ return body }\n` +
            `\\paginate{\\${command.slice(0, -1)}{x}}\n`,
        `\\${command}`,
        '--evaluate',
    );
    await suggests(
        `\\command(${command}, inputs: (${long}: 1pt)){ return body }\n` +
            `\\paginate{\\${command}(${long.slice(1)}: 2pt){x}}\n`,
        long,
        '--evaluate',
    );
    await write(
        'long-takers.litryn',
        `\\command(${command}, inputs: (${long}: 1pt)){ return body }\n` +
            `\\paginate(${long}: 2pt){x}\n`,
    );
    assert.match(
        run(['compile', 'long-takers.litryn', '--check', '--evaluate']).stderr,
        new RegExp(`; \`${long}\` is an option of \`\\\\${command}\`\n`),
    );
    // What the document names is looked through where a file it includes is not whole: both are
    // told, and the run is refused for them.
    await write('unclosed.litryn', '\\paginate(other){\\strong{x}\n');
    await write(
        'beside.litryn',
        '\\include("unclosed.litryn")\n\\paginate{\\heading(weir, wide){The weir}}\n',
    );
    const beside = run(['compile', 'beside.litryn', '--check']);
    assert.match(beside.stderr, /^unclosed\.litryn:2:1: .*\n(.*\n)*beside\.litryn:2:26: /);
    assert.doesNotMatch(beside.stderr, /out of memory/);
    assert.equal(beside.status, 3);
    // An option no close one renames says which commands take it.
    await write('takers.litryn', '\\paginate(font-weight: 700){x}\n');
    assert.match(
        run(['compile', 'takers.litryn', '--check']).stderr,
        /; `font-weight` is an option of `\\author`, `\\block`, `\\caption` and others\n/,
    );
    // A value its option refuses says what the option takes, from its value matrix row.
    await write('takes.litryn', '\\style(s, space-before: -1pt)\n\\paginate{\\block(s){x}}\n');
    assert.match(
        run(['compile', 'takes.litryn', '--check']).stderr,
        /; `space-before` takes a nonnegative Length, absolute or in em of the paragraph's own font size/,
    );
    await write(
        'takes-record.litryn',
        '\\style(s, word-spacing: (min: 200%))\n\\paginate{\\block(s){x}}\n',
    );
    assert.match(
        run(['compile', 'takes-record.litryn', '--check']).stderr,
        /; `min` in `word-spacing` takes a Ratio/,
    );
    // The document's own composition options say the same, at the value.
    for (const [option, at, takes] of [
        ['align: sideways', 18, '`align` takes the Symbol start'],
        ['hyphenate: maybe', 22, '`hyphenate` takes a Boolean'],
        ['word-spacing: (min: 200%)', 31, '`min` in `word-spacing` takes a Ratio'],
    ]) {
        await write('takes-document.litryn', `\\document(${option})\n\\paginate{x}\n`);
        const said = run(['compile', 'takes-document.litryn', '--check']).stderr;
        assert(
            said.startsWith(
                `takes-document.litryn:1:${at}: this option does not take this value: it is of another kind, or out of range; ${takes}`,
            ),
            said,
        );
    }
    // An option of a declared command is one of its inputs.
    await suggests(
        '\\command(shout, inputs: (level: 1), takes: inline){ return body }\n' +
            '\\paginate{\\shout(levle: 2){x}}\n',
        'level',
        '--evaluate',
    );
    await suggests('\\paginate{\\( \\sqr{x} \\)}\n', '\\sqrt');
    // A command the document declares is in scope as a built-in one is.
    await suggests(
        '\\command(shout, takes: inline){ return body }\n\\paginate{\\shuot{x}}\n',
        '\\shout',
        '--evaluate',
    );
}

// Help is written for the person using it: its options grouped, the exit statuses listed, no
// internal term or path of the source tree.
{
    const top = run(['--help']);
    assert.equal(top.status, 0);
    assert.match(top.stdout, /^Usage: litryn compile FILE/);
    assert.match(top.stdout, /^ +litryn new FILE \[--starter NAME\]/m);
    const fresh = run(['new', '--help']);
    assert.equal(fresh.status, 0);
    for (const line of [...top.stdout.split('\n'), ...fresh.stdout.split('\n')])
        assert(line.length <= 90, line);
    const help = run(['compile', '--help']);
    assert.equal(help.status, 0);
    let at = 0;
    for (const group of [
        'Output:',
        'Fonts:',
        'Trust:',
        'Reproducibility and proof:',
        'Diagnostics:',
        'Exit status:',
    ]) {
        const found = help.stdout.indexOf(`\n${group}\n`, at);
        assert(found > at, `${group} in order`);
        at = found;
    }
    for (const internal of [
        /Content/,
        /receiver/i,
        /profile identity/i,
        /LANGUAGE/,
        /Selection/,
        /tools\//,
        /dependencies\//,
        /\.py\b/,
    ])
        assert.doesNotMatch(help.stdout, internal);
    for (const line of help.stdout.split('\n')) assert(line.length <= 90, line);
    assert.equal(run(['compile']).status, 2);
    assert.equal(run(['frobnicate']).status, 2);
}

// litryn new: FILE a copy of one of the editor's starters, blank unless --starter names another,
// with the images it shows beside it; with no FILE, the starters listed. A file is never
// replaced, and a name no starter has suggests the closest.
{
    const starters = path.resolve('examples/starters');
    let result = run(['new']);
    assert.equal(result.status, 0);
    for (const name of ['blank', 'book', 'editorial', 'fixed-page', 'report'])
        assert.match(result.stdout, new RegExp(`^  ${name}\\b`, 'm'));
    // Each with the description the editor's File > New shows: one catalogue for both.
    const catalogue = JSON.parse(await fs.readFile(path.join(starters, 'starters.json'), 'utf8'));
    for (const starter of catalogue)
        assert(result.stdout.includes(`  ${starter.id.padEnd(12)}${starter.description}\n`));
    result = run(['new', 'started/plain.litryn']);
    assert.equal(result.status, 0, result.stderr);
    assert.equal(result.stdout + result.stderr, '');
    assert.deepEqual(
        await fs.readFile(path.join(directory, 'started/plain.litryn')),
        await fs.readFile(path.join(starters, 'blank.litryn')),
    );
    result = run(['new', 'started/cover.litryn', '--starter', 'editorial']);
    assert.equal(result.status, 0, result.stderr);
    assert.deepEqual(
        await fs.readFile(path.join(directory, 'started/cover.litryn')),
        await fs.readFile(path.join(starters, 'editorial.litryn')),
    );
    assert.deepEqual(
        await fs.readFile(path.join(directory, 'started/images/river.png')),
        await fs.readFile(path.join(starters, 'images/river.png')),
    );
    // The copy composes as it stands, its image beside it.
    result = run(['compile', 'started/cover.litryn']);
    assert.equal(result.status, 0, result.stderr);
    assert(await exists(path.join(directory, 'started/cover.pdf')));
    // A second copy beside it keeps the image there, the same bytes.
    assert.equal(run(['new', 'started/again.litryn', '--starter', 'editorial']).status, 0);
    // Never replaced: the file, or an image of other bytes.
    result = run(['new', 'started/plain.litryn', '--starter', 'report']);
    assert.equal(result.status, 2);
    assert.match(result.stderr, /FILE exists, and is never replaced/);
    await fs.writeFile(path.join(directory, 'started/images/river.png'), 'other');
    result = run(['new', 'started/third.litryn', '--starter', 'editorial']);
    assert.equal(result.status, 2);
    assert.equal(await exists(path.join(directory, 'started/third.litryn')), false);
    result = run(['new', 'started/typo.litryn', '--starter', 'reprot']);
    assert.equal(result.status, 2);
    assert.match(result.stderr, /no starter is named reprot; did you mean `report`\?/);
    assert.equal(await exists(path.join(directory, 'started/typo.litryn')), false);
    // A path of any length the system takes, its images beside it; one past what the system
    // takes is a file that cannot be written, never a fault.
    const deep = `started/${'d'.repeat(200)}/${'e'.repeat(200)}/cover.litryn`;
    result = run(['new', deep, '--starter', 'editorial']);
    assert.equal(result.status, 0, result.stderr);
    assert.deepEqual(
        await fs.readFile(path.join(directory, path.dirname(deep), 'images/river.png')),
        await fs.readFile(path.join(starters, 'images/river.png')),
    );
    // Windows takes a whole path longer than a command line can carry: there, a name past the
    // 255 characters its file systems take.
    const past =
        process.platform === 'win32'
            ? `started/${'p'.repeat(300)}/x.litryn`
            : `started/${Array.from({ length: 20 }, () => 'p'.repeat(250)).join('/')}/x.litryn`;
    result = run(['new', past]);
    assert.equal(result.status, 1, result.stderr);
    assert.match(result.stderr, /cannot write/);
}

// An HTML folder's digest is of all its files, as PUBLISHING_SDK describes it, and its size theirs: a
// change in the style sheet alone is another output, and the same output in another folder the same.
{
    await fs.mkdir(path.join(directory, 'web'));
    await fs.copyFile(
        path.resolve('examples/starters/images/river.png'),
        path.join(directory, 'web/river.png'),
    );
    const folder = async (name, colour) => {
        await write(
            'web/book.litryn',
            `\\style(note, color: ${colour})\n\\paginate{\\block(note){A note.}\n\n` +
                '\\figure{\\image("river.png", alt: "The river", width: 2in)}}\n',
        );
        const result = run([
            'compile',
            'web/book.litryn',
            '--format',
            'html',
            '--json',
            '-o',
            `web/${name}`,
        ]);
        assert.equal(result.status, 0, result.stderr);
        const at = path.join(directory, 'web', name);
        const listed = await fs.readdir(at, { recursive: true, withFileTypes: true });
        const files = listed
            .filter((entry) => entry.isFile())
            .map((entry) =>
                path
                    .relative(at, path.join(entry.parentPath, entry.name))
                    .replaceAll(path.sep, '/'),
            )
            .sort();
        const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');
        let lines = '',
            size = 0;
        for (const file of files) {
            const bytes = await fs.readFile(path.join(at, file));
            lines += `${file} ${bytes.length} ${sha256(bytes)}\n`;
            size += bytes.length;
        }
        const { outputBytes, outputSha256 } = JSON.parse(result.stdout);
        assert.equal(outputSha256, sha256(lines), name);
        assert.equal(outputBytes, size, name);
        return {
            files,
            digest: outputSha256,
            index: await fs.readFile(path.join(at, 'index.html')),
        };
    };
    const black = await folder('black', 'black');
    assert(black.files.includes('style.css') && black.files.some((file) => /^images\//.test(file)));
    assert.equal((await folder('again', 'black')).digest, black.digest);
    const red = await folder('red', 'red');
    assert.deepEqual(red.index, black.index, 'only the style sheet differs');
    assert.notEqual(red.digest, black.digest);
}

// --watch: one line a run; a save of the input or of a file it read runs it again. Driven by
// the lines it prints, each change made once the run before it has said it is watching.
const watch = (name) => {
    const watcher = spawn(litryn, ['compile', name, '--watch'], { cwd: directory });
    let out = '',
        err = '';
    const waiting = [];
    watcher.stdout.on('data', (chunk) => {
        out += chunk;
        for (const wait of waiting.splice(0)) wait();
    });
    watcher.stderr.on('data', (chunk) => {
        err += chunk;
        for (const wait of waiting.splice(0)) wait();
    });
    const until = async (holds, what) => {
        const deadline = Date.now() + 30000;
        while (!holds()) {
            assert(Date.now() < deadline, `${what} within 30 s: ${out} ${err}`);
            await new Promise((resolve) => {
                waiting.push(resolve);
                setTimeout(resolve, 500);
            });
        }
    };
    const lines = () => out.split('\n').filter(Boolean);
    return {
        lines,
        line: async (count) => {
            await until(() => lines().length >= count, `run ${count}`);
            return lines()[count - 1];
        },
        // The last run's line, once it is this: a run may come between two steps of a change.
        last: (pattern) => until(() => pattern.test(lines().at(-1)), pattern),
        // Its problems, on their own pipe, may arrive after the line that follows them.
        said: (pattern) => until(() => pattern.test(err), pattern),
        kill: () => watcher.kill(),
    };
};
const still = () => new Promise((resolve) => setTimeout(resolve, 1500));
// Renames a watched file as editors save. On Windows a scanner may hold a new file a moment, and
// an editor tries the rename again.
const rename = async (from, to) => {
    for (const deadline = Date.now() + 10000; ; ) {
        try {
            return await fs.rename(
                path.join(directory, 'watched', from),
                path.join(directory, 'watched', to),
            );
        } catch (error) {
            if (!['EPERM', 'EACCES', 'EBUSY'].includes(error.code) || Date.now() > deadline)
                throw error;
            await new Promise((resolve) => setTimeout(resolve, 100));
        }
    }
};
{
    await write('watched/main.litryn', '\\paginate(main){Main.}\n\\include("part.litryn")\n');
    await write('watched/part.litryn', '\\paginate(part){Part.}\n');
    const { lines, line, said, kill } = watch('watched/main.litryn');
    try {
        assert.match(
            await line(1),
            /^\d\d:\d\d:\d\d watched\/main\.litryn: wrote watched\/main\.pdf, 2 pages; watching 2 files$/,
        );
        // The included file changes: a problem, said above the line, nothing written.
        await write('watched/part.litryn', '\\paginate(part){Part \\strng{one}.}\n');
        assert.match(await line(2), /: not written, exit 3, 2 pages; watching 2 files$/);
        await said(/part\.litryn:1:22: .*did you mean `\\strong`\?/);
        // The input changes, by renaming a new file over it.
        await write('watched/next.litryn', '\\paginate(main){Main again.}\n');
        await rename('next.litryn', 'main.litryn');
        assert.match(await line(3), /: wrote watched\/main\.pdf, 1 page; watching 1 file$/);
        assert.equal(lines().length, 3, 'one line a run');
        // The input goes away: said once, and waited for.
        await rename('main.litryn', 'away.litryn');
        assert.match(await line(4), /: not written, exit 1; watching 1 file$/);
        await said(/cannot read watched\/main\.litryn/);
        await still();
        assert.equal(lines().length, 4, 'no run while it is away');
        await rename('away.litryn', 'main.litryn');
        assert.match(await line(5), /: wrote watched\/main\.pdf, 1 page; watching 1 file$/);
        // It is there and may not be read, which an administrator's account and Windows do not know.
        if (process.platform !== 'win32' && process.getuid()) {
            await write('watched/closed.litryn', '\\paginate(main){Closed.}\n');
            await fs.chmod(path.join(directory, 'watched/closed.litryn'), 0);
            await rename('closed.litryn', 'main.litryn');
            assert.match(await line(6), /: not written, exit 1; watching 1 file$/);
            await still();
            assert.equal(lines().length, 6, 'no run while it cannot be read');
        }
    } finally {
        kill();
    }
    let result = run(['compile', 'watched/main.litryn', '--watch', '--json']);
    assert.equal(result.status, 2);
    result = run(['compile', 'watched/main.litryn', '--watch', '-o', '-', '--format', 'pdf']);
    assert.equal(result.status, 2);
}

// A file the document names that cannot be read is waited for as it stands: nothing runs until it
// changes, whether it is behind a symbolic link, which is never followed, in a folder that is not
// there yet, or a folder itself. Making a link takes a right on Windows that most accounts lack.
{
    const later = async (name, included) => {
        await write(`watched/${name}.litryn`, `\\include("${included}")\n`);
        const { lines, line, last, kill } = watch(`watched/${name}.litryn`);
        try {
            assert.match(await line(1), /: not written, exit 3, 0 pages; watching 2 files$/);
            await still();
            assert.equal(lines().length, 1, `${name}: no run without a change`);
            const at = path.join(directory, 'watched', included);
            await write('watched/new.litryn', '\\paginate(part){Part.}\n');
            await fs.mkdir(path.dirname(at), { recursive: true });
            // A file is not renamed over a folder.
            if (name === 'folder') await fs.rmdir(at);
            await rename('new.litryn', included);
            await last(/: wrote watched\/\w+\.pdf, 1 page; watching 2 files$/);
        } finally {
            kill();
        }
    };
    await later('later', 'later/part.litryn');
    await fs.mkdir(path.join(directory, 'watched/place.litryn'));
    await later('folder', 'place.litryn');
    if (process.platform !== 'win32') {
        await fs.symlink('part.litryn', path.join(directory, 'watched/link.litryn'));
        await later('linked', 'link.litryn');
    }
}

// A title block gives the PDF its title and author: the first \title's plain text and every
// \author joined with ", ", unless \document writes them; `title` and `author` are built-in
// commands, so no artwork takes either name.
{
    const hex = (text) =>
        `<FEFF${[...text].map((c) => c.charCodeAt(0).toString(16).toUpperCase().padStart(4, '0')).join('')}>`;
    const body =
        '\\paginate(r, header: {\\ref(\\title)}){\\title{The \\emph{Lower} Reach}\n\n' +
        '\\author{A. Writer}\n\n\\author{B. Other}\n\nText.}\n';
    await write('titled.litryn', body);
    let result = run(['compile', 'titled.litryn', '-o', 'titled.pdf']);
    assert.equal(result.status, 0, result.stderr);
    let pdf = pdfText(await fs.readFile(path.join(directory, 'titled.pdf')));
    assert(pdf.includes(`/Title ${hex('The Lower Reach')}`), 'the title as plain text');
    assert(pdf.includes(`/Author ${hex('A. Writer, B. Other')}`), 'the authors joined');
    await write('written.litryn', '\\document(title: "Survey")\n' + body);
    result = run(['compile', 'written.litryn', '-o', 'written.pdf']);
    assert.equal(result.status, 0, result.stderr);
    pdf = pdfText(await fs.readFile(path.join(directory, 'written.pdf')));
    assert(pdf.includes(`/Title ${hex('Survey')}`), "\\document's title wins");
    await write('named.litryn', '\\artwork(title){\\rectangle(width: 1in, height: 1in)}\n');
    result = run(['compile', 'named.litryn', '--check']);
    assert.notEqual(result.status, 0, 'an artwork takes no built-in name');
    console.log('PASS a title block gives the PDF its title and author');
}

// \today prints the document's date:, else the date given to the composition: --date, else
// SOURCE_DATE_EPOCH's day, in its text's language; a document without one is the same whatever
// the date (LANGUAGE "\today", P10).
{
    const glyphs = async (name, text, args = [], env = {}) => {
        await write(`${name}.litryn`, text);
        const result = run(['compile', `${name}.litryn`, '-o', `${name}.pdf`, '--json', ...args], {
            env: { ...process.env, ...env },
        });
        assert.equal(result.status, 0, result.stderr);
        const pdf = await fs.readFile(path.join(directory, `${name}.pdf`));
        return { glyphs: pdfGlyphs(pdf), json: JSON.parse(result.stdout), pdf };
    };
    const same = async (name, dated, written, args, env) =>
        assert.deepEqual(
            (await glyphs(name, dated, args, env)).glyphs,
            (await glyphs(`${name}-written`, written)).glyphs,
            name,
        );
    const page = (text) => `\\paginate(r){${text}}\n`;
    await same('today', page('\\today'), page('December 14, 2026'), ['--date', '2026-12-14']);
    await same(
        'today-da',
        page('\\format(language: da){\\today}'),
        page('\\format(language: da){14. december 2026}'),
        ['--date', '2026-12-14'],
    );
    await same(
        'today-format',
        page(
            '\\format(language: cs){\\today(format: "{month} {year}") \\today(format: "{day:nn}. {month}")}',
        ),
        page('\\format(language: cs){prosinec 2026 04. prosince}'),
        ['--date', '2026-12-04'],
    );
    await same(
        'today-written',
        '\\document(date: "2024-02-29")\n' + page('\\today'),
        page('February 29, 2024'),
        ['--date', '2026-12-14'],
    );
    const epoch = await glyphs('today-epoch', page('\\today'), [], {
        SOURCE_DATE_EPOCH: '1765670400',
    });
    assert.equal(epoch.json.profile.date, '2025-12-14');
    assert.deepEqual(
        epoch.glyphs,
        (await glyphs('epoch-written', page('December 14, 2025'))).glyphs,
    );
    const a = await glyphs('undated-a', page('Undated.'), ['--date', '2026-12-14']);
    const b = await glyphs('undated-b', page('Undated.'), ['--date', '2027-01-01']);
    assert(a.pdf.equals(b.pdf), 'a document without \\today is the same whatever the date');
    await write('today-bad.litryn', page('\\today'));
    assert.equal(run(['compile', 'today-bad.litryn', '--check', '--date', '2026-02-30']).status, 2);
    console.log("PASS \\today prints the document's date, or the date given, in its language");
}
