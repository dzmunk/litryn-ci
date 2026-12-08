// `litryn compile` exit classes: each refusal is located, writes nothing and leaves
// the input bytes alone, and output never claims success on a blocking state.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import zlib from 'node:zlib';
import { storySource } from './story_fixture.mjs';
const litryn = path.resolve(process.argv[2]);
const fontDir = path.resolve('tests/fonts/tinos');
const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-compile-refusals-'));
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
    let result = compile(bare, '-o', pdf, '--json');
    assert.equal(result.status, 0, result.stderr);
    const report = JSON.parse(result.stdout);
    assert.equal(report.exit, 0);
    assert.equal(report.format, 'pdf');
    assert.equal(report.pages, 1);
    assert.equal(report.blocked, 0);
    assert.equal(report.profile.family, 'Tinos');
    assert.equal(report.profile.evaluate, false);
    assert.equal(report.profile.pageWidthPt, 432, 'effective flow page is reported');
    assert.match(result.stderr, /family=Tinos .*pages=1/);
    assert((await fs.readFile(pdf)).subarray(0, 5).equals(Buffer.from('%PDF-')));
    assert.equal(await fs.readFile(bare, 'utf8'), bareBytes);
    assert(((await fs.stat(pdf)).mode & 0o444) === 0o444 || process.umask() & 0o044);

    // A tab stop's leader is painted (LANGUAGE_12 §4): the same line with a dotted leader draws
    // more glyphs into the PDF, every added one the same outline, and its text is unchanged.
    const painted = async (name, stop) => {
        const input = await file(
            name + '.litryn',
            storySource(`\\style(row,tab-stops:[${stop}])\n`, '\\block(row){Boat hire\\tab 12.00}'),
        );
        const output = path.join(directory, name + '.pdf');
        const compiled = compile(input, '-o', output);
        assert.equal(compiled.status, 0, compiled.stderr);
        const text = (await fs.readFile(output)).toString('latin1');
        const draws = {};
        for (const [, form] of text.matchAll(/ cm \/(g[0-9]+) Do Q/g))
            draws[form] = (draws[form] ?? 0) + 1;
        return draws;
    };
    const plain = await painted('no-leader', '(at:end,align:end)');
    const dotted = await painted('leader', '(at:end,align:end,leader:".")');
    const total = (draws) => Object.values(draws).reduce((a, b) => a + b, 0);
    const added = total(dotted) - total(plain);
    assert(added > 20, `a leader draws its dots: ${added}`);
    assert(
        Object.values(dotted).some((n) => n >= added),
        'every added glyph is one outline, the full stop',
    );

    // A drop cap is painted (LANGUAGE_12 §4): three lines deep, its letter's outline is drawn at
    // more than three times the text's scale, below the first line's baseline.
    const scales = async (name, style) => {
        const input = await file(
            name + '.litryn',
            storySource(`\\style(open${style})\n`, '\\block(open){Once the mist lifts.}'),
        );
        const output = path.join(directory, name + '.pdf');
        const compiled = compile(input, '-o', output);
        assert.equal(compiled.status, 0, compiled.stderr);
        const text = (await fs.readFile(output)).toString('latin1');
        return [
            ...text.matchAll(
                /q ([0-9.]+) 0\.0+ 0\.0+ -[0-9.]+ ([0-9.]+) ([0-9.]+) cm \/g[0-9]+ Do Q/g,
            ),
        ].map(([, scale, x, y]) => ({ scale: Number(scale), x: Number(x), y: Number(y) }));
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
        located(
            1,
            1,
            'this command has no receiver at the document root and did not run.*' + owner,
        ),
    );
    // `main` is an ordinary identifier: naming it declares nothing.
    await refuses(
        'no-main',
        '\\story(s,through:[main]){A}\n',
        4,
        located(1, 19, 'undeclared publication object'),
    );

    // --check composes and preflights without writing, with or without -o.
    const unwritten = path.join(directory, 'unwritten.pdf');
    assert.equal(compile(bare, '--check').status, 0);
    assert.equal(compile(bare, '--check', '-o', unwritten).status, 0);
    assert.equal(await exists(unwritten), false);

    // 2: usage and invalid configuration.
    assert.equal(compile(bare).status, 2, '-o is required without --check');
    assert.equal(run('compile', bare, '--check').status, 2, '--font-dir has no ambient default');
    assert.equal(compile(bare, '-o', path.join(directory, 'name.unknown')).status, 2);
    assert.equal(compile(bare, '-o', unwritten, '--format', 'html').status, 2);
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
        located(2, 11, 'incomplete syntax'),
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
        located(2, 1, 'Lua setup refused'),
        '--evaluate',
    );

    // 4: publication geometry and graph.
    await refuses('geometry', '\\page(p,width:-3in,height:3in)\n', 4, located(1, 15, 'geometry'));
    // Where a source line breaks never matters (LANGUAGE_12 §12, "Paragraphs"): a figure's parts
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
    // \\let names strings, records and lists too (LANGUAGE_12 §3): a string or a number written as
    // a command is shown as text, and `name.field` reads a record's field.
    {
        const input = await file(
            'shared-text.litryn',
            '\\let(edition: "Third edition", year: 2026, card: (width: 30mm, height: 20mm))\n' +
                '\\paginate(p){The \\edition{} of \\year, \\year{} copies.}\n' +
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
        '\\let(gap: 2mm)\n\\paginate(p){A \\gap{} here.}\n',
        3,
        located(2, 16, 'wrong type'),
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
        located(2, 6, 'may not share a name'),
    );
    // Warnings never block (LANGUAGE_12 §12): each is located on stderr, and output is written.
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
                '  \\rectangle(x: 1in, y: 3in, width: 1in, height: 0.5in)',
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
    // The page box (LANGUAGE_12 §7): a frame in the slug is page content; past it, it warns.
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
    // `area:` on a group (LANGUAGE_12 §5): a top-level group alone, its own box beside it refused,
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
    await refuses(
        'area-image',
        '\\document(size: a5)\n\\page(p){\\image("x.png", area: page)}\n',
        3,
        located(2, 26, 'this declaration has no field with this name'),
    );
    await refuses(
        'bleed-inside',
        '\\document(size: a5, bleed: (inside: 3mm))\n\\page(p){}\n',
        3,
        located(1, 29, 'bleed, slug'),
    );
    await refuses(
        'paper-unknown',
        '\\document(size: a5, paper: cream)\n\\page(p){}\n',
        4,
        located(1, 28, 'not a shared value'),
    );
    // An angle is its own kind (LANGUAGE_12 §12): only an angle's field takes `deg`, and a plain
    // number is no angle.
    await refuses('angle-columns', '\\document(columns: 2deg)\n', 4, located(1, 20, 'geometry'));
    await refuses(
        'number-rotation',
        '\\page(p, width: 3in, height: 3in){\\group(rotation: 30){}}\n',
        4,
        located(1, 52, 'geometry'),
    );

    // 5: missing dependencies.
    result = run('compile', bare, '-o', unwritten, '--font-dir', path.join(directory, 'none'));
    assert.equal(result.status, 5);
    assert.match(result.stderr, /missing font.*Tinos-Regular\.ttf/);
    assert.equal(await exists(unwritten), false);
    await refuses(
        'family',
        storySource(
            '\\style(basic, font-family:"Unavailable Family")\n\\document(style: basic)\n',
            'Text.',
        ),
        5,
        /:4:1: missing font/,
    );
    // An image's file is read from the project: missing, it refuses at the image.
    const figure = await fs.readFile('examples/field-notes.litryn', 'utf8');
    await refuses(
        'resource',
        figure,
        5,
        /:\d+:\d+: missing file: cannot read resources\/river\.png/,
        '--evaluate',
    );
    await fs.mkdir(path.join(directory, 'resources'), { recursive: true });
    await fs.copyFile('examples/resources/river.png', path.join(directory, 'resources/river.png'));
    assert.equal(compile(await file('figure.litryn', figure), '--check', '--evaluate').status, 0);
    // Other bytes there than the image pins refuse at the image.
    await fs.copyFile('examples/resources/fade.png', path.join(directory, 'resources/river.png'));
    await refuses(
        'pinned',
        figure,
        5,
        /:\d+:\d+: file resources\/river\.png: these bytes differ/,
        '--evaluate',
    );
    // A JPEG whose data is cut short is refused at the image naming it, with the reason; whole,
    // it compiles.
    const jpeg = await fs.readFile('examples/resources/harbour.jpg');
    const placed = '\\page(p,width:4in,height:4in){\\image("resources/cut.jpg",x:1in,y:1in)}\n';
    await fs.writeFile(
        path.join(directory, 'resources/cut.jpg'),
        jpeg.subarray(0, jpeg.length - 100),
    );
    await refuses(
        'truncated',
        placed,
        5,
        located(
            1,
            38,
            "image file refused: resources/cut\\.jpg: this image's file ends before its picture does",
        ),
    );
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
            5,
            located(1, 38, `image file refused: resources/${name}\\.png: ${message}`),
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
            "this TIFF's compression is not read",
        ],
        ['palette', await fs.readFile('tests/tiff/refused-palette.tif'), "this TIFF's form is not"],
        ['float', await fs.readFile('tests/tiff/refused-float.tif'), "this TIFF's form is not"],
        ['cut', lzw.subarray(0, 300), "this image's file ends before its picture does"],
        ['scrambled', scrambled, "this image's data is damaged"],
    ];
    for (const [name, bytes, message] of tiffs) {
        await fs.writeFile(path.join(directory, `resources/${name}.tif`), bytes);
        await refuses(
            `tiff ${name}`,
            `\\page(p,width:4in,height:4in){\\image("resources/${name}.tif",x:1in,y:1in)}\n`,
            5,
            located(1, 38, `image file refused: resources/${name}\\.tif: ${message}`),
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
    // shadow (blur 0) of one is refused at the option (3131), its alpha no outline to copy.
    await fs.copyFile('examples/resources/star.tif', path.join(directory, 'resources/star.tif'));
    const shaded = (blur) =>
        `\\page(p,width:4in,height:4in){\\group(x:1in,y:1in,shadow:(offset:(x:2mm,y:2mm),blur:${blur}),glow:(blur:1mm)){\\image("resources/star.tif",x:0in,y:0in)}}\n`;
    const softly = compile(await file('star-shadow.litryn', shaded('1.5mm')), '--check');
    assert.equal(softly.status, 0, softly.stderr);
    await refuses(
        'star hard shadow',
        `\\page(p,width:4in,height:4in){\\group(x:1in,y:1in,shadow:(offset:(x:2mm,y:2mm),blur:0mm)){\\image("resources/star.tif",x:0in,y:0in)}}\n`,
        3,
        /a shadow, a glow or a feather is drawn from .*a PNG or TIFF that can be transparent/,
    );
    // A PNG's colours and orientation in the PDF (LIVE_PUBLISHING, Immutable image paint): a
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
        const text = (name) => pdfs[name].toString('latin1');
        assert.match(text('iccp'), /\/ColorSpace \[\/ICCBased \d+ 0 R ?\]/);
        assert.match(
            text('iccp'),
            /<< \/N 3 \/Filter \/FlateDecode \/Length \d+ 0 R ?>>\nstream\n/,
        );
        assert(
            pdfs.iccp.includes(
                Buffer.concat([Buffer.from('stream\n'), stream, Buffer.from('\nendstream')]),
            ),
        );
        assert.match(
            text('linear'),
            /\/ColorSpace \[\/CalRGB << \/WhitePoint \[0\.9504\d* 1(\.0+)? 1\.0890\d*\s*\] \/Gamma \[1(\.0+)? 1(\.0+)? 1(\.0+)?\s*\] \/Matrix \[0\.4123/,
        );
        assert.match(
            text('grey-linear'),
            /\/ColorSpace \[\/CalGray << \/WhitePoint \[[^\]]*\] \/Gamma 1(\.0+)?\s*>>\]/,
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
        assert(!/ -0\.0+ /.test(placed[0]));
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
        // Effective resolution as placed (LANGUAGE_12 §12, a warning): 300 by 200 pixels at 2in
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
            await fs.writeFile(
                path.join(directory, 'resources/small.png'),
                Buffer.concat([
                    Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
                    pngChunk('IHDR', small),
                    pngChunk('IDAT', zlib.deflateSync(Buffer.concat(Array(200).fill(plain)))),
                    pngChunk('IEND', Buffer.alloc(0)),
                ]),
            );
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
    // A PDF cut short does not read: refused at its file's name, with the reason. Whole, a page
    // past its last is refused at the image by the graph, with its problem's message.
    const leaflet = await fs.readFile('examples/resources/leaflet.pdf');
    const page = (n) =>
        `\\page(p,width:4in,height:4in){\\image("resources/cut.pdf",x:1in,y:1in,pdf-page:${n})}\n`;
    await fs.writeFile(path.join(directory, 'resources/cut.pdf'), leaflet.subarray(0, 1000));
    await refuses(
        'truncated PDF',
        page(1),
        5,
        located(
            1,
            38,
            "image file refused: resources/cut\\.pdf: the PDF's structure does not read \\(no repair is attempted\\)",
        ),
    );
    await fs.writeFile(path.join(directory, 'resources/cut.pdf'), leaflet);
    assert.equal(compile(await file('pages.litryn', page(2)), '--check').status, 0);
    await refuses(
        'PDF page',
        page(3),
        3,
        located(1, 31, 'this PDF has fewer pages than pdf-page asks for'),
    );
    // An SVG that does not read is refused at its file's name, with the reason; one with text is
    // refused at the image by the graph, with its problem's message; a plain one compiles.
    const drawing = (body) =>
        `<svg xmlns="http://www.w3.org/2000/svg" width="1in" height="1in">${body}</svg>`;
    const placedSvg = '\\page(p,width:4in,height:4in){\\image("resources/mark.svg",x:1in,y:1in)}\n';
    await fs.writeFile(path.join(directory, 'resources/mark.svg'), drawing('<g>'));
    await refuses(
        'broken SVG',
        placedSvg,
        5,
        located(1, 38, 'image file refused: resources/mark\\.svg: the SVG does not read'),
    );
    await fs.writeFile(path.join(directory, 'resources/mark.svg'), drawing('<text>Hi</text>'));
    await refuses(
        'SVG text',
        placedSvg,
        3,
        located(1, 31, 'this SVG has text, which a placed SVG does not set'),
    );
    await fs.writeFile(
        path.join(directory, 'resources/mark.svg'),
        drawing('<circle cx="48" cy="48" r="40"/>'),
    );
    assert.equal(compile(await file('drawing.litryn', placedSvg), '--check').status, 0);
    await fs.rm(path.join(directory, 'resources'), { recursive: true });

    // 6: bounded work; the source grows no further than the shared limit.
    await refuses(
        'search',
        (await fs.readFile('tests/fixtures/flow/automatic-paragraph.litryn', 'utf8')).replace(
            'objective:fit-first',
            'objective:score-only',
        ),
        6,
        /search exhausted/,
    );
    // No source ceiling (ROADMAP D11): past the former 1 MiB, root text gets its located diagnostic.
    const large = await file('large.litryn', Buffer.alloc(1048577, 0x61));
    result = compile(large, '--check');
    assert.equal(result.status, 3);
    assert.doesNotMatch(result.stderr, /byte limit/);

    // No page ceiling (ROADMAP D11): a flow past the former 1,024 pages compiles whole.
    {
        const long = await file(
            'long-flow.litryn',
            '\\paginate(s,height:1.25in,margin:(top:0.1in,bottom:0.1in)){' +
                `${'A paragraph of ordinary length.\n\n'.repeat(5400)}}\n`,
        );
        const result = compile(long, '--check');
        assert.equal(result.status, 0, result.stderr);
        assert(Number(/pages=(\d+)/.exec(result.stderr)[1]) > 1024, result.stderr);
    }

    // 7: blocking preflight refuses every format and --check.
    const overset =
        '\\page(p,width:3in,height:3in){\\frame(f,x:0.5in,y:0.5in,width:2in,height:0.5in)}\n' +
        '\\story(s,through:[f]){' +
        'word '.repeat(400) +
        '}\n';
    await refuses('overset', overset, 7, located(2, 7, 'story s blocks output: overset'));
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
        located(1, 21, 'this declaration has no field with this name'),
    );
    await refuses(
        'unknown-document-field',
        '\\document(nonsense:t)\n',
        3,
        located(1, 11, 'this declaration has no field with this name'),
    );
    // Gradient text (LANGUAGE_12 §5): a line or a text-stroke without its own paint would take the
    // text's one colour, which a gradient is not; located at the line, else at the colour.
    const dusk = '\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)]))\n';
    const framed = '\\page(p,width:4in,height:3in){\\frame(f,x:1in,y:1in,width:2in,height:1in)}\n';
    for (const [name, style, column] of [
        ['gradient-underline', '\\style(g,color:dusk,underline:true)', 31],
        ['gradient-text-stroke', '\\style(g,color:dusk,text-stroke:(width:1pt))', 33],
        ['gradient-strike', '\\style(g,strike:true,color:dusk)', 17],
    ])
        await refuses(
            name,
            dusk + style + '\n\\story(s,through:[f]){\\format(g){Glow}}\n' + framed,
            3,
            located(2, column, 'a line or a text-stroke has one colour'),
        );
    await refuses(
        'gradient-inherited-underline',
        dusk +
            '\\style(g,color:dusk)\n\\story(s,through:[f]){\\format(underline:true){\\format(g){Glow}}}\n' +
            framed,
        3,
        located(2, 16, 'a line or a text-stroke has one colour'),
    );
    // With their own paint they are drawn.
    {
        const input = await file(
            'gradient-lines.litryn',
            dusk +
                '\\style(g,color:dusk,underline:(paint:black),text-stroke:(paint:black,width:1pt))\n' +
                '\\story(s,through:[f]){\\format(g){Glow}}\n' +
                framed,
        );
        const result = compile(input, '-o', path.join(directory, 'gradient-lines.pdf'));
        assert.equal(result.status, 0, result.stderr);
    }
    await refuses(
        'duplicate-paginate',
        '\\paginate(text){A}\n\\story(text,through:[]){B}\n',
        4,
        located(2, 7, 'duplicate publication identifier'),
    );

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
    answer = compile(body, '--check', '--expect-language', '99');
    assert.equal(answer.status, 3);
    assert.match(answer.stderr, /version 99 is not supported .* unchanged .* nothing was migrated/);
    assert.equal(await fs.readFile(body, 'utf8'), bodyBytes);
    assert.equal(compile(body, '--check', '--expect-language', '1').status, 0);
    {
        // The release (LANGUAGE_12 §7): a tool setting naming the bundled data, never source.
        // Its pins equal the manifests of the files and providers this build carries.
        const release = identities.release;
        assert.equal(release.name, '2026.1');
        assert.equal(release.chosen, false);
        const manifest = async (at) => JSON.parse(await fs.readFile(at, 'utf8'));
        const tinos = await manifest('tests/fonts/tinos/manifest.json');
        assert.deepEqual(
            release.family,
            ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) => ({
                file: `Tinos-${face}.ttf`,
                sha256: tinos.sha256[`Tinos-${face}.ttf`],
            })),
        );
        const stix = await manifest('tests/fonts/stix-two-math/manifest.json');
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
        const mathFont = path.resolve('tests/fonts/stix-two-math/STIXTwoMath-Regular.otf');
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
    // A side break (LANGUAGE_12 §7) goes to the next right page, after a blank page: three pages.
    const sided = await file(
        'sided.litryn',
        '\\document(binding: left)\n\\style(ch,break-before:right)\n' +
            '\\paginate(body){\nOne.\n\n\\block(ch){Two.}\n}\n',
    );
    answer = compile(sided, '--check', '--explain');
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
    // A book (LANGUAGE_12 §7): its files read from the input's directory compose to the PDF of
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
        assert.equal(refused.status, 4, refused.stderr);
        assert.match(refused.stderr, /book\/chapters\/two\.litryn:2:10: duplicate/);
        assert.equal(JSON.parse(refused.stdout).diagnostics[0].file, 'chapters/two.litryn');
        await fs.writeFile(path.join(book, 'chapters', 'two.litryn'), '\\document(size: a5)\n');
        refused = compile(path.join(book, 'book.litryn'), '-o', path.join(book, 'r.pdf'));
        assert.equal(refused.status, 3, refused.stderr);
        assert.match(
            refused.stderr,
            /chapters\/two\.litryn:1:1: \\document belongs to the main file/,
        );
        await fs.rm(path.join(book, 'chapters', 'two.litryn'));
        refused = compile(path.join(book, 'book.litryn'), '-o', path.join(book, 'r.pdf'));
        assert.equal(refused.status, 5, refused.stderr);
        assert.match(refused.stderr, /book\.litryn:\d+:1: missing included file: .*two\.litryn/);
        assert.equal(await exists(path.join(book, 'r.pdf')), false);

        // Nested (I2): chapter two included by chapter one composes to the book's PDF; a cycle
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
        assert.match(refused.stderr, /chapters\/lua\.litryn:3:24: command evaluation refused/);
    }

    console.log('PASS litryn compile exit classes');
} finally {
    await fs.rm(directory, { recursive: true, force: true });
}
