// `litryn compile` exit classes: each refusal is located, writes nothing and leaves
// the input bytes alone, and output never claims success on a blocking state.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { createHash } from 'node:crypto';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import zlib from 'node:zlib';
import { storySource } from './story_fixture.mjs';
import { pdfGlyphs, pdfText } from './pdf_streams.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
const litryn = path.resolve(process.argv[2]);
const fontDir = path.resolve('dependencies/fonts/tinos');
const directory = temporaryDirectory('litryn-compile-refusals-');
const run = (...args) => spawnSync(litryn, args, { encoding: 'utf8' });
const compile = (input, ...args) => run('compile', input, '--font-dir', fontDir, ...args);
const file = async (name, bytes) => {
    const at = path.join(directory, name);
    await fs.writeFile(at, bytes);
    return at;
};
const exists = (at) =>
    fs.stat(at).then(
        () => true,
        () => false,
    );
// One document per class: exit status, a located message and untouched input.
async function refuses(name, bytes, exit, pattern, ...args) {
    const input = await file(name + '.litryn', bytes);
    const output = path.join(directory, name + '.pdf');
    const result = compile(input, '-o', output, ...args);
    assert.equal(result.status, exit, `${name}: ${result.stderr}`);
    assert.match(result.stderr, pattern, name);
    assert.equal(await exists(output), false, `${name}: no output on refusal`);
    assert.equal(await fs.readFile(input, 'utf8'), bytes, `${name}: input unchanged`);
    return result;
}
const located = (line, column, message) => new RegExp(`:${line}:${column}: .*${message}`);
// A PDF's pages read as `words`, line ends as spaces, by pdftotext where it is installed.
const reader = !spawnSync('pdftotext', ['-v']).error;
const reads = (at, words, name) => {
    if (!reader) return;
    const text = spawnSync('pdftotext', ['-raw', at, '-'], { encoding: 'utf8' }).stdout;
    assert.equal(text.replace(/\s+/g, ' ').trim(), words, name);
};
// A font collection (`ttcf`, version 1) of whole face files, each table's offset moved to where its
// face now lies.
const fontCollection = (...faces) => {
    const at = [];
    let end = 12 + 4 * faces.length;
    for (const face of faces) {
        end = (end + 3) & ~3;
        at.push(end);
        end += face.length;
    }
    const out = Buffer.alloc(end);
    out.write('ttcf', 0, 'latin1');
    out.writeUInt32BE(0x10000, 4);
    out.writeUInt32BE(faces.length, 8);
    faces.forEach((face, f) => {
        out.writeUInt32BE(at[f], 12 + 4 * f);
        face.copy(out, at[f]);
        for (let t = 0; t < face.readUInt16BE(4); ++t)
            out.writeUInt32BE(face.readUInt32BE(12 + 16 * t + 8) + at[f], at[f] + 12 + 16 * t + 8);
    });
    return out;
};
try {
    assert.equal(run('--version').status, 0);
    assert.match(run('--version').stdout, /^Litryn /);
    const help = run('compile', '--help');
    assert.equal(help.status, 0);
    for (const code of [0, 1, 2, 3, 4, 5, 6, 7, 8])
        assert.match(help.stdout, new RegExp(`^  ${code}  `, 'm'), 'exit code documented');
    assert.equal(run().status, 2);

    // Success: a story and its flow, the source untouched and an exact report of what was used.
    const bareBytes = storySource('', 'Only prose.');
    const bare = await file('bare.litryn', bareBytes);
    const pdf = path.join(directory, 'bare.pdf');
    let result = compile(bare, '-o', pdf, '--json', '--verbose');
    assert.equal(result.status, 0, result.stderr);
    const report = JSON.parse(result.stdout);
    assert.equal(report.exit, 0);
    assert.equal(report.format, 'pdf');
    assert.equal(report.pages, 1);
    assert.equal(report.blocked, 0);
    assert.equal(report.profile.family, 'Tinos');
    assert.equal(report.profile.evaluate, false);
    assert.equal(report.profile.pageWidthPt, 595.276, 'effective flow page is reported: A4');
    assert.match(result.stderr, /family=Tinos .*pages=1/);

    // Memory (DEVELOPMENT "No artificial limits"): no fixed ceiling; the quota is the memory available, and --memory
    // overrides it. A shadow whose pixels need more is refused before any is computed (exit 6),
    // never ended by the system; one that fits composes; a malformed size is a usage error. Its
    // alpha plane, a byte a pixel at the finest step (about 4,800 pixels a side, 23 MB), is past
    // the 16 MB quota alone; the page without it takes under 7 MB.
    {
        const shadow = [
            '\\story(s, through: [f]){A card.}',
            '\\page(p, width: 18in, height: 18in){',
            '  \\group(x: 1in, y: 1in, shadow: (blur: 0.3mm)){\\rectangle(x: 0in, y: 0in, width: 16in, height: 16in, fill: black)}',
            '  \\frame(f, x: 2in, y: 2in, width: 4in, height: 1in)',
            '}',
            '',
        ].join('\n');
        await refuses(
            'memory-shadow',
            shadow,
            6,
            /composition exhausted its capacity/,
            '--memory',
            '16M',
        );
        const fits = await file('memory-fits.litryn', shadow);
        assert.equal(compile(fits, '--check', '--memory', '256M').status, 0);
        assert.equal(
            compile(fits, '--check').status,
            0,
            'the default quota is the memory there is',
        );
        for (const size of ['0', '2GB', '1.5G', '-1', 'M'])
            assert.match(
                compile(fits, '--check', '--memory', size).stderr,
                /--memory takes a size/,
                size,
            );
        // A hundred inches at the finest blur, an alpha plane of about 900 MB, against a 256 MB
        // quota: refused at once.
        const huge = shadow
            .replace('18in, height: 18in', '102in, height: 102in')
            .replace('16in, height: 16in', '100in, height: 100in');
        const started = performance.now();
        await refuses(
            'memory-huge',
            huge,
            6,
            /composition exhausted its capacity/,
            '--memory',
            '256M',
        );
        assert.ok(performance.now() - started < 60000, 'refused before its pixels are computed');
    }
    assert((await fs.readFile(pdf)).subarray(0, 5).equals(Buffer.from('%PDF-')));
    assert.equal(await fs.readFile(bare, 'utf8'), bareBytes);
    assert(((await fs.stat(pdf)).mode & 0o444) === 0o444 || process.umask() & 0o044);

    // A paragraph set with lines beyond its tolerance warns (4040) at its first such line, and
    // never blocks: justified at 1.2in and unhyphenated, long words space its first line past twice
    // its ranges; set ragged, no line leaves twice its rag zone empty and nothing warns
    // (PARAGRAPH_OPTIMIZATION "Tolerance passes").
    {
        const tolerant = async (align) =>
            compile(
                await file(
                    `tolerance-${align}.litryn`,
                    [
                        `\\style(body, font-family: "Tinos", font-size: 10pt, align: ${align}, hyphenate: false)`,
                        '\\document(style: body)',
                        '\\page(p, width: 4in, height: 4in){\\frame(a, x: 0.5in, y: 0.5in, width: 1.2in, height: 3in)}',
                        '\\story(s, through: [a]){A paragraph with incomprehensibilities and characteristically extraordinary words.}',
                        '',
                    ].join('\n'),
                ),
                '-o',
                path.join(directory, `tolerance-${align}.pdf`),
            );
        let set = await tolerant('justify');
        assert.equal(set.status, 0, set.stderr);
        const warned = set.stderr.split('\n').filter((line) => line.includes('warning:'));
        assert.equal(warned.length, 1, set.stderr);
        assert.match(warned[0], /:4:25: warning: this paragraph sets lines beyond its tolerance/);
        set = await tolerant('start');
        assert.equal(set.status, 0, set.stderr);
        assert.doesNotMatch(set.stderr, /warning:/);
    }

    // A line that holds something wider than the space it has runs past it and warns (4043) there,
    // and never blocks: a word its column does not hold, a list's items where their indent leaves
    // no width, a picture in its line. Beside an object such a word goes on below it, and nothing
    // warns (LANGUAGE "Text wrap").
    {
        const head =
            '\\style(body, font-family: "Tinos", font-size: 10pt, hyphenate: false)\n\\document(style: body)\n';
        const narrow = (width, text) =>
            head +
            `\\page(p, width: 3in, height: 3in){\\frame(a, x: 0.5in, y: 0.5in, width: ${width}, height: 2in)}\n` +
            `\\story(s, through: [a]){${text}}\n`;
        const rows = [
            [
                'word',
                narrow('0.6in', 'A short incomprehensibilities word.'),
                ['incomprehensibilities'],
            ],
            ['list', narrow('0.15in', '\\list{\\item{One}\\item{Two}}'), ['One', 'Two']],
            [
                'picture',
                head +
                    '\\paginate(t, width: 3in, height: 3in, margin: 0.5in){A wide \\rectangle(width: 2.5in, height: 0.1in) one.}\n',
                ['\\rectangle'],
            ],
            [
                'beside',
                head +
                    '\\paginate(t, width: 3.2in, height: 2.8in, margin: 0.3in){\\rectangle(anchor: free, x: 0.9in, width: 0.5in, height: 0.9in, wrap: bounds)Words beside \\format(font-size: 30pt){letters} set large.}\n',
                [],
            ],
        ];
        for (const [name, source, words] of rows) {
            const output = path.join(directory, `past-${name}.pdf`);
            const set = compile(await file(`past-${name}.litryn`, source), '-o', output);
            assert.equal(set.status, 0, set.stderr);
            assert(await exists(output), `${name} is written`);
            const warned = set.stderr.split('\n').filter((line) => /: warning: /.test(line));
            assert.equal(warned.length, words.length, set.stderr);
            for (const [i, word] of words.entries()) {
                const before = source.slice(0, source.indexOf(word)).split('\n');
                assert.match(
                    warned[i],
                    new RegExp(
                        `:${before.length}:${before.at(-1).length + 1}: warning: this line runs past the space it has`,
                    ),
                );
            }
        }
    }

    // Text in a language with no hyphenation patterns, in a paragraph that hyphenates, is set
    // without automatic hyphens and warns (4041) at each such run; never blocks (LANGUAGE §6).
    {
        const unpatterned = async (hyphenate) =>
            compile(
                await file(
                    `unpatterned-${hyphenate}.litryn`,
                    [
                        `\\style(body, font-family: "Tinos", hyphenate: ${hyphenate})`,
                        '\\document(style: body)',
                        '\\paginate(main){Patterned text, \\format(language: ja){comme il se doit}.',
                        '',
                        '\\block(language: "en-GB"){Colour and harbour.}}',
                        '',
                    ].join('\n'),
                ),
                '-o',
                path.join(directory, `unpatterned-${hyphenate}.pdf`),
            );
        let set = await unpatterned(true);
        assert.equal(set.status, 0, set.stderr);
        const warned = set.stderr.split('\n').filter((line) => line.includes('warning:'));
        // en-GB finds the British patterns; Japanese has none.
        assert.equal(warned.length, 1, set.stderr);
        assert.match(warned[0], /:3:55: warning: this text is in a language with no hyphenation/);
        set = await unpatterned(false);
        assert.equal(set.status, 0, set.stderr);
        assert.doesNotMatch(set.stderr, /warning:/);
    }

    // The release's packs come from --hyphenation (TEXT_COMPOSITION "Packs on first use"): a
    // directory holding none gives every language none (4041), a damaged pack is unavailable
    // (4042) and sets its text unhyphenated, and a path that is no directory is refused.
    {
        const source = await file(
            'packs.litryn',
            '\\style(body, font-family: "Tinos")\n\\document(style: body)\n\\paginate(main){Hyphenation.}\n',
        );
        const packs = async (directory) =>
            compile(source, '--hyphenation', directory, '-o', path.join(directory, 'packs.pdf'));
        const none = await fs.mkdtemp(path.join(directory, 'packs-none-'));
        let set = await packs(none);
        assert.equal(set.status, 0, set.stderr);
        assert.match(set.stderr, /:3:17: warning: this text is in a language with no hyphenation/);
        const damaged = await fs.mkdtemp(path.join(directory, 'packs-damaged-'));
        const bytes = await fs.readFile('dependencies/hyphenation/packs/en-us.hyph');
        bytes[bytes.length - 1] ^= 1;
        await fs.writeFile(path.join(damaged, 'en-us.hyph'), bytes);
        set = await packs(damaged);
        assert.equal(set.status, 0, set.stderr);
        assert.match(set.stderr, /:3:17: warning: this text.s hyphenation patterns could not be/);
        set = compile(source, '--hyphenation', path.join(none, 'absent'), '--check');
        assert.equal(set.status, 5, set.stderr);
        assert.match(set.stderr, /missing hyphenation packs: .* is not a directory/);
    }

    // A tab stop's leader is painted (LANGUAGE §4): the same line with a dotted leader shows
    // more glyphs in the PDF, every added one the same glyph, and its text is unchanged.
    const painted = async (name, stop) => {
        const input = await file(
            name + '.litryn',
            storySource(
                `\\style(tabbed,tab-stops:[${stop}])\n`,
                '\\block(tabbed){Boat hire\\tab 12.00}',
            ),
        );
        const output = path.join(directory, name + '.pdf');
        const compiled = compile(input, '-o', output);
        assert.equal(compiled.status, 0, compiled.stderr);
        const draws = {};
        for (const glyph of pdfGlyphs(await fs.readFile(output))) {
            const key = glyph.font + ' ' + glyph.code;
            draws[key] = (draws[key] ?? 0) + 1;
        }
        return draws;
    };
    const plain = await painted('no-leader', '(at:end,align:end)');
    const dotted = await painted('leader', '(at:end,align:end,leader:".")');
    const total = (draws) => Object.values(draws).reduce((a, b) => a + b, 0);
    const added = total(dotted) - total(plain);
    assert(added > 20, `a leader draws its dots: ${added}`);
    assert(
        Object.values(dotted).some((n) => n >= added),
        'every added glyph is one glyph, the full stop',
    );

    // Each story inherits the document's leading. Read two baselines in each,
    // from top to bottom on the page, then set the three local overrides.
    for (const local of [false, true]) {
        const name = local ? 'story-leading-local' : 'story-leading-document';
        const input = await file(
            name + '.litryn',
            '\\document(size: letter, margin: 1.5in, leading: 24pt)\n' +
                (local
                    ? '\\style(for: \\header, leading: 18pt)\n' +
                      '\\style(mark, leading: 20pt)\n' +
                      '\\style(for: \\footer, leading: 22pt)\n'
                    : '') +
                '\\artwork(seal){\\frame(label, x: 2in, y: 4in, width: 3in, height: 1in' +
                (local ? ', text-style: mark' : '') +
                '){A\\newline A}}\n' +
                '\\paginate(t, decorations: seal, header: {H\\newline H}, footer: {F\\newline F})' +
                '{T\\newline T}\n',
        );
        const output = path.join(directory, name + '.pdf');
        const result = compile(input, '-o', output);
        assert.equal(result.status, 0, result.stderr);
        const lines = pdfGlyphs(await fs.readFile(output))
            .map((g) => g.y)
            .sort((a, b) => a - b);
        assert.equal(lines.length, 8, name);
        const points = [0, 2, 4, 6].map(
            (i) => Math.round(72000 * (lines[i + 1] - lines[i])) / 1000,
        );
        assert.deepEqual(points, local ? [18, 24, 20, 22] : [24, 24, 24, 24], name);
    }

    // A drop cap is painted (LANGUAGE §4): three lines deep, its letter is shown at more than
    // three times the text's size, below the first line's baseline.
    const scales = async (name, style) => {
        const input = await file(
            name + '.litryn',
            storySource(`\\style(open${style})\n`, '\\block(open){Once the mist lifts.}'),
        );
        const output = path.join(directory, name + '.pdf');
        const compiled = compile(input, '-o', output);
        assert.equal(compiled.status, 0, compiled.stderr);
        return pdfGlyphs(await fs.readFile(output)).map((g) => ({ scale: g.size, y: g.y }));
    };
    const flat = await scales('no-cap', ', align: start');
    const capped = await scales('cap', ', align: start, drop-cap: 3');
    assert.equal(capped.length, flat.length, 'the cap is one of its letters');
    assert(capped[0].scale > 3 * flat[0].scale, `the cap is drawn large: ${capped[0].scale}`);
    assert(capped[0].y > capped[1].y, 'it stands below the first line');
    assert(
        capped.slice(1).every((g) => g.scale === flat[0].scale),
        'the rest is the text',
    );

    // Empty source places nothing: output needing pages refuses and no blank page is invented.
    const empty = await file('empty.litryn', '');
    for (const extension of ['pdf', 'svg']) {
        const output = path.join(directory, 'empty.' + extension);
        result = compile(empty, '-o', output, '--json');
        assert.equal(result.status, 8, result.stderr);
        assert.match(result.stderr, /no pages: .*declare a \\page or a \\paginate/);
        assert.equal(JSON.parse(result.stdout).pages, 0);
        assert.equal(await exists(output), false);
    }
    assert.equal(JSON.parse(compile(empty, '--check', '--json').stdout).pages, 0);
    const emptyFacts = path.join(directory, 'empty.ltf');
    result = compile(empty, '-o', emptyFacts, '--json');
    assert.equal(result.status, 0, result.stderr);
    assert.equal(JSON.parse(result.stdout).pages, 0);
    assert.equal(await fs.readFile(empty, 'utf8'), '');
    // An empty paginate derives one initial page.
    result = compile(await file('empty-story.litryn', storySource('', '')), '--check', '--json');
    assert.equal(result.status, 0, result.stderr);
    assert.equal(JSON.parse(result.stdout).pages, 1);

    // The file root admits no content: each class is located and names the owner to write.
    const owner = String.raw`put it in \\paginate\{\.\.\.\}`;
    await refuses('root-text', 'Hi.\n', 3, located(1, 1, 'text at the document root.*' + owner));
    await refuses(
        'root-text-after-story',
        '\\paginate(s){x}\nLate.\n',
        3,
        located(2, 1, 'text at the document root.*' + owner),
    );
    await refuses(
        'root-content',
        '\n{x}\n',
        3,
        located(2, 1, 'a Content group at the document root.*' + owner),
    );
    await refuses(
        'root-call',
        '\\strong{x}\n',
        3,
        located(1, 1, String.raw`this command cannot stand here.*such as .\\paginate., not at the`),
    );
    await refuses(
        'root-declared-call',
        '\\command(big){\\strong{x}}\n\\big\n',
        3,
        located(
            2,
            1,
            'this command does nothing at the top level of the file and did not run.*' + owner,
        ),
        '--evaluate',
    );
    // A heading, \block, \contents or \endnotes ends the paragraph before it and starts a new
    // one after it, wherever its lines break (LANGUAGE §12 "Paragraphs"): text before it on its
    // line or an earlier one, text after it on its line, at the root and in a block's body alike,
    // is no problem. Only a formatting command around one, whose body is inline text, is refused
    // at the command.
    const block = (body) => storySource('\\style(b, leading: 15pt)\n', body);
    for (const body of [
        'A\\block(b){More.}',
        '\\block(b){More.} After.',
        'A\n\\block(b){More.}\nAfter.',
        '\\block{A\n\\block(b){More.}}',
        'A\n\n\\block(b){More.}\nAfter.\n\n\\block{B}',
        '\\block(b){More.} \\heading{H}\nText.',
        '\\block{A\n\\heading{H}}',
        'A \\heading{H} B',
        '\\quote{More.}\n\\heading{H}',
        'A\n\\contents(depth: 3)\nB',
        '\\block{A\n\\contents(depth: 3)\nB}',
        'A\\endnote{N}\n\\endnotes',
        '\\block{A\\endnote{N} \\endnotes}',
    ]) {
        result = compile(await file('blocks-in-text.litryn', block(body)), '--check');
        assert.equal(result.status, 0, `${JSON.stringify(body)}: ${result.stderr}`);
    }
    await refuses(
        'block-in-format',
        block('\\emph{\\block(b){More.}}'),
        3,
        located(
            3,
            7,
            String.raw`cannot stand here.*between the paragraphs of a text, not in .\\emph.`,
        ),
    );
    await refuses(
        'heading-in-format',
        block('A \\strong{\\heading{H}}'),
        3,
        located(
            3,
            11,
            String.raw`cannot stand here.*between the paragraphs of a text, not in .\\strong.`,
        ),
    );
    // An inline body (a wrapper's or a span's) ends before its paragraph's blank line (FRONTEND
    // "Unclosed inline bodies"): one not closed by then is incomplete, its closer missing at the end
    // of the line before, CRLF too; the document composes with it standing in, marked, and is not
    // written, the stray `}` after a problem too. Closed before the blank line and opened again
    // after, as Enter writes it, it composes, and so does a single line break inside.
    for (const [name, body, line] of [
        ['strong-blank', 'A \\strong{x\n\ny} B', 4],
        ['emph-blank', 'A \\emph{x\r\n\r\ny} B', 4],
        ['strike-blank', '\\strike{\\emph{x}\n\ny}', 4],
        ['format-blank', 'A \\format(font-size: 11pt){x\n\ny} B', 4],
        ['underline-blank', 'A \\underline{x\r\n\r\ny} B', 4],
        ['color-blank', 'A \\color((r: 1, g: 2, b: 3)){x\n\ny} B', 4],
        ['nobreak-blank', 'A \\nobreak{x\n\ny} B', 4],
        ['link-blank', 'A \\link("https://example.com"){x\n\ny} B', 4],
        ['script-blank', 'A^{x\n\ny} B', 4],
        ['caption-blank', '\\table{\\row{a | b}\n\\caption{x\n\ny}}', 5],
    ])
        await refuses(name, block(body), 3, located(line - 1, '\\d+', 'this is incomplete'));
    await refuses(
        'figure-caption-blank',
        storySource(
            '\\artwork(buoy){\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, fill: black)}\n',
            '\\figure(f){\\group(width: 1in, height: 1in){\\buoy}\n\\caption{x\n\ny}}',
        ),
        3,
        located(4, '\\d+', 'this is incomplete'),
    );
    for (const body of [
        'A \\strong{x}\n\n\\strong{y} B',
        'A \\emph{x\ny} \\strike{z\r\nw}',
        'A \\format(font-size: 11pt){x}\n\n\\format(font-size: 11pt){y} \\underline{z\nw}',
    ]) {
        result = compile(await file('inline-split.litryn', block(body)), '--check');
        assert.equal(result.status, 0, `${JSON.stringify(body)}: ${result.stderr}`);
    }
    // A document with problems (LANGUAGE "Problems and their stand-ins") is refused, each one
    // named; with --allow-problems it is written as it composes, in any format, each problem
    // standing in and reported as a warning, and the exit status is 0. A document with none is
    // written byte for byte as without the flag.
    {
        const problems = await file('problems.litryn', block('A \\nosuch{x} and \\strong{open'));
        await refuses('problems-refused', block('A \\nosuch{x} B'), 3, /1 problem: the document/);
        // Refused or written, the report counts its first story as blocked, as preflight does.
        for (const flags of [[], ['--allow-problems']]) {
            result = compile(problems, '--check', '--json', ...flags);
            assert.equal(result.status, flags.length ? 0 : 3, result.stderr);
            assert.equal(JSON.parse(result.stdout).blocked, 1, result.stdout);
        }
        for (const [name, extra] of [
            ['problems.pdf', []],
            ['problems.svg', []],
            ['problems-x4.pdf', ['--pdf-standard', 'x4']],
        ]) {
            const output = path.join(directory, name);
            result = compile(problems, '-o', output, '--allow-problems', ...extra);
            if (extra.length) {
                // PDF/X-4 still answers its own checks: this document has no CMYK profile.
                assert.equal(result.status, 7, result.stderr);
                continue;
            }
            assert.equal(result.status, 0, result.stderr);
            assert.match(result.stderr, /warning: no command has this name/);
            assert.match(result.stderr, /warning: this is incomplete/);
            assert.match(result.stderr, /warning: 2 problems, each standing in where they are/);
            assert.equal(
                (await fs.readFile(output)).subarray(0, 8).toString(),
                name.endsWith('.svg') ? '<svg xml' : '%PDF-1.7',
            );
        }
        // A value its option does not take, and an input named like a word of an option that
        // reads names of its kind (of several, the one that takes least else), each say what that
        // option takes; the rest of the text is set.
        const square = '\\rectangle(width: 1in, height: 1in, fill: black)';
        for (const [name, before, line, column, takes] of [
            [
                'origin-of-a-group',
                `\\page(p, width: 4in, height: 4in){\\group(origin: \\frame(x: 1in)){${square}}}\n`,
                1,
                50,
                '`origin` takes a record of',
            ],
            [
                'kind-of-a-list',
                '\\style(for: \\list(kind: hue), font-size: 9pt)\n',
                1,
                25,
                '`kind` takes bulleted or numbered',
            ],
            [
                'input-named-as-a-word',
                `\\artwork(a, inputs: (spread: true)){${square}}\n`,
                1,
                22,
                '`hyphenate-across` takes a Boolean, or the Symbol spread',
            ],
            [
                'input-named-as-a-colour',
                `\\artwork(a, inputs: (black: red)){${square}}\n`,
                1,
                22,
                '`paint` in `text-stroke` takes a colour or a tint, never a gradient, or none',
            ],
        ]) {
            const text = `${before}\\paginate(t){The rest stands.}\n`;
            await refuses(name, text, 3, located(line, column, takes));
            const output = path.join(directory, `${name}-html`);
            result = compile(
                path.join(directory, `${name}.litryn`),
                '--allow-problems',
                '--format',
                'html',
                '-o',
                output,
            );
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            assert.match(result.stderr, /warning: 1 problem, /, name);
            const shown = await fs.readFile(path.join(output, 'index.html'), 'utf8');
            assert.match(shown, /The rest stands\./, name);
        }
        // A value that is no number or length at all where an option takes one is refused with what
        // that option takes, at the value, whichever kind of value it is and wherever the option is
        // written; only arithmetic with no result says so.
        const holder = '\\page(p, width: 4in, height: 4in){';
        for (const [option, value, takes] of [
            ['span', 'true', 'none, all, or a whole number, 2 or more: '],
            ['split', 'true', 'none, or a whole number, 2 or more: '],
            ['drop-cap', 'none', 'a whole number from 1 to 10'],
            ['keep-with-next', 'true', 'a whole number: '],
            ['orphans', '"two"', 'a whole number from 0 to 8'],
            ['start-indent', '[1in, 2in]', 'a nonnegative Length'],
            ['hyphenate-zone', '(left: 5mm)', 'a nonnegative Length or em'],
            ['font-size', '(left: 5mm)', 'a positive Length'],
            ['letter-spacing', '1pt', 'a record of min, .*is `tracking`'],
        ])
            await refuses(
                `takes-${option}`,
                block(`\\block(${option}: ${value}){x}`),
                3,
                located(3, 10 + option.length, `[^;]*; \`${option}\` takes ${takes}`),
            );
        for (const value of ['(middle: 5mm)', 'true', '"a"'])
            await refuses(
                'takes-inset',
                `${holder}\n\\frame(width: 2in, height: 1in, inset: ${value}){x}}\n`,
                3,
                located(
                    2,
                    value === '(middle: 5mm)' ? 41 : 40,
                    'a margin, bleed, slug or inset is a length, or a record of top, right, bottom and left',
                ),
            );
        for (const value of ['1 / 0', '1in + 2'])
            await refuses(
                'takes-no-result',
                `${holder}\n\\frame(width: 2in, height: 1in, inset: ${value}){x}}\n`,
                3,
                located(2, 40, 'these values have no result in arithmetic'),
            );
        // A page's number read of a page whose numbering gives it none stands as `?` (2009).
        await refuses(
            'unlabelled-page',
            '\\document(numbering: none)\n' + block('A \\page-number B'),
            3,
            /: this reads the number of a page that has none/,
        );
        // A paragraph that cannot take its lanes is set plain (3082): refused, then written.
        const lanes =
            '\\style(two, split: 2)\n\\page(p, width: 8in, height: 8in){\n' +
            '  \\frame(f, x: 1in, y: 1in, width: 6in, height: 2in)\n' +
            '  \\frame(g, x: 1in, y: 4in, width: 5in, height: 2in)\n}\n' +
            '\\story(s, through: [f, g]){\\block(two){Alpha beta.}}\n';
        await refuses('lanes-stand-in', lanes, 3, located(6, 40, 'a split paragraph is set in'));
        result = compile(
            await file('lanes.litryn', lanes),
            '-o',
            path.join(directory, 'lanes.pdf'),
            '--allow-problems',
        );
        assert.equal(result.status, 0, result.stderr);
        assert.match(result.stderr, /warning: a split paragraph is set in frames/);
        // Text holding a drop cap beside a wrap is set as if no wrap reached it (3162).
        const wrapped =
            '\\style(lead, drop-cap: 2)\n\\page(p, width: 8in, height: 8in){\n' +
            '  \\frame(f, x: 1in, y: 1in, width: 6in, height: 3in)\n' +
            '  \\rectangle(x: 1in, y: 1in, width: 1in, height: 1in, fill: black, wrap: bounds)\n}\n' +
            '\\story(s, through: [f]){\\block(lead){Alpha beta gamma.}}\n';
        await refuses(
            'wrap-stand-in',
            wrapped,
            3,
            located(6, 38, 'a drop cap beside a wrap is not implemented'),
        );
        result = compile(
            await file('wrapped.litryn', wrapped),
            '-o',
            path.join(directory, 'wrapped.pdf'),
            '--allow-problems',
        );
        assert.equal(result.status, 0, result.stderr);
        assert.match(result.stderr, /warning: a drop cap beside a wrap is not implemented/);
        // A frame's lines beside a wrap stand at the top, its `vertical-align` left out (3165).
        const aligned = (align) =>
            '\\page(p, width: 8in, height: 8in){\n' +
            '  \\rectangle(x: 1in, y: 2in, width: 1in, height: 1in, fill: black, wrap: bounds)\n' +
            `  \\frame(f, x: 1in, y: 1in, width: 6in, height: 3in, vertical-align: ${align})` +
            '{Alpha beta gamma.}\n}\n';
        await refuses(
            'align-stand-in',
            aligned('center'),
            3,
            located(3, 70, 'vertical-align is top, center, bottom or justify'),
        );
        result = compile(
            await file('aligned.litryn', aligned('center')),
            '-o',
            path.join(directory, 'aligned.svg'),
            '--allow-problems',
        );
        assert.equal(result.status, 0, result.stderr);
        assert.match(result.stderr, /warning: vertical-align is top, center, bottom or justify/);
        result = compile(
            await file('topped.litryn', aligned('top')),
            '-o',
            path.join(directory, 'topped.svg'),
        );
        assert.equal(result.status, 0, result.stderr);
        assert.deepEqual(
            await fs.readFile(path.join(directory, 'aligned.svg')),
            await fs.readFile(path.join(directory, 'topped.svg')),
        );
        // A style's value only composition reads, reached through `text-style:`, a `base:` chain
        // or the document's style, is left out of its style (3035), listed once however many
        // texts read it; a second \document is left out (3317).
        for (const [name, source, line, column] of [
            [
                'text-style',
                '\\style(body, align: sideways)\n\\paginate(a, text-style: body){x}\n' +
                    '\\paginate(b, text-style: body){y}\n',
                1,
                21,
            ],
            [
                'base-chain',
                '\\style(base1, font-weight: red)\n\\style(body, base: base1)\n' +
                    '\\paginate(a, text-style: body){x}\n',
                1,
                28,
            ],
            [
                'document-style',
                '\\style(body, hyphenate: maybe)\n\\document(style: body)\n' + block('x'),
                1,
                25,
            ],
            [
                'second-document',
                '\\document(font-size: 9pt)\n\\document(font-size: 20pt)\n' + block('x'),
                2,
                1,
            ],
        ]) {
            const standing = await file(`${name}.litryn`, source);
            result = compile(
                standing,
                '-o',
                path.join(directory, `${name}.pdf`),
                '--allow-problems',
            );
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            assert.match(result.stderr, new RegExp(`:${line}:${column}: warning: `), name);
            assert.match(result.stderr, /warning: 1 problem, each standing in where it is/, name);
        }
        // Each \document option in error is located at its value, or at the option where it is
        // the option that is wrong, and left out: the document composes as written without it.
        const text = '\\paginate(main){Hello there, a line or two.}\n';
        for (const [name, bad, kept, column] of [
            ['document-font-size', 'align: justify, font-size: red', 'align: justify', 38],
            ['document-align', 'align: sideways, font-size: 9pt', 'font-size: 9pt', 18],
            ['document-binding', 'binding: up, font-size: 9pt', 'font-size: 9pt', 20],
            ['document-first-page', 'binding: left, first-page: middle', 'binding: left', 38],
            ['document-columns', 'columns: 0, font-size: 9pt', 'font-size: 9pt', 20],
            ['document-layers', 'layers: [a, b], font-size: 9pt', 'font-size: 9pt', 11],
            ['document-numbering', 'numbering: zz, font-size: 9pt', 'font-size: 9pt', 22],
        ]) {
            const standing = await file(`${name}.litryn`, `\\document(${bad})\n${text}`);
            const written = await file(`${name}-kept.litryn`, `\\document(${kept})\n${text}`);
            const out = path.join(directory, `${name}.pdf`),
                expected = path.join(directory, `${name}-kept.pdf`);
            result = compile(standing, '-o', out, '--allow-problems');
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            assert.match(result.stderr, new RegExp(`:1:${column}: warning: `), name);
            assert.match(result.stderr, /warning: 1 problem, each standing in where it is/, name);
            assert.equal(compile(written, '-o', expected).status, 0, name);
            assert.deepEqual(await fs.readFile(out), await fs.readFile(expected), name);
        }
        const valid = await file('valid.litryn', block('A \\strong{x} B'));
        const final = path.join(directory, 'valid.pdf'),
            allowed = path.join(directory, 'valid-allowed.pdf');
        assert.equal(compile(valid, '-o', final).status, 0);
        result = compile(valid, '-o', allowed, '--allow-problems');
        assert.equal(result.status, 0, result.stderr);
        assert.deepEqual(await fs.readFile(allowed), await fs.readFile(final));
    }
    // `main` is an ordinary identifier: naming it declares nothing. It is left out of the story's
    // list, and the story runs through no frame: one problem.
    const noMain = await refuses(
        'no-main',
        '\\story(s,through:[main]){A}\n',
        3,
        located(1, 19, 'no frame has this id'),
    );
    assert.match(noMain.stderr, /: 1 problem: /);

    // --check composes and preflights without writing, with or without -o.
    const unwritten = path.join(directory, 'unwritten.pdf');
    assert.equal(compile(bare, '--check').status, 0);
    assert.equal(compile(bare, '--check', '-o', unwritten).status, 0);
    assert.equal(await exists(unwritten), false);

    // 2: usage and invalid configuration.
    assert.equal(compile(bare).status, 0, 'with no -o, the output is named after the input');
    assert((await fs.readFile(pdf)).subarray(0, 5).equals(Buffer.from('%PDF-')));
    assert.equal(run('compile', bare, '--check').status, 0, 'the default family needs no option');
    assert.equal(compile(bare, '-o', path.join(directory, 'name.unknown')).status, 2);
    assert.equal(compile(bare, '-o', unwritten, '--format', 'docx').status, 2);
    assert.equal(compile(bare, '-o', unwritten, '--bogus').status, 2);
    // No option supplies PNG bytes by digest: --resource is refused as any unknown option is.
    {
        const removed = compile(bare, '--check', '--resource', bare),
            unknown = compile(bare, '--check', '--nonesuch', bare);
        assert.equal(removed.status, 2);
        assert.equal(removed.stderr, unknown.stderr.replace('--nonesuch', '--resource'));
        assert.match(removed.stderr, /unknown option --resource/);
    }
    assert.equal(compile(bare, bare, '--check').status, 2);
    result = compile(bare, '-o', bare, '--format', 'facts');
    assert.equal(result.status, 2, 'output never overwrites the input');
    assert.match(result.stderr, /overwrite the input/);
    assert.equal(await fs.readFile(bare, 'utf8'), bareBytes);
    const link = path.join(directory, 'link.pdf');
    await fs.symlink(bare, link);
    assert.equal(compile(bare, '-o', link).status, 2, 'nor through a symbolic link');
    assert.equal(await fs.readFile(bare, 'utf8'), bareBytes);
    const font = path.join(directory, 'font-copy');
    await fs.symlink(path.join(fontDir, 'Tinos-Regular.ttf'), font);
    assert.equal(compile(bare, '-o', font, '--format', 'pdf').status, 2, 'nor a font');
    const project = await file('input.litryn-project', '{}\n');
    result = run('compile', project, '--check');
    assert.equal(result.status, 2);
    assert.match(result.stderr, /not a canonical project transfer/);
    const renamed = await file(
        'renamed.litryn',
        '{\n  "format": "litryn-project-transfer",\n  "version": 1\n}\n',
    );
    assert.equal(compile(renamed, '--check').status, 2, 'a renamed project is not prose');

    // A document never grants itself execution.
    const lua =
        '-- Setup.\n\\lua{}\n\\command(x, takes: inline){ return body }\n' +
        storySource('', 'Body \\x{y}.');
    await refuses('untrusted', lua, 2, located(2, 1, 'pass --evaluate'));
    const trusted = await file('trusted.litryn', lua);
    result = compile(trusted, '--check', '--evaluate');
    assert.equal(result.status, 0, result.stderr);

    // 3: language and type, always file:line:column.
    await refuses(
        'syntax',
        '\\story(s,through:[]){First line.\nSecond \\x(',
        3,
        located(2, 11, 'this is incomplete'),
    );
    await refuses(
        'unknown',
        '\\paginate(s){First.\n\nThen \\nothing here.\n}\n',
        3,
        located(3, 6, 'nothing'),
    );
    await refuses(
        'lua-error',
        "\n\\lua{doc.nonexistent('x')}\n" + storySource('', 'Body.'),
        3,
        located(2, 1, 'this .lua stopped with an error'),
        '--evaluate',
    );
    // A limit of one call is told once, at the first call of a command to meet it and with the
    // limit it met; no call of that command after it is run or told, in text, in an option or as a
    // picture, and the rest of the document is set.
    const doubled = (times) => `local s = 'x' for i = 1, ${times} do s = s .. s end`;
    const limits = await file(
        'limits.litryn',
        '\\command(steps){ while true do end }\n' +
            `\\command(memory){ ${doubled(23)} return 'x' }\n` +
            '\\command(made){ for i = 1, 10001 do doc.space() end return "x" }\n' +
            `\\command(text){ ${doubled(17)} return s }\n` +
            '\\command(wide, inputs: (n: 0), returns: length){ while n > 1 do end return 3 * mm }\n' +
            '\\command(box, inputs: (n: 0), returns: visual){\n' +
            '  while n > 1 do end return doc.rectangle{width = 3 * mm, height = 3 * mm}\n}\n' +
            '\\paginate(a){\n\\steps\n\n\\memory\n\n\\made\n\n\\text\n\n' +
            '\\steps, \\memory, \\made and \\text again.\n\n' +
            [1, 2, 1, 3].map((n) => `\\rectangle(width: \\wide(n: ${n}), height: 3mm)\n`).join('') +
            [1, 2, 1, 3].map((n) => `\\box(n: ${n})\n`).join('') +
            '\nLast words.\n}\n',
    );
    result = compile(limits, '--check', '--evaluate');
    assert.equal(result.status, 3, result.stderr);
    const met = [
        [10, 1, /ran for more steps than a call may take/],
        [12, 1, /used more memory than a call may take/],
        [14, 1, /asked for more calculations and content than a call may/],
        [16, 1, /made more content than a call may/],
        [21, 19, /no call of the command after this one is run/],
        [25, 1, /no call of the command after this one is run/],
    ];
    const metAt = [...result.stderr.matchAll(/limits\.litryn:(\d+):(\d+): (.*)/g)]
        .map(([, line, column, said]) => [Number(line), Number(column), said])
        .sort((a, b) => a[0] - b[0]);
    assert.equal(metAt.length, met.length, result.stderr);
    for (const [i, [line, column, said]] of metAt.entries()) {
        assert.deepEqual([line, column], met[i].slice(0, 2), result.stderr);
        assert.match(said, met[i][2]);
        assert.match(said, /went past a limit of one call/);
    }
    const shown = path.join(directory, 'limits-html');
    result = compile(limits, '--evaluate', '--allow-problems', '--format', 'html', '-o', shown);
    assert.equal(result.status, 0, result.stderr);
    assert.match(await fs.readFile(path.join(shown, 'index.html'), 'utf8'), /Last words\./);
    // A picture made by a text command has the same paint as its written twin.
    // The exported object's provenance tells them apart.
    for (const [site, where, column] of [
        ['header', '\\paginate(s, header: {Here # it is}){x}', 28],
        ['footer', '\\paginate(s, footer: {Here # it is}){x}', 28],
        [
            'artwork',
            '\\artwork(cart){\\frame(area: footer){Here # it is}}\n\\paginate(s, decorations:[cart]){x}',
            42,
        ],
    ]) {
        const document = '\\document(size: a5, margin: 20mm)\n';
        const code =
            "\\command(dot){doc.rectangle{width = 4 * mm, height = 3 * mm, fill = 'black'}}\n";
        const text = document + code + where.replace('#', '\\dot') + '\n';
        const name = 'picture-in-' + site;
        await refuses(name + '-safe', text, 2, located(2, 1, 'pass --evaluate'));
        await refuses(
            name + '-wrong',
            text.replace("'black'", "'nocolour'"),
            3,
            located(3, column, 'this name is not a shared value'),
            '--evaluate',
        );
        const svg = async (label, bytes, ...flags) => {
            const input = await file(name + label + '.litryn', bytes);
            const rendered = compile(input, '--format', 'svg', '-o', '-', ...flags);
            assert.equal(rendered.status, 0, rendered.stderr);
            return rendered.stdout;
        };
        const written = await svg(
            '-written',
            document +
                where.replace('#', '\\rectangle(width: 4mm, height: 3mm, fill: black)') +
                '\n',
        );
        const made = await svg('-made', text, '--evaluate');
        assert.match(made, / data-made=""/);
        assert.equal(made.replace(' data-made=""', ''), written, site);
    }
    // What text cannot hold where it is written, at its bytes.
    await refuses(
        'empty-paragraph-in-heading',
        '\\paginate(s){\n\\heading{One\\blankline}\n}\n',
        3,
        located(
            2,
            13,
            String.raw`cannot stand here.*between the paragraphs of a text, not in .\\heading.`,
        ),
    );
    // A heading with no text keeps its number and has no contents entry or bookmark.
    {
        const input = await file(
            'empty-heading.litryn',
            '\\style(for: \\heading(level: 1), numbering: "{n}")\n\\paginate(s){\\contents\n\n' +
                '\\heading{One}\n\n\\heading{}\n\n\\heading{Three}\n}\n',
        );
        const output = path.join(directory, 'empty-heading.pdf');
        const made = compile(input, '-o', output, '--pdf-uncompressed');
        assert.equal(made.status, 0, made.stderr);
        const pdf = await fs.readFile(output, 'latin1');
        const titles = [...pdf.matchAll(/\/Title <FEFF([0-9A-F]+)>/g)].map(([, hex]) =>
            hex.replace(/.{4}/g, (unit) => String.fromCharCode(parseInt(unit, 16))),
        );
        assert.deepEqual(titles, ['1 One', '3 Three']);
        // Lines of text: the contents' two and the three headings', the empty one its number.
        const lines = new Set(pdfGlyphs(await fs.readFile(output)).map((glyph) => glyph.y));
        assert.equal(lines.size, 5);
    }

    // A negative page width is a value its option does not take, at the value: the page stands
    // in left out with it, one problem.
    const geometry = await refuses(
        'geometry',
        '\\page(p,width:-3in,height:3in)\n',
        3,
        located(1, 15, 'does not take this value'),
    );
    assert.match(geometry.stderr, /: 1 problem: /);
    // Where a source line breaks never matters (LANGUAGE §12, "Paragraphs"): a figure's parts
    // and a list's items on one line, a space between them, make the PDF they make on two lines.
    const art =
        '\\artwork(buoy){\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, fill: black)}\n';
    for (const [name, oneLine, twoLines] of [
        [
            'figure-parts',
            '\\figure(f){\\group(width: 1in, height: 1in){\\buoy} \\caption{A buoy.}}',
            '\\figure(f){\\group(width: 1in, height: 1in){\\buoy}\n\\caption{A buoy.}}',
        ],
        [
            'caption-first',
            '\\figure(f){\\caption{A buoy.} \\group(width: 1in, height: 1in){\\buoy}}',
            '\\figure(f){\\caption{A buoy.}\n\\group(width: 1in, height: 1in){\\buoy}}',
        ],
        ['list-items', '\\list{\\item{One.} \\item{Two.}}', '\\list{\\item{One.}\n\\item{Two.}}'],
    ]) {
        const pdfs = [];
        for (const [form, body] of [
            ['one', oneLine],
            ['two', twoLines],
        ]) {
            const input = await file(
                `${name}-${form}.litryn`,
                `${art}\\paginate(p){\nText.\n\n${body}\n}\n`,
            );
            const output = path.join(directory, `${name}-${form}.pdf`);
            result = compile(input, '-o', output);
            assert.equal(result.status, 0, `${name} ${form}: ${result.stderr}`);
            pdfs.push(await fs.readFile(output));
        }
        assert(pdfs[0].equals(pdfs[1]), `${name}: one line and two lines make one PDF`);
    }
    // \\let names strings, records and lists too (LANGUAGE §3): a string or a number written as
    // a command is shown as text, and `name.field` reads a record's field.
    {
        const input = await file(
            'shared-text.litryn',
            '\\let(edition: "Third edition", year: 2026, card: (width: 30mm, height: 20mm))\n' +
                '\\paginate(p){The \\edition of \\year, \\year copies.}\n' +
                '\\page(q, width: 4in, height: 4in){\\rectangle(x: 1in, y: 1in, width: card.width, ' +
                'height: card.height / 2, fill: black)}\n',
        );
        const facts = path.join(directory, 'shared-text.ltf');
        result = compile(input, '-o', facts);
        assert.equal(result.status, 0, result.stderr);
        assert((await fs.readFile(facts)).includes('The Third edition of 2026, 2026 copies.'));
    }
    await refuses(
        'length-as-text',
        '\\let(gap: 2mm)\n\\paginate(p){A \\gap here.}\n',
        3,
        located(2, 16, 'does not take this value'),
    );
    await refuses(
        'no-field',
        '\\let(card: (width: 1in))\n\\page(p, width: 3in, height: 3in){\\rectangle(x: 0in, y: 0in, ' +
            'width: card.depth, height: 1in, fill: black)}\n',
        3,
        located(2, 69, 'no such field'),
    );
    await file('house.litryn', '\\let(margin: 1in)\n');
    await refuses(
        'value-named-like-a-library',
        '\\use(house, file: "house.litryn")\n\\let(house: 1in)\n\\paginate(p){A.}\n',
        3,
        located(2, 6, 'another declaration already has this name'),
    );
    // One file used under two names: the second \use is left out, its names unknown.
    await refuses(
        'library-used-twice',
        '\\use(house, file: "house.litryn")\n\\use(home, file: "house.litryn")\n\\paginate(p){A.}\n',
        3,
        located(2, 1, 'already used under another name'),
    );
    // Warnings never block (LANGUAGE §12): each is located on stderr, and output is written.
    {
        const input = await file(
            'warnings.litryn',
            [
                '\\style(spare, font-size: 14pt)',
                '\\style(used, font-size: 12pt)',
                "\\command(note, takes: inline){ return doc.block({style = 'scripted', body = body}) }",
                '\\style(scripted, font-size: 10pt)',
                '\\story(s, through: [a]){\\block(used){Words.}}',
                '\\story(e, through: [b]){}',
                '\\page(p, width: 4in, height: 4in, bleed: 0.125in){',
                '  \\frame(a, x: 0.5in, y: 0.5in, width: 3in, height: 1in)',
                '  \\frame(b, x: 3in, y: 2in, width: 1.5in, height: 1in)',
                '  \\rectangle(x: 1in, y: 3in, width: 1in, height: 0.5in, fill: none, stroke: none)',
                '  \\rectangle(x: 2in, y: 3in, width: 1in, height: 0.5in, fill: black)',
                '}',
                '',
            ].join('\n'),
        );
        const output = path.join(directory, 'warnings.pdf');
        result = compile(input, '--evaluate', '-o', output);
        assert.equal(result.status, 0, result.stderr);
        assert.equal(await exists(output), true, 'warnings never block output');
        const warnings = result.stderr.split('\n').filter((line) => line.includes('warning:'));
        assert.deepEqual(
            warnings.map((line) => line.replace(/^.*?:(\d+):\d+: warning: (\w+ \w+).*$/, '$1 $2')),
            ['1 no text', '9 this frame', '9 this frame', '10 this shape'],
            result.stderr,
        );
        assert.doesNotMatch(compile(bare).stderr, /warning:/, 'a clean document warns of nothing');
    }
    // However many problems a document has, each is told once, all in the order of their places, one
    // of a file it includes where the \include stands, and the warnings after them; where they are
    // allowed they are warnings themselves, and stand among the others.
    {
        const paragraphs = 300;
        await file('many-chapter.litryn', '\\paginate(c){A \\nosuch{word}.}\n');
        const input = await file(
            'many.litryn',
            '\\style(spare, font-size: 14pt)\n\\paginate(a){\n' +
                'Words \\nosuch{a}, \\ref(nowhere), \\color(5){b} and \\strong(:){c}.\n\n'.repeat(
                    paragraphs,
                ) +
                '}\n\\include("many-chapter.litryn")\n\\paginate(b){\\nosuch{end}}\n',
        );
        const each = [
            [7, 'no command has this name'],
            [19, 'nothing has this id'],
            [41, 'does not take this value'],
            [58, 'does not fit the syntax'],
            [59, 'does not fit the syntax'],
        ];
        const wanted = [];
        for (let i = 0; i < paragraphs; ++i)
            for (const [column, words] of each) wanted.push(['many', 3 + 2 * i, column, words]);
        const end = 3 + 2 * paragraphs;
        wanted.push(['many-chapter', 1, 16, each[0][1]]);
        wanted.push(['many', end + 2, 14, each[0][1]]);
        for (const [flag, status, kind] of [
            ['--check', 3, undefined],
            ['--allow-problems', 0, 'warning: '],
        ]) {
            result = compile(input, flag, '-o', path.join(directory, 'many.pdf'));
            assert.equal(result.status, status, result.stderr.slice(-2000));
            const told = [
                ...result.stderr.matchAll(/([\w-]+)\.litryn:(\d+):(\d+): (warning: )?(.*)/g),
            ].map(([, name, line, column, of, words]) => [name, +line, +column, of, words]);
            const spare = ['many', 1, 1, 'no text or object uses this style'],
                all = kind ? [spare, ...wanted] : [...wanted, spare];
            assert.equal(told.length, all.length);
            for (const [i, expected] of all.entries()) {
                const [name, line, column, words] = expected,
                    of = expected === spare ? 'warning: ' : kind;
                assert.deepEqual(told[i].slice(0, 4), [name, line, column, of], told[i][4]);
                assert(told[i][4].includes(words), told[i][4]);
            }
        }
    }
    // The page box (LANGUAGE §7): a frame in the slug is page content; past it, it warns.
    {
        const input = await file(
            'slug.litryn',
            [
                '\\document(width: 4in, height: 4in, slug: (right: 0.5in), bleed: (bottom: 0.25in))',
                '\\page(p){',
                '  \\frame(x: 3.5in, y: 0.5in, width: 0.9in, height: 0.3in){Job 12}',
                '  \\frame(x: 1in, y: 3.5in, width: 1in, height: 0.7in){Bled}',
                '  \\frame(x: 3.5in, y: 2in, width: 1.1in, height: 1in){Past}',
                '  \\group(area: bleed, fit: stretch){\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, fill: paper)}',
                '}',
                '',
            ].join('\n'),
        );
        result = compile(input, '-o', path.join(directory, 'slug.pdf'));
        assert.equal(result.status, 0, result.stderr);
        const warnings = result.stderr.split('\n').filter((line) => line.includes('warning:'));
        assert.deepEqual(
            warnings.map((line) => line.replace(/^.*?:(\d+):\d+: warning: (\w+ \w+).*$/, '$1 $2')),
            ['5 this frame'],
            result.stderr,
        );
    }
    // Auto-size (LANGUAGE "Auto-size frames"): a frame grown past its page's bleed warns once,
    // at the frame, once its text is measured; one that stays inside warns of nothing.
    {
        const words = 'Many words in a row. '.repeat(40);
        const input = await file(
            'grown.litryn',
            [
                '\\page(p, width: 4in, height: 4in, bleed: 0.125in){',
                `  \\frame(a, x: 1in, y: 3.5in, width: 2in){${words}}`,
                '  \\frame(b, x: 1in, y: 0.5in, width: 2in, grow: up){Short.}',
                '}',
                '',
            ].join('\n'),
        );
        result = compile(input, '-o', path.join(directory, 'grown.pdf'));
        assert.equal(result.status, 0, result.stderr);
        const warnings = result.stderr.split('\n').filter((line) => line.includes('warning:'));
        assert.deepEqual(
            warnings.map((line) =>
                line.replace(/^.*?:(\d+):\d+: warning: (\w+ \w+ \w+).*$/, '$1 $2'),
            ),
            ['2 this frame grows'],
            result.stderr,
        );
    }
    // `area:` on a group (LANGUAGE §5): a top-level group alone, its own box beside it refused,
    // one box for an artwork's group whichever pages it decorates; images take none (a group
    // fits them).
    await refuses(
        'area-group-nested',
        '\\document(size: a5)\n\\page(p){\\group(x: 1mm){\\group(area: page){\\rectangle(x: 0mm, y: 0mm, width: 1mm, height: 1mm, fill: black)}}}\n',
        3,
        located(2, 38, 'top-level group'),
    );
    await refuses(
        'area-group-width',
        '\\document(size: a5)\n\\page(p){\\group(area: page, width: 3mm, height: 3mm){\\rectangle(x: 0mm, y: 0mm, width: 1mm, height: 1mm, fill: black)}}\n',
        3,
        located(2, 23, 'top-level group'),
    );
    await refuses(
        'area-group-papers',
        [
            '\\document(size: a5, decorations: [wash])',
            '\\artwork(wash){\\group(area: bleed, fit: stretch){\\rectangle(x: 0mm, y: 0mm, width: 1mm, height: 1mm, fill: black)}}',
            '\\page(a){}',
            '\\page(b, size: a6){}',
            '',
        ].join('\n'),
        3,
        located(2, 29, 'one for every page it decorates'),
    );
    // The option is left out and named; the image it was written on reads its file.
    await fs.copyFile('examples/resources/river.png', path.join(directory, 'area.png'));
    await refuses(
        'area-image',
        '\\document(size: a5)\n\\page(p){\\image("area.png", area: page)}\n',
        3,
        located(2, 29, 'this command has no option of this name'),
    );
    await refuses(
        'bleed-sides-mixed',
        '\\document(size: a5, bleed: (inside: 3mm, left: 3mm))\n\\page(p){}\n',
        3,
        located(1, 28, 'bleed, slug'),
    );
    await refuses(
        'paper-unknown',
        '\\document(size: a5, paper-color: cream)\n\\page(p){}\n',
        3,
        located(1, 34, 'not a shared value'),
    );
    // An angle is its own kind (LANGUAGE §12): only an angle's field takes `deg`, and a plain
    // number is no angle. A count written as an angle is an option in error, left out.
    await refuses(
        'angle-columns',
        '\\document(columns: 2deg)\n',
        3,
        located(1, 20, 'does not take this value'),
    );
    await refuses(
        'number-rotation',
        '\\page(p, width: 3in, height: 3in){\\group(rotation: 30){}}\n',
        3,
        located(1, 52, 'does not take this value'),
    );

    // 5: missing dependencies.
    result = run('compile', bare, '-o', unwritten, '--font-dir', path.join(directory, 'none'));
    assert.equal(result.status, 5);
    assert.match(result.stderr, /missing font.*Tinos-Regular\.ttf/);
    assert.equal(await exists(unwritten), false);
    // Text whose family, face or character is not to be had is set all the same (LANGUAGE
    // "Selection"): a family that is not there is told where it is named, by text or not, a face
    // its family lacks once, at the first text in it, characters no family holds where they
    // stand, a character of several parts whole. The words are there, written only with
    // --allow-problems.
    await fs.copyFile(
        'dependencies/fonts/tinos/Tinos-Regular.ttf',
        path.join(directory, 'one.ttf'),
    );
    const one = '\\font("One", file: "one.ttf")\n';
    for (const [name, bytes, places, words] of [
        [
            'family',
            '\\style(basic, font-family:"Unavailable Family")\n\\document(style: basic)\n' +
                '\\paginate(a){Text \\strong{in bold} \\emph{and italic}.}\n',
            [[1, 27]],
            'Text in bold and italic.',
        ],
        [
            'family list',
            '\\document(font-family: ["Unavailable Family", "Tinos"])\n\\paginate(a){Text.}\n',
            [[1, 25]],
            'Text.',
        ],
        [
            'family of no text',
            '\\style(unused, font-family: ["Tinos", "No One", "Never"])\n\\paginate(a){Text.}\n',
            [
                [1, 39],
                [1, 49],
            ],
            'Text.',
        ],
        [
            'families in text',
            '\\paginate(a){\\format(font-family: "No"){One} \\format(font-family: "No"){two}.}\n',
            [
                [1, 35],
                [1, 67],
            ],
            'One two.',
        ],
        [
            'face',
            `${one}\\document(font-family: "One")\n` +
                '\\paginate(a){Lead \\strong{bold} and \\strong{again}, \\emph{slanted}.}\n',
            [
                [3, 27],
                [3, 59],
            ],
            'Lead bold and again, slanted.',
        ],
        [
            'catalogue face',
            '\\paginate(a){\\format(font-family: "IBM Plex Mono", font-weight: 500){Five hundred}.}\n',
            [[1, 70]],
            'Five hundred.',
        ],
        [
            'character',
            '\\paginate(a){One 😀 two 😀😀 three 👩🏽‍🚀 four.}\n',
            [
                [1, 18],
                [1, 27],
                [1, 42],
            ],
            'One 😀 two 😀😀 three 👩🏽‍🚀 four.',
        ],
        [
            'characters parted by spaces',
            '\\paginate(a){One 😀 😀\n😀 two.}\n',
            [[1, 18]],
            'One 😀 😀 😀 two.',
        ],
        [
            'character in a header',
            '\\paginate(a, width: 3in, height: 3in, margin: 0.75in, header: {Run 😀 on})' +
                '{One.\n\n\\break(kind: page)\n\nTwo.}\n',
            [[1, 68]],
            'One. Run 😀 on Two. Run 😀 on',
        ],
    ]) {
        const refused = await refuses(name, bytes, 3, /missing font: no font here has this family/);
        assert.deepEqual(
            [...refused.stderr.matchAll(/:(\d+):(\d+): (?!warning)/g)].map((m) => [+m[1], +m[2]]),
            places,
            `${name}: ${refused.stderr}`,
        );
        const written = path.join(directory, `${name} anyway.pdf`);
        const anyway = compile(
            await file(`${name} anyway.litryn`, bytes),
            '--allow-problems',
            '-o',
            written,
        );
        assert.equal(anyway.status, 0, anyway.stderr);
        reads(written, words, name);
    }
    // No problem at all: the release's symbols have one weight, and its text's own is taken; an
    // emoji's text form where a font has it; and beside a \font for the headings alone, text with
    // no family is the default one's, its bold and italic too.
    for (const [name, bytes, words] of [
        [
            'tick',
            '\\paginate(a){\\heading(level: 1){✓ Done}\n\nIt \\emph{☑ is}.}\n',
            '✓ Done It ☑ is.',
        ],
        ['text form', '\\paginate(a){A ❤️ and ☺︎ end.}\n', 'A ❤️ and ☺︎ end.'],
        [
            'headings alone',
            `${one}\\style(for: \\heading, font-family: "One", font-weight: 400)\n` +
                '\\paginate(a){\\heading(level: 1){Title}\n\nPlain, \\strong{bold}, \\emph{slanted}.}\n',
            'Title Plain, bold, slanted.',
        ],
    ]) {
        const written = path.join(directory, `${name}.pdf`);
        const set = compile(await file(`${name}.litryn`, bytes), '-o', written);
        assert.equal(set.status, 0, set.stderr);
        assert.equal(set.stderr, '', name);
        reads(written, words, name);
    }
    // Problems the catalogue names apart, each with its own words at the bytes it judges.
    for (const [name, bytes, at, words] of [
        [
            'styles-conflict',
            '\\style(for: \\heading, font-size: 20pt)\n\\style(for: \\heading, font-size: 30pt)\n\\paginate(a){\\heading{Hi} text}\n',
            [3, 14],
            'two for: styles, neither built on the other, set this property on this element',
        ],
        [
            'command-declaration',
            '\\command(x, inputs: (body: 1), value: body)\n\\paginate(a){y}\n',
            [1, 22],
            'this \\\\command cannot be declared as written',
        ],
        [
            'page-place',
            '\\paginate(a){\\list{\\item{x \\page{}}}}\n',
            [1, 28],
            "cannot stand here.*belongs at the file's root or between the paragraphs of a text",
        ],
        [
            'row-columns',
            '\\paginate(a){\\table{\\row{a | b}\\row{c}}}\n',
            [1, 32],
            "this row's cells, spans counted with the cells spanning into it, make another number of columns",
        ],
        [
            'matrix-form',
            '\\page(p, size: a5){\\group(matrix: 1){\\rectangle(width: 1in, height: 1in, fill: black)}}\n',
            [1, 35],
            'matrix: is a list of six numbers, \\[a, b, c, d, e, f\\]',
        ],
    ]) {
        await refuses(name, bytes, 3, located(at[0], at[1], words));
    }
    // An image's file is read from the project: missing, it is a problem at the image, which
    // stands in, written only with --allow-problems.
    const figure = await fs.readFile('examples/field-notes.litryn', 'utf8');
    await refuses('resource', figure, 3, /:\d+:\d+: .*no file is at this path/, '--evaluate');
    const missing = compile(
        await file('resource-anyway.litryn', figure),
        '--evaluate',
        '--allow-problems',
        '-o',
        path.join(directory, 'resource-anyway.pdf'),
    );
    assert.equal(missing.status, 0, missing.stderr);
    assert.match(missing.stderr, /:\d+:\d+: .*no file is at this path/);
    await fs.mkdir(path.join(directory, 'resources'), { recursive: true });
    await fs.copyFile('examples/resources/river.png', path.join(directory, 'resources/river.png'));
    assert.equal(compile(await file('figure.litryn', figure), '--check', '--evaluate').status, 0);
    // Other bytes there than the image pins are a problem at the image, which stands in.
    await fs.copyFile('examples/resources/fade.png', path.join(directory, 'resources/river.png'));
    await refuses('pinned', figure, 3, /:\d+:\d+: .*this file's bytes differ/, '--evaluate');
    // A JPEG whose data is cut short is a problem at the image naming it, with the reason: the
    // image is left out and the rest composes, written only with --allow-problems; whole, it
    // compiles.
    const jpeg = await fs.readFile('examples/resources/harbour.jpg');
    const placed = '\\page(p,width:4in,height:4in){\\image("resources/cut.jpg",x:1in,y:1in)}\n';
    await fs.writeFile(
        path.join(directory, 'resources/cut.jpg'),
        jpeg.subarray(0, jpeg.length - 100),
    );
    await refuses(
        'truncated',
        placed,
        3,
        located(1, 31, "this image's file ends before its picture does"),
    );
    const anyway = compile(
        await file('truncated-anyway.litryn', placed),
        '--allow-problems',
        '-o',
        path.join(directory, 'truncated-anyway.pdf'),
    );
    assert.equal(anyway.status, 0, anyway.stderr);
    assert(await exists(path.join(directory, 'truncated-anyway.pdf')), 'written as it composes');
    await fs.writeFile(path.join(directory, 'resources/cut.jpg'), jpeg);
    assert.equal(compile(await file('whole.litryn', placed), '--check').status, 0);
    // A PNG's refusals, each with its reason, from its header or its decoding: cut short, a
    // damaged checksum, a colour profile that does not read, a gamma of zero, animated and with
    // cICP (problems 3215 to 3220 and 3093).
    const river = await fs.readFile('examples/resources/river.png');
    const chunked = (before, type, data) => {
        const head = Buffer.alloc(8);
        head.writeUInt32BE(data.length);
        head.write(type, 4, 'latin1');
        const crc = Buffer.alloc(4);
        crc.writeUInt32BE(zlib.crc32(Buffer.concat([head.subarray(4), data])));
        return Buffer.concat([before.subarray(0, 33), head, data, crc, before.subarray(33)]);
    };
    const profiled = chunked(
        river,
        'iCCP',
        Buffer.concat([Buffer.from('display\0\0', 'latin1'), zlib.deflateSync(Buffer.alloc(40))]),
    );
    const zero = chunked(river, 'gAMA', Buffer.alloc(4));
    const damaged = Buffer.from(river);
    damaged[damaged.length - 30] ^= 0xff; // Inside the image data.
    const pngs = [
        [
            'cut',
            river.subarray(0, river.length - 20),
            "this image's file ends before its picture does",
        ],
        ['damaged', damaged, "this image's data is damaged"],
        ['profiled', profiled, "this image's embedded colour profile cannot be used"],
        ['zero', zero, "this PNG's gamma or chromaticities \\(gAMA, cHRM\\) make no colours"],
        ['animated', chunked(river, 'acTL', Buffer.alloc(8)), 'this PNG is animated \\(APNG\\)'],
        ['wide', chunked(river, 'cICP', Buffer.from([9, 16, 0, 1])), 'this PNG gives its colours'],
    ];
    for (const [name, bytes, message] of pngs) {
        await fs.writeFile(path.join(directory, `resources/${name}.png`), bytes);
        await refuses(
            `png ${name}`,
            `\\page(p,width:4in,height:4in){\\image("resources/${name}.png",x:1in,y:1in)}\n`,
            3,
            located(1, 31, message),
        );
    }
    // Every PNG form compiles: grey, grey and alpha, palette with tRNS, 16 bits (fixtures from
    // tests/png/make_fixtures.py).
    for (const form of ['grey1', 'grey16-trns', 'grey-alpha16', 'palette8-trns', 'rgba16']) {
        await fs.copyFile(`tests/png/${form}.png`, path.join(directory, `resources/${form}.png`));
        const input = await file(
            `${form}.litryn`,
            `\\page(p,width:4in,height:4in){\\image("resources/${form}.png",x:1in,y:1in)}\n`,
        );
        const result = compile(input, '-o', path.join(directory, `${form}.pdf`));
        assert.equal(result.status, 0, `${form}: ${result.stderr}`);
    }
    // A TIFF's refusals, each with its reason (problems 3221 to 3223, 3215 and 3216; fixtures
    // from tests/tiff/make_fixtures.py): JPEG inside, another compression, a form not read, cut
    // short, its LZW data damaged; and every admitted form compiles.
    const lzw = await fs.readFile('tests/tiff/rgb8-lzw.tif');
    const scrambled = Buffer.from(lzw);
    for (let k = 16; k < 40; ++k) scrambled[k] ^= 0x5a; // Inside the first strip's codes.
    const tiffs = [
        ['jpeg', await fs.readFile('tests/tiff/refused-jpeg.tif'), 'this TIFF holds JPEG'],
        [
            'group4',
            await fs.readFile('tests/tiff/refused-group4.tif'),
            "this TIFF's compression is not implemented",
        ],
        [
            'palette',
            await fs.readFile('tests/tiff/refused-palette.tif'),
            "this TIFF's form is not implemented",
        ],
        [
            'float',
            await fs.readFile('tests/tiff/refused-float.tif'),
            "this TIFF's form is not implemented",
        ],
        ['cut', lzw.subarray(0, 300), "this image's file ends before its picture does"],
        ['scrambled', scrambled, "this image's data is damaged"],
    ];
    for (const [name, bytes, message] of tiffs) {
        await fs.writeFile(path.join(directory, `resources/${name}.tif`), bytes);
        await refuses(
            `tiff ${name}`,
            `\\page(p,width:4in,height:4in){\\image("resources/${name}.tif",x:1in,y:1in)}\n`,
            3,
            located(1, 31, message),
        );
    }
    for (const form of (await fs.readdir('tests/tiff')).filter(
        (f) => f.endsWith('.tif') && !f.startsWith('refused-'),
    )) {
        await fs.copyFile(`tests/tiff/${form}`, path.join(directory, `resources/${form}`));
        const input = await file(
            `${form}.litryn`,
            `\\page(p,width:4in,height:4in){\\image("resources/${form}",x:1in,y:1in)}\n`,
        );
        const result = compile(input, '-o', path.join(directory, `${form}.pdf`));
        assert.equal(result.status, 0, `${form}: ${result.stderr}`);
    }
    // A TIFF with alpha casts a blurred shadow and glow from its alpha, as a PNG does; a hard
    // shadow (blur 0) of one copies the TIFF's rectangle in its paint through an alpha mask of
    // the TIFF itself.
    await fs.copyFile('examples/resources/star.tif', path.join(directory, 'resources/star.tif'));
    const shaded = (blur) =>
        `\\page(p,width:4in,height:4in){\\group(x:1in,y:1in,shadow:(offset:(x:2mm,y:2mm),blur:${blur}),glow:(blur:1mm)){\\image("resources/star.tif",x:0in,y:0in)}}\n`;
    const softly = compile(await file('star-shadow.litryn', shaded('1.5mm')), '--check');
    assert.equal(softly.status, 0, softly.stderr);
    {
        const pdf = path.join(directory, 'star-hard.pdf');
        const hard = compile(
            await file(
                'star-hard.litryn',
                `\\page(p,width:4in,height:4in){\\group(x:1in,y:1in,shadow:(offset:(x:2mm,y:2mm),blur:0mm)){\\image("resources/star.tif",x:0in,y:0in)}}\n`,
            ),
            '-o',
            pdf,
        );
        assert.equal(hard.status, 0, `star hard shadow: ${hard.stderr}`);
        const bytes = pdfText(await fs.readFile(pdf));
        assert.equal(
            bytes.split('/S /Alpha /G').length - 1,
            1,
            'star hard shadow: one alpha mask, of the TIFF',
        );
    }
    // A PNG's colours and orientation in the PDF (PUBLISHING "Immutable image paint"): a
    // profile other than sRGB carried as /ICCBased, its iCCP stream as it is; a gAMA as
    // /CalRGB, a grey one's as /CalGray of one channel; one within 5% of 1/2.2 untagged; an eXIf
    // quarter turn placed as the picture shown, 640 by 400 stored, 2in wide and 3.2in tall.
    {
        const s15 = (v) => {
            const b = Buffer.alloc(4);
            b.writeInt32BE(Math.round(v * 65536));
            return b;
        };
        // A display profile, version 2.1, its red and green colorants swapped, gamma 1.
        const xyz = (x, y, z) =>
            Buffer.concat([Buffer.from('XYZ \0\0\0\0', 'latin1'), s15(x), s15(y), s15(z)]);
        const curve = Buffer.from('curv\0\0\0\0\0\0\0\x01\x01\0\0\0', 'latin1');
        const tags = [
            ['rXYZ', xyz(0.3851, 0.7169, 0.0971)],
            ['gXYZ', xyz(0.4361, 0.2225, 0.0139)],
            ['bXYZ', xyz(0.1431, 0.0606, 0.7141)],
            ['rTRC', curve],
            ['gTRC', curve],
            ['bTRC', curve],
        ];
        const base = 132 + 12 * tags.length;
        const table = Buffer.alloc(4 + 12 * tags.length);
        table.writeUInt32BE(tags.length);
        let at = base;
        tags.forEach(([name, body], k) => {
            table.write(name, 4 + 12 * k, 'latin1');
            table.writeUInt32BE(at, 8 + 12 * k);
            table.writeUInt32BE(body.length, 12 + 12 * k);
            at += body.length;
        });
        const header = Buffer.alloc(128);
        header.writeUInt32BE(at);
        header.writeUInt32BE(0x02100000, 8);
        header.write('mntrRGB XYZ ', 12, 'latin1');
        header.write('acsp', 36, 'latin1');
        const profile = Buffer.concat([header, table, ...tags.map(([, body]) => body)]);
        const stream = zlib.deflateSync(profile);
        const gamma = (value) => {
            const b = Buffer.alloc(4);
            b.writeUInt32BE(value);
            return b;
        };
        // eXIf: big-endian TIFF, one IFD0 entry, orientation 6.
        const exif = Buffer.from([
            77, 77, 0, 42, 0, 0, 0, 8, 0, 1, 1, 18, 0, 3, 0, 0, 0, 1, 0, 6, 0, 0, 0, 0, 0, 0,
        ]);
        const grey = await fs.readFile('tests/png/grey8.png');
        const palette = await fs.readFile('tests/png/palette8.png');
        const cases = [
            [
                'iccp',
                chunked(
                    river,
                    'iCCP',
                    Buffer.concat([Buffer.from('swapped\0\0', 'latin1'), stream]),
                ),
            ],
            ['linear', chunked(river, 'gAMA', gamma(100000))],
            ['grey-linear', chunked(grey, 'gAMA', gamma(100000))],
            ['near-srgb', chunked(river, 'gAMA', gamma(45455))],
            ['turned', chunked(river, 'eXIf', exif)],
            // A palette passed through as /Indexed over its profile or calibrated space.
            [
                'palette-iccp',
                chunked(
                    palette,
                    'iCCP',
                    Buffer.concat([Buffer.from('swapped\0\0', 'latin1'), stream]),
                ),
            ],
            ['palette-linear', chunked(palette, 'gAMA', gamma(100000))],
        ];
        const pdfs = {};
        for (const [name, bytes] of cases) {
            await fs.writeFile(path.join(directory, `resources/${name}.png`), bytes);
            const input = await file(
                `${name}.litryn`,
                `\\page(p,width:4in,height:5in){\\image("resources/${name}.png",x:1in,y:1in,width:2in)}\n`,
            );
            const output = path.join(directory, `${name}.pdf`);
            const result = compile(input, '-o', output);
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            pdfs[name] = await fs.readFile(output);
        }
        const text = (name) => pdfText(pdfs[name]);
        assert.match(text('iccp'), /\/ColorSpace \[\/ICCBased \d+ 0 R ?\]/);
        // The iCCP's own zlib stream, as it is (pdfText would inflate it: read the bytes).
        assert.match(
            pdfs.iccp.toString('latin1'),
            /<< \/N 3 \/Filter \/FlateDecode \/Length \d+ 0 R ?>>\nstream\n/,
        );
        assert(
            pdfs.iccp.includes(
                Buffer.concat([Buffer.from('stream\n'), stream, Buffer.from('\nendstream')]),
            ),
        );
        assert.match(
            text('linear'),
            /\/ColorSpace \[\/CalRGB << \/WhitePoint \[\.9504\d* 1 1\.089\d*\s*\] \/Gamma \[1 1 1\s*\] \/Matrix \[\.4123/,
        );
        assert.match(
            text('grey-linear'),
            /\/ColorSpace \[\/CalGray << \/WhitePoint \[[^\]]*\] \/Gamma 1\s*>>\]/,
        );
        assert.match(
            text('palette-iccp'),
            /\/ColorSpace \[\/Indexed \[\/ICCBased \d+ 0 R ?\] 255 <[0-9a-f]{1536}>\]/,
        );
        assert.match(
            text('palette-linear'),
            /\/ColorSpace \[\/Indexed \[\/CalRGB << \/WhitePoint \[[^\]]*\] \/Gamma \[[^\]]*\] \/Matrix \[[^\]]*\]>>\] 255 <[0-9a-f]{1536}>\]/,
        );
        for (const name of ['palette-iccp', 'palette-linear'])
            assert(!text(name).includes('/SMask '), name);
        for (const name of ['near-srgb', 'turned'])
            assert(!/ICCBased|CalRGB|CalGray/.test(text(name)), name);
        assert.match(text('near-srgb'), /\/ColorSpace \/DeviceRGB/);
        // The quarter turn: the image's unit square onto 2in by 3.2in at (1in, 1in), y down.
        const placed = /\n(\S+) (\S+) (\S+) (\S+) (\S+) (\S+) cm \/im\d+ Do/.exec(text('turned'));
        assert(placed, 'turned: no image placement');
        assert.deepEqual(placed.slice(1).map(Number), [0, 3.2, 2, 0, 1, 1]);
        assert(!/ -0? /.test(placed[0]));
    }
    // No fixed ceiling on an image: a PNG wider and taller than the former 4096 pixels, past the
    // former 4,194,304 pixels and 32 MiB, compiles, its pixels written to the PDF exactly: an
    // opaque RGB file's own zlib stream, its rows read by PNG's predictors.
    {
        const [width, height] = [5000, 4100];
        const row = Buffer.alloc(1 + width * 3);
        for (let x = 0; x < width; ++x) row.writeUIntBE(0x2a5c9e, 1 + x * 3, 3);
        const header = Buffer.alloc(13);
        header.writeUInt32BE(width, 0);
        header.writeUInt32BE(height, 4);
        header[8] = 8;
        header[9] = 2;
        const pngChunk = (type, data) => {
            const head = Buffer.alloc(8);
            head.writeUInt32BE(data.length);
            head.write(type, 4, 'latin1');
            const crc = Buffer.alloc(4);
            crc.writeUInt32BE(zlib.crc32(Buffer.concat([head.subarray(4), data])));
            return Buffer.concat([head, data, crc]);
        };
        const rows = Buffer.concat(Array(height).fill(row));
        const idat = zlib.deflateSync(rows);
        const large = Buffer.concat([
            Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
            pngChunk('IHDR', header),
            pngChunk('IDAT', idat),
            pngChunk('IEND', Buffer.alloc(0)),
        ]);
        await fs.writeFile(path.join(directory, 'resources/large.png'), large);
        // Effective resolution as placed (LANGUAGE §12, a warning): 300 by 200 pixels at 2in
        // wide is exactly 150 ppi, no warning; wider, or scaled by its group, it warns once a file,
        // at the \image of its lowest placement, with that resolution.
        {
            const small = Buffer.alloc(13);
            small.writeUInt32BE(300, 0);
            small.writeUInt32BE(200, 4);
            small[8] = 8;
            small[9] = 2;
            const plain = Buffer.alloc(1 + 300 * 3, 0x80);
            plain[0] = 0;
            for (const [name, grey] of [
                ['small', 0x80],
                ['paler', 0x90],
                ['darker', 0x70],
            ]) {
                plain.fill(grey, 1);
                await fs.writeFile(
                    path.join(directory, `resources/${name}.png`),
                    Buffer.concat([
                        Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
                        pngChunk('IHDR', small),
                        pngChunk('IDAT', zlib.deflateSync(Buffer.concat(Array(200).fill(plain)))),
                        pngChunk('IEND', Buffer.alloc(0)),
                    ]),
                );
            }
            const lowly = async (body) =>
                compile(await file('lowly.litryn', body), '-o', path.join(directory, 'lowly.pdf'));
            let low = await lowly(
                '\\page(p,width:8in,height:8in){\\image("resources/small.png",x:1in,y:1in,width:2in)}\n',
            );
            assert.equal(low.status, 0, low.stderr);
            assert.doesNotMatch(low.stderr, /warning:/, 'exactly 150 ppi is enough');
            low = await lowly(
                [
                    '\\page(p,width:8in,height:8in){',
                    '\\image("resources/small.png",x:1in,y:1in,width:2in)',
                    '\\group(x:1in,y:4in,scale:150%){\\image("resources/small.png",x:0in,y:0in,width:2in)}',
                    '\\group(x:4in,y:4in,rotation:90deg){\\image("resources/small.png",x:0in,y:0in,width:2.5in)}',
                    '}',
                    '',
                ].join('\n'),
            );
            assert.equal(low.status, 0, low.stderr);
            const lines = low.stderr.split('\n').filter((line) => line.includes('warning:'));
            assert.equal(lines.length, 1, low.stderr);
            assert.match(
                lines[0],
                /:3:39: warning: this image prints at fewer than 150 pixels per inch/,
            );
            assert.match(
                lines[0],
                /\(resources\/small\.png, 100 ppi\)$/,
                'its lowest: scaled by 150%',
            );
            // Of several files each warns by itself, in the order of their places: one placed
            // twice alike at its first, and one only a text shows last, at none.
            const placed = (name, y, inches) =>
                `\\image("resources/${name}.png",x:1in,y:${y}in,width:${inches}in)`;
            low = await lowly(
                [
                    '\\page(p,width:8in,height:8in){',
                    placed('small', 0, 3),
                    placed('paler', 1, 4),
                    placed('small', 2, 5),
                    placed('small', 3, 5),
                    '\\frame(f,x:1in,y:6in,width:4in,height:2in){\\image("resources/darker.png",width:2.5in)}',
                    '}',
                    '',
                ].join('\n'),
            );
            assert.equal(low.status, 0, low.stderr);
            assert.deepEqual(
                low.stderr
                    .split('\n')
                    .filter((line) => line.includes('warning:'))
                    .map((line) => line.replace(/^.*?(:\d+)?(:\d+)?: warning: .*\(/, '$1 (')),
                [
                    ':3 (resources/paler.png, 74 ppi)',
                    ':4 (resources/small.png, 60 ppi)',
                    " (a figure's resources/darker.png, 119 ppi)",
                ],
            );
        }
        const input = await file(
            'large.litryn',
            '\\page(p,width:8in,height:8in){\\image("resources/large.png",x:1in,y:1in,width:6in)}\n',
        );
        const output = path.join(directory, 'large.pdf');
        const result = compile(input, '-o', output);
        assert.equal(result.status, 0, result.stderr);
        const pdf = await fs.readFile(output);
        assert(pdf.includes(`/Width ${width} /Height ${height}`), 'the whole picture is written');
        assert(
            pdf.includes(
                `/Filter /FlateDecode /DecodeParms << /Predictor 15 /Colors 3 /BitsPerComponent 8 /Columns ${width} >>`,
            ),
            'its rows by PNG predictors',
        );
        const at = pdf.indexOf(Buffer.concat([Buffer.from('>>\nstream\n'), idat]));
        assert(at > 0 && !pdf.includes('/SMask '), 'its own zlib stream, no soft mask');
        assert(zlib.inflateSync(pdf.subarray(at + 10, at + 10 + idat.length)).equals(rows));
    }
    // A PDF cut short does not read, and a page past its last is not in it: each a problem at the
    // image, with its reason.
    const leaflet = await fs.readFile('examples/resources/leaflet.pdf');
    const page = (n) =>
        `\\page(p,width:4in,height:4in){\\image("resources/cut.pdf",x:1in,y:1in,pdf-page:${n})}\n`;
    await fs.writeFile(path.join(directory, 'resources/cut.pdf'), leaflet.subarray(0, 1000));
    await refuses('truncated PDF', page(1), 3, located(1, 31, 'this PDF does not read'));
    await fs.writeFile(path.join(directory, 'resources/cut.pdf'), leaflet);
    assert.equal(compile(await file('pages.litryn', page(2)), '--check').status, 0);
    await refuses(
        'PDF page',
        page(3),
        3,
        located(1, 31, 'this PDF has fewer pages than pdf-page asks for'),
    );
    // An SVG that does not read, or one with text, is a problem at the image, with its reason; a
    // plain one compiles.
    const drawing = (body) =>
        `<svg xmlns="http://www.w3.org/2000/svg" width="1in" height="1in">${body}</svg>`;
    const placedSvg = '\\page(p,width:4in,height:4in){\\image("resources/mark.svg",x:1in,y:1in)}\n';
    await fs.writeFile(path.join(directory, 'resources/mark.svg'), drawing('<g>'));
    await refuses('broken SVG', placedSvg, 3, located(1, 31, 'this SVG does not read'));
    await fs.writeFile(path.join(directory, 'resources/mark.svg'), drawing('<text>Hi</text>'));
    await refuses(
        'SVG text',
        placedSvg,
        3,
        located(1, 31, 'this SVG has text a placed SVG cannot set'),
    );
    await fs.writeFile(
        path.join(directory, 'resources/mark.svg'),
        drawing('<circle cx="48" cy="48" r="40"/>'),
    );
    assert.equal(compile(await file('drawing.litryn', placedSvg), '--check').status, 0);
    await fs.rm(path.join(directory, 'resources'), { recursive: true });

    // No source ceiling (DEVELOPMENT "No artificial limits"): past the former 1 MiB, root text gets its located diagnostic.
    const large = await file('large.litryn', Buffer.alloc(1048577, 0x61));
    result = compile(large, '--check');
    assert.equal(result.status, 3);
    assert.doesNotMatch(result.stderr, /byte limit/);

    // No page ceiling (DEVELOPMENT "No artificial limits"): a flow past the former 1,024 pages compiles whole.
    {
        const long = await file(
            'long-flow.litryn',
            '\\paginate(s,height:1.25in,margin:(top:0.1in,bottom:0.1in)){' +
                `${'A paragraph of ordinary length.\n\n'.repeat(5400)}}\n`,
        );
        const result = compile(long, '--check', '--verbose');
        assert.equal(result.status, 0, result.stderr);
        assert(Number(/pages=(\d+)/.exec(result.stderr)[1]) > 1024, result.stderr);
    }

    // A break cannot advance a header or footer. Keep it as a located problem
    // and still write the page when output with problems was requested.
    for (const part of ['header', 'footer']) {
        for (const kind of ['page', 'column']) {
            const name = part + '-break-' + kind;
            const command = '\\break(' + kind + ')';
            const bytes =
                '\\document(hyphenate: false, margin: 2in)\n' +
                '\\paginate(t, ' +
                part +
                ': {Top\n\n' +
                command +
                '\n\nMore}){Text.}\n';
            const input = await file(name + '.litryn', bytes);
            const output = path.join(directory, name + '.pdf');
            const written = compile(input, '--allow-problems', '-o', output);
            assert.equal(written.status, 0, name + ': ' + written.stderr);
            assert.match(written.stderr, /:4:1: warning: .*\\break/);
            assert(written.stderr.includes('4 | ' + command + '\n'), written.stderr);
            assert.match(written.stderr, /1 problem,/);
            assert.doesNotMatch(written.stderr, /blocks output|overset/);
            const pages = pdfText(await fs.readFile(output)).match(/\/Type \/Page\b/g);
            assert.equal(pages?.length, 1, name);
            assert.equal(await fs.readFile(input, 'utf8'), bytes);
            await refuses(name + '-strict', bytes, 3, located(4, 1, '.*\\\\break'));
        }
    }

    // 7: blocking preflight refuses every format and --check.
    const overset =
        '\\page(p,width:3in,height:3in){\\frame(f,x:0.5in,y:0.5in,width:2in,height:0.5in)}\n' +
        '\\story(s,through:[f]){' +
        'word '.repeat(400) +
        '}\n';
    await refuses('overset', overset, 7, located(2, 7, 'story s blocks output: overset'));
    // A header taller than its margin is reported at the option that writes it, by what it is.
    await refuses(
        'overset-header',
        '\\document(size: a6, margin: 0.4in, header: {One\\newline Two\\newline Three\\newline Four})\n' +
            '\\paginate{Text.}\n',
        7,
        located(1, 44, "this header blocks output: taller than its page's margin"),
    );
    const oversetFile = await file('overset-check.litryn', overset);
    assert.equal(compile(oversetFile, '--check').status, 7);
    for (const extension of ['svg', 'ltf']) {
        const output = path.join(directory, 'overset.' + extension);
        assert.equal(compile(oversetFile, '-o', output).status, 7);
        assert.equal(await exists(output), false, 'facts and SVG never claim a blocked document');
    }
    result = compile(oversetFile, '--check', '--json');
    assert.deepEqual(JSON.parse(result.stdout).diagnostics[0].line, 2);
    await refuses(
        'unplaced',
        '\\page(p,width:3in,height:3in){\n' +
            '  \\frame(f,x:0in,y:0in,width:2in,height:1in)\n' +
            '}\n' +
            '\\story(orphan,through:[]){Nowhere to go.}\n' +
            '\\story(s,through:[f]){Here.}\n' +
            '\n',
        7,
        /story orphan blocks output:.* unplaced/,
    );
    // A story alone places nothing: it needs a flow or a frame and is never appended after
    // a back cover, and a story named `main` gets no special treatment.
    for (const id of ['text', 'main'])
        await refuses(
            'unplaced-' + id,
            `\\page(back,width:6in,height:9in)\n\\story(${id},through:[]){Prose.}\n`,
            7,
            new RegExp(`story ${id} blocks output:.* unplaced`),
        );
    // A field a declaration does not have is located at its own bytes.
    await refuses(
        'unknown-story-field',
        '\\story(s,through:[],nonsense:t){A}\n',
        3,
        located(1, 21, 'this command has no option of this name'),
    );
    await refuses(
        'unknown-document-field',
        '\\document(nonsense:t)\n',
        3,
        located(1, 11, 'this command has no option of this name'),
    );
    // Gradient text (LANGUAGE §5): its underline, strike and overline in the text's colour paint
    // its gradient, but a text-stroke without its own paint would take the text's one colour,
    // which a gradient is not; located at the stroke, else at the colour.
    const dusk = '\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)]))\n';
    const framed = '\\page(p,width:4in,height:3in){\\frame(f,x:1in,y:1in,width:2in,height:1in)}\n';
    await refuses(
        'gradient-text-stroke',
        dusk +
            '\\style(g,color:dusk,text-stroke:(width:1pt))\n\\story(s,through:[f]){\\format(g){Glow}}\n' +
            framed,
        3,
        located(2, 33, 'a text-stroke has one colour'),
    );
    await refuses(
        'gradient-inherited-text-stroke',
        dusk +
            '\\style(g,color:dusk)\n\\story(s,through:[f]){\\format(text-stroke:(width:1pt)){\\format(g){Glow}}}\n' +
            framed,
        3,
        located(2, 16, 'a text-stroke has one colour'),
    );
    // Its lines in its colour, and lines and a stroke with their own paint, gradients among them,
    // are drawn: each gradient line clips its shade in the PDF.
    {
        const input = await file(
            'gradient-lines.litryn',
            dusk +
                '\\style(g,color:dusk,underline:true,strike:(paint:dusk,width:1pt),' +
                'overline:(paint:black),text-stroke:(paint:black,width:1pt))\n' +
                '\\story(s,through:[f]){\\format(g){Glow}}\n' +
                framed,
        );
        const output = path.join(directory, 'gradient-lines.pdf');
        const result = compile(input, '-o', output);
        assert.equal(result.status, 0, result.stderr);
    }
    await refuses(
        'duplicate-paginate',
        '\\paginate(text){A}\n\\story(text,through:[]){B}\n',
        3,
        located(2, 8, 'share one namespace of ids'),
    );
    // The later of two paginates sharing an id keeps its text and its page; the reference reads
    // the first.
    {
        const input = await file(
            'paginate-id-twice.litryn',
            '\\paginate(river){A}\n\\paginate(river){B}\n\\paginate(sea){See \\ref(river).}\n',
        );
        const output = path.join(directory, 'paginate-id-twice.pdf');
        const result = compile(input, '-o', output, '--allow-problems', '--json');
        assert.equal(result.status, 0, result.stderr);
        assert.match(result.stderr, /:2:11: .*another element already has this id/);
        assert.equal(JSON.parse(result.stdout).pages, 3, result.stdout);
    }

    // Several pages have one standalone SVG each; this format refuses, pdf exports.
    const pages = storySource('', 'A paragraph of ordinary length.\n\n'.repeat(60));
    const long = await file('long.litryn', pages);
    result = compile(long, '-o', path.join(directory, 'long.svg'), '--json');
    assert.equal(result.status, 2, result.stderr);
    assert.match(result.stderr, /svg output holds one page.*use --format pdf/);
    assert.equal(await exists(path.join(directory, 'long.svg')), false);
    result = compile(long, '-o', path.join(directory, 'long.pdf'), '--json');
    assert.equal(result.status, 0, result.stderr);
    assert(JSON.parse(result.stdout).pages > 1);

    // An operational failure is neither a language nor a usage refusal.
    assert.equal(compile(path.join(directory, 'absent.litryn'), '--check').status, 1);
    result = compile(bare, '-o', path.join(directory, 'absent-directory', 'out.pdf'));
    assert.equal(result.status, 1, result.stderr);
    // Four identities: only the language gates acceptance; the rest warn unless exact
    // proof reproduction was asked. Nothing is rewritten in any of these runs.
    const bodyBytes = storySource('', 'Plain text.');
    const body = await file('identities.litryn', bodyBytes);
    const identities = JSON.parse(compile(body, '--check', '--json').stdout).identities;
    assert.equal(identities.language.version, 1);
    assert.equal(identities.layout.profile, 'native-live-v1');
    {
        // Start alignment follows the paragraph's direction with or without a composition record.
        const page =
            '\\story(s,through:[f]){\u05e9\u05dc\u05d5\u05dd}\n\\page(p,width:6in,height:9in){' +
            '\\frame(f,x:1in,y:1in,width:3in,height:2in)}\n';
        const paint = async (name, text) => {
            const output = path.join(directory, `${name}.svg`);
            const run = compile(await file(`${name}.litryn`, text), '-o', output);
            assert.equal(run.status, 0, run.stderr);
            return fs.readFile(output);
        };
        assert.deepEqual(
            await paint('rtl-plain', page),
            await paint(
                'rtl-declared',
                '\\style(basic,align:start)\n\\document(style:basic)\n' + page,
            ),
            'a record stating the default paints the same right-aligned line',
        );
    }
    assert.match(identities.resources.sha256, /^[0-9a-f]{64}$/);
    assert.equal(identities.resources.fonts.length, 4);
    assert.match(identities.build.sha256, /^[0-9a-f]{64}$/);
    const expect = (over = {}) => [
        '--expect-layout',
        over.layout ?? identities.layout.profile,
        '--expect-resources',
        over.resources ?? identities.resources.sha256,
        '--expect-build',
        over.build ?? identities.build.sha256,
    ];
    let answer = compile(body, '--check', '--json', ...expect(), '--require-exact-proof');
    assert.equal(answer.status, 0, answer.stderr);
    assert.equal(JSON.parse(answer.stdout).compatibility.build, 'match');
    for (const field of ['layout', 'resources', 'build']) {
        const stated = expect({ [field]: 'other' });
        answer = compile(body, '--check', ...stated);
        assert.equal(answer.status, 0, 'a nonsemantic difference warns: ' + answer.stderr);
        assert.match(answer.stderr, /warning: .* differs/);
        answer = compile(body, '--check', ...stated, '--require-exact-proof');
        assert.equal(answer.status, 5, 'exact proof refuses: ' + answer.stderr);
        assert.match(answer.stderr, /refused: .* differs/);
    }
    answer = compile(body, '--check', '--require-exact-proof');
    assert.equal(answer.status, 2);
    // The resources are what the composed document was set with, wherever it was read from: the
    // hyphenation data its text asked for, by its contents or as missing or damaged, and an image
    // only its Lua names. Exact proof is refused once composed, the file there before kept.
    {
        const narrow = await file(
            'proved.litryn',
            '\\paginate(main, width: 180pt, margin: 20pt){' +
                'Conferences on typography and hyphenation are extraordinary. '.repeat(4) +
                '}\n',
        );
        const output = path.join(directory, 'proved.pdf');
        const prove = (packs, ...args) =>
            compile(narrow, '--json', '-o', output, '--date', '2026-12-26', ...packs, ...args);
        answer = prove([]);
        assert.equal(answer.status, 0, answer.stderr);
        const whole = await fs.readFile('dependencies/hyphenation/packs/en-us.hyph');
        const { resources } = JSON.parse(answer.stdout).identities;
        assert.deepEqual(resources.hyphenation, [
            { file: 'en-us.hyph', state: 'read', digest: whole.subarray(-32).toString('hex') },
        ]);
        const proof = await fs.readFile(output);
        const stated = expect({ resources: resources.sha256 });
        // The same patterns under another licence's name: a pack ends with the digest of the rest.
        const relicensed = Buffer.from(whole);
        relicensed.write('l', relicensed.indexOf('LicenseRef-hyph-en-us'));
        createHash('sha256')
            .update(relicensed.subarray(0, -32))
            .digest()
            .copy(relicensed, whole.length - 32);
        const damaged = Buffer.from(whole);
        damaged[damaged.length - 1] ^= 1;
        for (const [name, pack, state] of [
            ['copied', whole, 'read'],
            ['relicensed', relicensed, 'read'],
            ['damaged', damaged, 'damaged'],
            ['without', null, 'missing'],
        ]) {
            const packs = await fs.mkdtemp(path.join(directory, `proof-${name}-`));
            if (pack) await fs.writeFile(path.join(packs, 'en-us.hyph'), pack);
            const same = name === 'copied';
            await fs.writeFile(output, 'kept');
            answer = prove(['--hyphenation', packs], ...stated, '--require-exact-proof');
            const report = JSON.parse(answer.stdout);
            assert.equal(answer.status, same ? 0 : 5, `${name}: ${answer.stderr}`);
            assert.equal(report.compatibility.resources, same ? 'match' : 'mismatch', name);
            assert.equal(report.identities.resources.hyphenation[0].state, state, name);
            assert.deepEqual(await fs.readFile(output), same ? proof : Buffer.from('kept'), name);
            if (!same) assert.match(answer.stderr, /refused: pinned resources differs/, name);
            // Without exact proof the difference warns and the document is written.
            answer = prove(['--hyphenation', packs], ...stated);
            assert.equal(answer.status, 0, `${name}: ${answer.stderr}`);
            assert.equal(/warning: pinned resources differs/.test(answer.stderr), !same, name);
            assert.equal((await fs.readFile(output)).subarray(0, 5).toString(), '%PDF-', name);
            // A chosen release (LANGUAGE §7) is its hyphenation data too, by its contents, of
            // which only the files the text asks for are looked at.
            await fs.writeFile(output, 'kept');
            answer = prove(['--hyphenation', packs], '--release', '2026.1');
            assert.equal(answer.status, same ? 0 : 5, `${name}: ${answer.stderr}`);
            assert.deepEqual(await fs.readFile(output), same ? proof : Buffer.from('kept'), name);
            if (!same)
                assert.match(
                    answer.stderr,
                    state === 'read'
                        ? /: en-us\.hyph differs from release 2026\.1's: digest \w{64}, the release's 13cab0be/
                        : new RegExp(`: en-us\\.hyph is ${state}, and release 2026\\.1 `),
                    name,
                );
        }
        // A build that differs is said before composing, when the resources are not yet known.
        answer = prove(
            [],
            ...expect({ resources: resources.sha256, build: 'other' }),
            '--require-exact-proof',
        );
        assert.equal(answer.status, 5, answer.stderr);
        assert.equal(JSON.parse(answer.stdout).compatibility.resources, 'unknown');
        const plate = await file(
            'plate.litryn',
            '\\command(plate, returns: blocks){ return ' +
                "doc.figure{doc.image{file = 'plate.png', width = 30 * mm}} }\n" +
                '\\paginate(main){\\plate}\n',
        );
        const drawn = async (image) => {
            await fs.copyFile(`examples/resources/${image}.png`, path.join(directory, 'plate.png'));
            answer = compile(plate, '--check', '--json', '--evaluate');
            assert.equal(answer.status, 0, answer.stderr);
            return JSON.parse(answer.stdout).identities.resources.sha256;
        };
        assert.equal(await drawn('river'), await drawn('river'));
        assert.notEqual(await drawn('river'), await drawn('fade'), 'the image Lua names is proved');
    }
    answer = compile(body, '--check', '--expect-language', '99');
    assert.equal(answer.status, 3);
    assert.match(answer.stderr, /version 99 is not supported .* unchanged .* nothing was migrated/);
    assert.equal(await fs.readFile(body, 'utf8'), bodyBytes);
    assert.equal(compile(body, '--check', '--expect-language', '1').status, 0);
    {
        // The release (LANGUAGE §7): a tool setting naming the bundled data, never source.
        // Its pins equal the manifests of the files and providers this build carries.
        const release = identities.release;
        assert.equal(release.name, '2026.1');
        assert.equal(release.chosen, false);
        const manifest = async (at) => JSON.parse(await fs.readFile(at, 'utf8'));
        const tinos = await manifest('dependencies/fonts/tinos/manifest.json');
        assert.deepEqual(
            release.family,
            ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) => ({
                file: `Tinos-${face}.ttf`,
                sha256: tinos.sha256[`Tinos-${face}.ttf`],
            })),
        );
        const stix = await manifest('dependencies/fonts/stix-two-math/manifest.json');
        assert.equal(release.math.sha256, stix.sha256[release.math.file]);
        const patterns = await manifest('dependencies/hyphenation/manifest.json');
        assert.equal(release.hyphenation, `hyph-utf8 ${patterns.snapshot}`);
        const breaks = await manifest('dependencies/libunibreak/manifest.json');
        assert.equal(release.lineBreaking, `libunibreak UAX #14 revision ${breaks.uax14_revision}`);
        const harfbuzz = await fs.readFile('dependencies/harfbuzz/src/hb-version.h', 'utf8');
        assert.equal(
            release.shaping,
            `HarfBuzz ${harfbuzz.match(/HB_VERSION_STRING "([^"]+)"/)[1]}`,
        );
        const unicode = await fs.readFile('dependencies/utf8proc/README.md', 'utf8');
        assert.equal(release.unicode, unicode.match(/Unicode \d+\.\d+\.\d+/)[0]);
        // Choosing the build's release changes no byte of the output.
        const maths = await file('release.litryn', storySource('', 'Area \\(x^2\\).'));
        const mathFont = path.resolve('dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf');
        const write = async (name, ...args) => {
            const output = path.join(directory, name);
            const result = compile(maths, '-o', output, '--math-font', mathFont, ...args);
            assert.equal(result.status, 0, result.stderr);
            return fs.readFile(output);
        };
        assert.deepEqual(
            await write('default.pdf'),
            await write('chosen.pdf', '--release', '2026.1'),
        );
        answer = compile(maths, '--check', '--json', '--release', '2026.1');
        assert.equal(JSON.parse(answer.stdout).identities.release.chosen, true);
        // A release this build does not carry is a usage refusal naming the one it does.
        answer = compile(maths, '--check', '--release', '2025.4');
        assert.equal(answer.status, 2);
        assert.match(
            answer.stderr,
            /unknown release 2025\.4: .* carries the data of release 2026\.1/,
        );
        assert.equal(compile(maths, '--check', '--release').status, 2);
        // Files given for the release's faces must be its bytes; unchosen, any family composes.
        const other = await fs.mkdtemp(path.join(directory, 'faces-'));
        for (const face of ['Regular', 'Bold', 'Italic', 'BoldItalic']) {
            await fs.copyFile(
                path.join(fontDir, face === 'Bold' ? 'Tinos-Regular.ttf' : `Tinos-${face}.ttf`),
                path.join(other, `Tinos-${face}.ttf`),
            );
        }
        const faces = (...args) => run('compile', body, '--check', '--font-dir', other, ...args);
        assert.equal(faces().status, 0, faces().stderr);
        answer = faces('--release', '2026.1');
        assert.equal(answer.status, 5);
        assert.match(
            answer.stderr,
            /Tinos-Bold\.ttf differs from release 2026\.1's: sha256 60a0e8ef/,
        );
        answer = compile(
            maths,
            '--check',
            '--release',
            '2026.1',
            '--math-font',
            path.join(fontDir, 'Tinos-Regular.ttf'),
        );
        assert.equal(answer.status, 5);
        assert.match(answer.stderr, /maths face .* differs from release 2026\.1's/);
        // A document's declared faces are its own, never the release's.
        const declared = await file(
            'release-declared.litryn',
            `\\font("Tinos", file: "${path.basename(other)}/Tinos-Bold.ttf")\n` +
                storySource(
                    '\\style(plain, font-family: "Tinos")\n\\document(style: plain)\n',
                    'Plain.',
                ),
        );
        answer = compile(declared, '--check', '--release', '2026.1');
        assert.equal(answer.status, 0, answer.stderr);
        // Its font catalogue (LANGUAGE "Font catalogue"): each family's version and each
        // face's bytes, as dependencies/fonts/catalogue.json pins them.
        const catalogue = await manifest('dependencies/fonts/catalogue.json');
        const pinned = (families) =>
            families.map((family) => ({
                family: family.family,
                version: family.version,
                faces: [
                    ...new Map(
                        family.faces.map((face) => [
                            face.file,
                            { file: `${family.directory}/${face.file}`, sha256: face.sha256 },
                        ]),
                    ).values(),
                ],
            }));
        assert.deepEqual(release.catalogue, pinned(catalogue.families));
        // And its fallback, the font bundle (LANGUAGE "Selection"), a collection's file once.
        const fallback = await manifest('dependencies/fonts/fallback.json');
        assert.deepEqual(release.fallback, pinned(fallback.families));
        const digests = (name) =>
            catalogue.families.find((family) => family.family === name).faces.map((f) => f.sha256);
        // A document naming catalogue families, text and maths, composes in them: their faces
        // follow its own in the resources, in catalogue order whatever order it names them in,
        // then the release's maths face.
        const named = await file(
            'catalogue.litryn',
            storySource(
                '\\style(basic, font-family: "Inter")\n\\document(style: basic)\n',
                'Sans \\format(font-family: "EB Garamond"){old style \\emph{italic}} \\(x^2\\) ' +
                    '\\format(math-font: "Latin Modern Math"){\\(y_1\\)}.',
            ),
        );
        answer = compile(named, '--check', '--json', '--math-font', mathFont);
        assert.equal(answer.status, 0, answer.stderr);
        assert.deepEqual(JSON.parse(answer.stdout).identities.resources.fonts.slice(4), [
            ...digests('EB Garamond'),
            ...digests('Inter'),
            ...digests('Latin Modern Math'),
            stix.sha256[release.math.file],
        ]);
        // Code is set in the release's code face, its faces read only for a document with code,
        // written or from Lua, which may write maths too: a style for code none uses reads
        // nothing.
        for (const [k, [setup, body, coded]] of [
            ['', 'Run \\verb{tool --help}.', true],
            ['', '\\verbatim{let x}', true],
            ['\\command(code, takes: inline){return doc.verb("x")}\n', 'A \\code{b}.', true],
            ['\\style(for: \\verb, font-size: 12pt)\n', 'Plain.', false],
            ['\\style(for: \\verb, font-family: "Tinos")\n', 'Plain.', false],
        ].entries()) {
            const coding = await file(`code-${k}.litryn`, storySource(setup, body));
            answer = compile(coding, '--check', '--json', '--evaluate');
            assert.equal(answer.status, 0, answer.stderr);
            assert.deepEqual(
                JSON.parse(answer.stdout).identities.resources.fonts.slice(4),
                [
                    ...(coded ? digests('JetBrains Mono') : []),
                    ...(setup.includes('doc.') ? [stix.sha256[release.math.file]] : []),
                ],
                body,
            );
        }
        // A family the document declares is its declaration's faces, the catalogue's name or not,
        // beside the default family's.
        const shadowed = await file(
            'catalogue-declared.litryn',
            `\\font("EB Garamond", file: "${path.basename(other)}/Tinos-Italic.ttf")\n` +
                storySource(
                    '\\style(basic, font-family: "EB Garamond")\n\\document(style: basic)\n',
                    'Declared.',
                ),
        );
        answer = compile(shadowed, '--check', '--json');
        assert.equal(answer.status, 0, answer.stderr);
        assert.deepEqual(JSON.parse(answer.stdout).identities.resources.fonts.slice(4), [
            tinos.sha256['Tinos-Italic.ttf'],
        ]);
        // A face's licence (OS/2 fsType, LANGUAGE "Fonts"): one restricting embedding refuses PDF
        // and SVG output at its \font, exit 7, writing nothing; one for preview and print, or a
        // restricted face nothing is drawn in, writes.
        const licensed = async (type) => {
            const bytes = await fs.readFile(path.join(fontDir, 'Tinos-Regular.ttf'));
            const tables = bytes.readUInt16BE(4);
            for (let i = 0; i < tables; ++i)
                if (bytes.toString('latin1', 12 + 16 * i, 16 + 16 * i) === 'OS/2')
                    bytes.writeUInt16BE(type, bytes.readUInt32BE(12 + 16 * i + 8) + 8);
            await fs.writeFile(path.join(directory, `licence-${type}.ttf`), bytes);
            return `licence-${type}.ttf`;
        };
        const licensedDocument = async (type, drawn = true) =>
            file(
                `licence-${type}-${drawn}.litryn`,
                `\\font("Tinos", file: "${await licensed(type)}")\n` +
                    `\\font("Other", file: "${await licensed(0)}")\n` +
                    storySource(
                        `\\style(plain, font-family: "${drawn ? 'Tinos' : 'Other'}")\n` +
                            '\\document(style: plain)\n',
                        'Licensed.',
                    ),
            );
        for (const format of ['pdf', 'svg'])
            await refuses(
                `licence-restricted-${format}`,
                await fs.readFile(await licensedDocument(2), 'utf8'),
                7,
                located(1, 1, "this font's licence does not let its outlines be embedded"),
                '--format',
                format,
            );
        for (const [type, drawn] of [
            [4, true],
            [8, true],
            [2, false],
        ]) {
            const input = await licensedDocument(type, drawn);
            answer = compile(input, '-o', path.join(directory, `licence-${type}.pdf`));
            assert.equal(answer.status, 0, `fsType ${type}: ${answer.stderr}`);
        }
        // A licence to embed is the person's, by the file's SHA-256, for one run: the restricted
        // face is admitted, and the PDF is the one an installable face of the same outlines gives
        // but for nothing; a digest naming no restricted face warns; a malformed one is a usage
        // error. Nothing enters the document.
        const restrictedInput = await licensedDocument(2);
        const restrictedSha = createHash('sha256')
            .update(await fs.readFile(path.join(directory, 'licence-2.ttf')))
            .digest('hex');
        answer = compile(
            restrictedInput,
            '-o',
            path.join(directory, 'licence-licensed.pdf'),
            '--embedding-licensed',
            restrictedSha.toUpperCase(),
        );
        assert.equal(answer.status, 0, answer.stderr);
        assert.doesNotMatch(answer.stderr, /warning/);
        const otherSha = createHash('sha256')
            .update(await fs.readFile(path.join(directory, 'licence-0.ttf')))
            .digest('hex');
        answer = compile(
            restrictedInput,
            '--format',
            'svg',
            '-o',
            path.join(directory, 'licence-licensed.svg'),
            '--embedding-licensed',
            restrictedSha,
            '--embedding-licensed',
            otherSha,
        );
        assert.equal(answer.status, 0, answer.stderr);
        assert.match(
            answer.stderr,
            new RegExp(
                `warning: --embedding-licensed ${otherSha} names no font file this document declares whose licence forbids embedding`,
            ),
        );
        answer = compile(restrictedInput, '--check', '--embedding-licensed', 'abc');
        assert.equal(answer.status, 2);
        assert.match(answer.stderr, /--embedding-licensed takes a font file's SHA-256/);
        answer = compile(
            restrictedInput,
            '-o',
            path.join(directory, 'licence-other.pdf'),
            '--embedding-licensed',
            otherSha,
        );
        assert.equal(answer.status, 7, "another file's licence admits nothing");
        // A collection's faces by index (LANGUAGE "Fonts"): the faces of a .ttc compose as the
        // same faces in their own files do, and an index naming no face it holds is refused at
        // the value (3361), as is one on a single face's file.
        const regular = await fs.readFile(path.join(fontDir, 'Tinos-Regular.ttf'));
        const bold = await fs.readFile(path.join(fontDir, 'Tinos-Bold.ttf'));
        await file('pair.ttc', fontCollection(regular, bold));
        assert.deepEqual(
            await fs.readFile('examples/resources/Tinos-Pair.ttc'),
            fontCollection(regular, bold),
            "the example's collection is Tinos Regular and Bold",
        );
        await file('pair-regular.ttf', regular);
        await file('pair-bold.ttf', bold);
        const pair = (regularFile, boldFile) =>
            `\\font("Pair", file: ${regularFile})\n\\font("Pair", file: ${boldFile}, font-weight: 700)\n` +
            storySource(
                '\\style(plain, font-family: "Pair")\n\\document(style: plain)\n',
                'Plain and \\strong{bold}.',
            );
        const written = async (name, source) => {
            const output = path.join(directory, name + '.pdf');
            answer = compile(await file(name + '.litryn', source), '-o', output);
            assert.equal(answer.status, 0, `${name}: ${answer.stderr}`);
            return fs.readFile(output);
        };
        assert.deepEqual(
            await written('collected', pair('"pair.ttc", index: 0', '"pair.ttc", index: 1')),
            await written('separate', pair('"pair-regular.ttf"', '"pair-bold.ttf"')),
        );
        for (const [name, index, column] of [
            ['past', '"pair.ttc", index: 2', 40],
            ['negative', '"pair.ttc", index: -1', 40],
            ['single', '"pair-regular.ttf", index: 1', 48],
        ])
            await refuses(
                `collection-${name}`,
                pair('"pair.ttc"', index),
                3,
                located(
                    2,
                    column,
                    "a font's index: is a whole number naming a face its file holds",
                ),
            );
        // The catalogue's files are the release's bytes: a missing or changed face refuses,
        // naming the family and file, and writes nothing.
        const elsewhere = await fs.mkdtemp(path.join(directory, 'catalogue-'));
        answer = compile(named, '--check', '--font-catalogue', elsewhere);
        assert.equal(answer.status, 5);
        assert.match(
            answer.stderr,
            /missing font: the catalogue family EB Garamond needs .*eb-garamond\/EBGaramond-Variable\.ttf, the release's bytes/,
        );
        await fs.mkdir(path.join(elsewhere, 'eb-garamond'));
        for (const face of ['EBGaramond-Variable.ttf', 'EBGaramond-Italic-Variable.ttf'])
            await fs.copyFile(
                path.join(fontDir, 'Tinos-Regular.ttf'),
                path.join(elsewhere, 'eb-garamond', face),
            );
        answer = compile(named, '--check', '--font-catalogue', elsewhere);
        assert.equal(answer.status, 5);
        assert.match(answer.stderr, /catalogue family EB Garamond needs .*EBGaramond-Variable/);
        // A family named in no font-family or math-font is never read.
        assert.equal(compile(body, '--check', '--font-catalogue', elsewhere).status, 0);
    }
    // Explanations come from composition: a declared transition names itself.
    const chapters = await file(
        'explain.litryn',
        '\\style(ch,break-before:page)\n' + '\\paginate(body){\nOne.\n\n\\block(ch){Two.}\n}\n',
    );
    answer = compile(chapters, '--check', '--explain');
    assert.equal(answer.status, 0, answer.stderr);
    assert.match(answer.stdout, /explain\.litryn:5:\d+: story body page 2: break-before next-page/);
    answer = compile(chapters, '--check', '--explain', '--json');
    assert.equal(JSON.parse(answer.stdout).explanations[0].reason, 'next-page');
    // A side break (LANGUAGE §7) goes to the next right page, after a blank page: three pages.
    const sided = await file(
        'sided.litryn',
        '\\document(binding: left)\n\\style(ch,break-before:right)\n' +
            '\\paginate(body){\nOne.\n\n\\block(ch){Two.}\n}\n',
    );
    answer = compile(sided, '--check', '--explain', '--verbose');
    assert.equal(answer.status, 0, answer.stderr);
    assert.match(
        answer.stdout,
        /sided\.litryn:6:\d+: story body page 3: break-before next-right-page/,
    );
    assert.match(answer.stderr, /pages=3 /);
    // Without a binding pages have no sides: located at the value.
    await refuses(
        'side-break',
        '\\style(ch,break-before:right)\n\\paginate(body){x}\n',
        3,
        located(1, 24, 'need a binding'),
    );
    // A document style's leading reaches every paragraph, one inside \\block(name) included:
    // each baseline step is that leading plus the default space after.
    const leading = await file(
        'leading.litryn',
        '\\style(basic, leading: 30pt)\n\\document(style: basic)\n\\style(x, font-size: 10pt)\n' +
            '\\paginate(s){One.\n\nTwo.\n\n\\block(x){Three.}\n\nFour.}\n',
    );
    const svg = path.join(directory, 'leading.svg');
    answer = compile(leading, '-o', svg);
    assert.equal(answer.status, 0, answer.stderr);
    const baselines = [
        ...new Set(
            [...(await fs.readFile(svg, 'utf8')).matchAll(/data-draw="([^"]*)"/g)].map(
                (m) => m[1].split(' ')[5],
            ),
        ),
    ].map(BigInt);
    assert.equal(baselines.length, 4);
    for (let i = 1; i < 4; i++)
        assert.equal((baselines[i] - baselines[i - 1]) * 72n, 36n * 4294967296n, `step ${i}`);
    // A book (LANGUAGE §7): its files read from the input's directory compose to the PDF of
    // the same text written in one file; a problem in an included file is located in its own
    // bytes, a missing one at its \include.
    {
        const example = path.resolve('examples/book');
        const main = await fs.readFile(path.join(example, 'book.litryn'), 'utf8');
        const book = path.join(directory, 'book');
        await fs.mkdir(path.join(book, 'chapters'), { recursive: true });
        let inlined = main;
        for (const name of ['one', 'two']) {
            const chapter = await fs.readFile(
                path.join(example, 'chapters', name + '.litryn'),
                'utf8',
            );
            await fs.writeFile(path.join(book, 'chapters', name + '.litryn'), chapter);
            inlined = inlined.replace(`\\include("chapters/${name}.litryn")`, chapter);
        }
        await fs.writeFile(path.join(book, 'book.litryn'), main);
        await fs.writeFile(path.join(book, 'inlined.litryn'), inlined);
        const composed = compile(path.join(book, 'book.litryn'), '-o', path.join(book, 'b.pdf'));
        assert.equal(composed.status, 0, composed.stderr);
        const alone = compile(path.join(book, 'inlined.litryn'), '-o', path.join(book, 'i.pdf'));
        assert.equal(alone.status, 0, alone.stderr);
        assert(
            (await fs.readFile(path.join(book, 'b.pdf'))).equals(
                await fs.readFile(path.join(book, 'i.pdf')),
            ),
            'a book and its text in one file give the same PDF',
        );
        await fs.writeFile(
            path.join(book, 'chapters', 'two.litryn'),
            '\\paginate(estuary){A}\n\\paginate(river){B}\n',
        );
        let refused = compile(
            path.join(book, 'book.litryn'),
            '-o',
            path.join(book, 'r.pdf'),
            '--json',
        );
        // The included file's paginate keeps its text and loses the id the book's has.
        assert.equal(refused.status, 3, refused.stderr);
        assert.match(
            refused.stderr,
            // The input's directory as the system writes it, then the include's path as given.
            /book[\\/]chapters\/two\.litryn:2:11: .*another element already has this id/,
        );
        const located = JSON.parse(refused.stdout).diagnostics.filter(({ file }) => file);
        assert.deepEqual(
            located.map(({ file, line, column }) => [file, line, column]),
            [['chapters/two.litryn', 2, 11]],
        );
        await fs.writeFile(path.join(book, 'chapters', 'two.litryn'), '\\document(size: a5)\n');
        refused = compile(path.join(book, 'book.litryn'), '-o', path.join(book, 'r.pdf'));
        assert.equal(refused.status, 3, refused.stderr);
        assert.match(
            refused.stderr,
            /chapters\/two\.litryn:1:1: \\document belongs to the main file/,
        );
        await fs.rm(path.join(book, 'chapters', 'two.litryn'));
        refused = compile(path.join(book, 'book.litryn'), '-o', path.join(book, 'r.pdf'));
        assert.equal(refused.status, 3, refused.stderr);
        assert.match(refused.stderr, /book\.litryn:\d+:1: no file is at this path/);
        assert.equal(await exists(path.join(book, 'r.pdf')), false);

        // Nested: chapter two included by chapter one composes to the book's PDF; a cycle
        // names its chain at the closing \include, in its own file.
        const one = await fs.readFile(path.join(example, 'chapters', 'one.litryn'), 'utf8');
        const two = await fs.readFile(path.join(example, 'chapters', 'two.litryn'), 'utf8');
        await fs.writeFile(path.join(book, 'chapters', 'two.litryn'), two);
        await fs.writeFile(
            path.join(book, 'chapters', 'one.litryn'),
            one + '\\include("chapters/two.litryn")\n',
        );
        await fs.writeFile(
            path.join(book, 'nested.litryn'),
            main.replace('\\include("chapters/two.litryn")\n', ''),
        );
        const nested = compile(path.join(book, 'nested.litryn'), '-o', path.join(book, 'n.pdf'));
        assert.equal(nested.status, 0, nested.stderr);
        assert(
            (await fs.readFile(path.join(book, 'n.pdf'))).equals(
                await fs.readFile(path.join(book, 'b.pdf')),
            ),
            'a nested include gives the PDF of the same files listed in the main file',
        );
        await fs.writeFile(
            path.join(book, 'chapters', 'two.litryn'),
            two + '\\include("chapters/one.litryn")\n',
        );
        refused = compile(path.join(book, 'nested.litryn'), '-o', path.join(book, 'r.pdf'));
        assert.equal(refused.status, 3, refused.stderr); // A language refusal, in its own file.
        assert.match(
            refused.stderr,
            /chapters\/two\.litryn:\d+:1: this file is already in this chain of includes.*\(the main file > chapters\/one\.litryn > chapters\/two\.litryn > chapters\/one\.litryn\)/,
        );
        // One grant covers the book: Lua in a nested file needs --evaluate, named in its file.
        await fs.writeFile(
            path.join(book, 'chapters', 'two.litryn'),
            two + '\\command(stamp){ return doc.text("S") }\n',
        );
        refused = compile(path.join(book, 'nested.litryn'), '-o', path.join(book, 'r.pdf'));
        assert.equal(refused.status, 2, refused.stderr);
        assert.match(refused.stderr, /chapters\/two\.litryn:\d+:1: document contains Lua/);
        // Granted, a chapter's \lua helpers and the Lua command using them, called in the main
        // file and the chapter, give the PDF of the same text in one file; a chapter's failing
        // command is located in its own file.
        const helpers =
            "\\lua{function loud(s) return s .. '!' end}\n" +
            "\\command(shout){ return doc.text(loud('hi')) }\n" +
            '\\paginate(river){River \\shout.}\n';
        await fs.writeFile(path.join(book, 'chapters', 'lua.litryn'), helpers);
        const opening = '\\paginate(opening){Opening \\shout.}\n';
        await fs.writeFile(
            path.join(book, 'lua-book.litryn'),
            opening + '\\include("chapters/lua.litryn")\n',
        );
        await fs.writeFile(path.join(book, 'lua-inline.litryn'), opening + helpers);
        for (const name of ['lua-book', 'lua-inline']) {
            const made = compile(
                path.join(book, `${name}.litryn`),
                '-o',
                path.join(book, `${name}.pdf`),
                '--evaluate',
            );
            assert.equal(made.status, 0, made.stderr);
        }
        assert(
            (await fs.readFile(path.join(book, 'lua-book.pdf'))).equals(
                await fs.readFile(path.join(book, 'lua-inline.pdf')),
            ),
            "a chapter's Lua evaluates as the same text in one file",
        );
        await fs.writeFile(
            path.join(book, 'chapters', 'lua.litryn'),
            "\\command(shout){ return doc.text('x') }\n" +
                '\\command(bad){ return nope() }\n\\paginate(river){River \\bad.}\n',
        );
        refused = compile(
            path.join(book, 'lua-book.litryn'),
            '-o',
            path.join(book, 'r.pdf'),
            '--evaluate',
        );
        assert.equal(refused.status, 3, refused.stderr);
        assert.match(
            refused.stderr,
            /chapters\/lua\.litryn:3:24: this command's Lua stopped .* global 'nope'/,
        );
        // A call's message is said whole, here naming a 999-byte global.
        await fs.writeFile(
            path.join(book, 'chapters', 'lua.litryn'),
            `\\command(bad){ return ${'w'.repeat(999)}() }\n` + '\\paginate(river){River \\bad.}\n',
        );
        refused = compile(
            path.join(book, 'lua-book.litryn'),
            '-o',
            path.join(book, 'r.pdf'),
            '--evaluate',
        );
        assert.equal(refused.status, 3, refused.stderr);
        assert(refused.stderr.includes(`global '${'w'.repeat(999)}'`));
    }

    console.log('PASS litryn compile exit classes');
} finally {
    await fs.rm(directory, { recursive: true, force: true });
}
