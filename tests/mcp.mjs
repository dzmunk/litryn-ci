// Exercise the real stdio client boundary. Replies must be one line of JSON, even for broken
// input, and no diagnostic or ordinary stdout may get mixed in.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { once } from 'node:events';
import { temporaryDirectory } from './temporary_directory.mjs';

const bin = path.resolve(process.argv[2]);
const dir = temporaryDirectory('litryn-mcp-');
const card = await fs.readFile('docs/AI_CARD.md', 'utf8');
const pathOf = (name) => path.join(dir, name);
const file = pathOf('work.litryn');
// As macOS gives it: the paths told of what stands there have no second slash.
const environment = { ...process.env, TMPDIR: os.tmpdir() + '/' };

const viewerHelp = spawnSync('pdftoppm', ['-h'], { encoding: 'utf8' });
const viewer = /\s-png\s/.test(viewerHelp.stderr + viewerHelp.stdout);
const unseen = 'The AI was shown no pages';

// A message ends at a newline and nowhere else: a document's U+2028 stands in it as it is, where
// Node's readline would end a line.
async function* messages(stream) {
    let held = '';
    for await (const part of stream.setEncoding('utf8')) {
        const whole = (held + part).split('\n');
        held = whole.pop();
        yield* whole;
    }
}

async function serve(
    body,
    run,
    args = [],
    capabilities = {},
    protocolVersion = '2025-06-18',
    env = environment,
) {
    await fs.writeFile(file, body);
    const child = spawn(bin, ['mcp', file, ...args], { cwd: dir, env });
    const exit = once(child, 'exit');
    const lines = messages(child.stdout);
    let errors = '';
    child.stderr.setEncoding('utf8').on('data', (s) => {
        errors += s;
    });
    const send = (request) =>
        child.stdin.write(JSON.stringify({ jsonrpc: '2.0', ...request }) + '\n');
    const next = async () => {
        const { value, done } = await lines.next();
        assert(!done, errors || 'server stopped');
        const result = JSON.parse(value);
        assert.equal(result.jsonrpc, '2.0');
        return result;
    };
    let serial = 0;
    async function request(method, params, id = ++serial) {
        send({ method, params, id });
        const answer = await next();
        assert.equal(answer.id, id);
        return answer;
    }
    const call = (name, inputs = {}) => request('tools/call', { name, arguments: inputs });
    const tool = async (name, inputs = {}, bad = false) => {
        const answer = await call(name, inputs);
        assert(!answer.error, JSON.stringify(answer.error));
        const text = answer.result.content[0].text;
        assert.equal(answer.result.isError, bad, text);
        if (!bad && name === 'page') {
            const [item] = answer.result.content;
            assert.equal(answer.result.content.length, 1);
            assert.equal(item.type, 'image');
            assert.equal(item.mimeType, 'image/png');
            const png = Buffer.from(item.data, 'base64');
            assert.equal(png.toString('base64'), item.data);
            assert.equal(png.subarray(0, 8).toString('hex'), '89504e470d0a1a0a');
            assert.equal(Math.max(png.readUInt32BE(16), png.readUInt32BE(20)), 1230);
            return png;
        }
        return bad || name === 'lookup' ? text : JSON.parse(text);
    };
    try {
        child.stdin.write('{\n');
        assert.equal((await next()).error.code, -32700);
        assert.equal((await request('tools/list', {})).error.code, -32002);
        const hello = await request(
            'initialize',
            {
                protocolVersion,
                capabilities,
                clientInfo: { name: 'tester', version: '1' },
            },
            'start',
        );
        assert.equal(hello.result.protocolVersion, protocolVersion);
        const { instructions } = hello.result;
        assert(
            [...instructions].length < 4000,
            'Initialization rules must fit a short client window',
        );
        assert(instructions.startsWith('Use only these tools'));
        assert.match(instructions, /Before writing .*call lookup with no arguments/);
        assert(!instructions.includes(card));
        assert.match(instructions, /Give every new document a title/);
        assert.match(instructions, /call outline.*tell the writer.*leave it untitled/);
        assert.match(instructions, /Use page/);
        send({ method: 'notifications/initialized' });
        assert.deepEqual((await request('ping', {})).result, {});
        const offered = (await request('tools/list', {})).result.tools;
        assert.deepEqual(
            offered.map((x) => x.name),
            ['lookup', 'outline', 'read', 'check', 'page', 'suggest'],
        );
        for (const t of offered) assert.equal(t.inputSchema.additionalProperties, false);
        assert.deepEqual(offered[0].inputSchema.required, []);
        const image = offered.find((t) => t.name === 'page');
        assert.deepEqual(image.inputSchema.required, ['page']);
        assert.deepEqual(image.inputSchema.properties, { page: { type: 'integer', minimum: 1 } });
        assert(image.annotations.readOnlyHint && !image.annotations.destructiveHint);
        assert.equal((await request('no-such-method', {})).error.code, -32601);
        assert.equal((await call('shell')).error.code, -32602);
        assert.equal((await call('read', { path: 'other.litryn' })).error.code, -32602);
        const raw = async (json) => {
            child.stdin.write(json + '\n');
            return next();
        };
        await run({ tool, call, send, request, offered, raw, next });
    } finally {
        child.stdin.end();
        const [code] = await exit;
        assert.equal(code, 0, errors);
        assert.equal(errors, '');
    }
}
// Compare every located diagnostic with the ordinary compiler. MCP adds the call at
// that place and omits the compile-only advice for writing a document with problems.
function sameProblems(report, direct) {
    const expected = JSON.parse(direct.stdout).diagnostics.filter(
        (d) => d.line || !d.message.endsWith('without --allow-problems'),
    );
    assert.doesNotMatch(JSON.stringify(report.problems), /--allow-problems/);
    const plain = report.problems.map((d, i) => {
        if (d.message === expected[i]?.message) return d;
        return { ...d, message: d.message.replace(/ \[\\[\w.-]+(?:, option [\w.-]+)?\]$/, '') };
    });
    assert.deepEqual(plain, expected);
}

async function show(tool, number) {
    if (viewer) return tool('page', { page: number });
    const result = await tool('page', { page: number }, true);
    assert(result.includes('pdftoppm') && result.includes(unseen), result);
}

const part = '\\heading(west){Café}\r\nWalk to the lake.\r\n';
await serve(await fs.readFile('examples/review.litryn', 'utf8'), async ({ tool }) => {
    const { sections, hasTitle } = await tool('outline');
    assert.equal(hasTitle, true);
    assert(!sections.some((s) => s.command === 'title'));
    assert.deepEqual(
        sections.filter((s) => s.level).map((s) => s.name),
        ['Opening hours', 'Borrow a tool'],
    );
    const { start, end } = sections.find((s) => s.name === 'Opening hours');
    const passage = await tool('read', { start, end });
    assert.match(passage.text, /^\\heading\{Opening hours\}\s+Open Monday/);
    assert(!passage.text.includes('Borrow a tool'));
});
const source =
    '\\style(ink, color: black)\r\n\\paginate{\r\n' + part + '\\heading{East}\r\nNext.\r\n}\r\n';
await serve(source, async ({ tool, request }) => {
    const guide = await tool('lookup');
    assert(guide.startsWith(card));
    assert.equal(guide, spawnSync(bin, ['lookup'], { encoding: 'utf8' }).stdout);
    const omitted = await request('tools/call', { name: 'lookup' });
    assert.equal(omitted.result.content[0].text, guide);
    assert.match(await tool('lookup', { option: 'alt' }, true), /command name/);
    assert.match(await tool('lookup', { name: '' }, true), /command name/);
    const help = await tool('lookup', { name: 'image', option: 'alt' });
    assert.equal(help, spawnSync(bin, ['lookup', 'image', 'alt'], { encoding: 'utf8' }).stdout);
    assert.match(await tool('lookup', { name: 'bad' }, true), /Unknown/);
    const { sections, revision, bytes } = await tool('outline');
    assert.equal(bytes, Buffer.byteLength(source));
    assert.deepEqual(
        sections.map((s) => s.command),
        ['style', 'paginate', 'heading', 'heading'],
    );
    const { start, end, name, level } = sections[2];
    assert.equal(level, 1);
    assert.equal(name, 'Café');
    assert.deepEqual(await tool('read', { start, end, revision }), {
        start,
        end,
        revision,
        text: part,
    });
    assert.equal((await tool('read')).text, source);
    assert.match(await tool('read', { start: 7, end: 1 }, true), /range/);
    assert.match(
        await tool('read', { start: Buffer.from(source).indexOf('é') + 1 }, true),
        /character/,
    );
    await fs.writeFile(file, '\ufeff' + source);
    assert.match(await tool('read', { revision }, true), /revision/);
    assert.equal((await tool('read')).text, '\ufeff' + source);
});
await serve('', async ({ tool }) => {
    assert.equal((await tool('read')).text, '');
    const empty = await tool('outline');
    assert.deepEqual(empty.sections, []);
    assert.equal(empty.hasTitle, false);
    assert(!empty.note);

    // Check the saved source at each revision. Selectors, references and lookalike names
    // must not stand in for the title. No layout or Lua is needed.
    for (const [body, present] of [
        ['\\document(title: "Café")\n\\paginate{Hours}', true],
        ['\\document(title: [=[Morning hours]=])\n\\paginate{Hours}', true],
        ['\\document(title: [[]])\n\\paginate{Hours}', false],
        ['\\document(title: "")\n\\paginate{Hours}', false],
        ['\\document(title: "   ")\n\\paginate{Hours}', false],
        ['\\paginate{\\title(align: left){\\strong{Today}}}', true],
        ['\\paginate{\\title[[Morning hours]]}', true],
        ['\\paginate{\\title{   }}', false],
        ['\\page{\\frame(width: 50mm){\\title{A card}}}', true],
        ['\\style(for: \\title, align: left)\n\\paginate{\\ref(\\title)}', false],
        ['\\style(title, font-size: 15pt)\n\\paginate{\\block(title){Hours}}', false],
        ['-- \\title{Comment}\n\\paginate{\\heading{Hours}}', false],
        ['\\paginate{\\verb{\\title{Example}}}', false],
        [
            '\\artwork(badge){\\frame(width: 30mm, height: 20mm){\\title{Stamp}}}\n\\page{\\badge}',
            false,
        ],
        ['\\document(title: "A draft")\n\\paginate{\\bad}', true],
    ]) {
        await fs.writeFile(file, body);
        const outline = await tool('outline');
        assert.equal(outline.hasTitle, present, body);
        if (present) assert(!outline.note);
        else assert.match(outline.note, /no title.*Tell the writer.*leave it untitled/);
        assert.equal(await fs.readFile(file, 'utf8'), body);
    }

    // A book's title may stand in a file it includes, or in one that file includes. Where one of
    // them can't be read, nobody can say that there is none.
    await fs.mkdir(pathOf('parts'));
    await fs.writeFile(pathOf('parts/front.litryn'), '\\paginate{\\title{The long way}}');
    await fs.writeFile(pathOf('parts/plain.litryn'), '\\paginate{Packing}');
    await fs.writeFile(pathOf('parts/all.litryn'), '\\include("parts/front.litryn")');
    for (const [names, present] of [
        [['plain', 'front'], true],
        [['all'], true],
        [['plain'], false],
        [['plain', 'lost'], null],
        [['lost', 'front'], true],
        [['all', 'front'], true], // The second \include of a file is left out.
    ]) {
        const body = names.map((n) => `\\include("parts/${n}.litryn")\n`).join('');
        await fs.writeFile(file, body);
        const outline = await tool('outline');
        assert.equal(outline.hasTitle, present, body);
        assert.equal(!!outline.note, present === false, body);
    }
});
const book =
    '-- ' + 'x'.repeat(19996) + '🪶' + 'Café '.repeat(62709) + '\n\\paginate{Close the book now.}';
await serve(book, async ({ tool }) => {
    let args = {};
    let read = '';
    let calls = 0;
    do {
        const reply = await tool('read', args);
        assert.equal(reply.start, Buffer.byteLength(read));
        assert([...reply.text].length <= 20000);
        read += reply.text;
        assert.equal(reply.end, Buffer.byteLength(read));
        if (reply.next) {
            assert.equal([...reply.text].length, 20000);
            assert.deepEqual(reply.next, {
                revision: 1,
                start: reply.end,
                end: Buffer.byteLength(book),
            });
        }
        if (calls++ === 0) assert.equal(reply.end, 20003);
        args = reply.next;
    } while (args);
    assert.equal(calls, 17);
    assert.equal(read, book);
    const end = Buffer.byteLength(book) - 7;
    const first = await tool('read', { start: 5, end });
    assert.equal(first.next.end, end);
    await fs.writeFile(file, book + '\n');
    assert.match(await tool('read', first.next, true), /revision/);
});
await serve('\\paginate{\\heading{Unfinished', async ({ tool }) => {
    assert.equal((await tool('read')).text, '\\paginate{\\heading{Unfinished');
    assert((await tool('outline')).bytes > 0);
});
assert.equal(spawnSync(bin, ['mcp', dir]).status, 1);
assert.equal(spawnSync(bin, ['mcp']).status, 2);
assert.equal(spawnSync(bin, ['mcp', '--help']).status, 0);

const preview = (edits, revision = 1) => ({ revision, edits });
const edit = (old, value) => ({ old, new: value });
const page = (i) => '\\paginate{Visit ' + i + '.}\n';
let expired;
await serve(source, async ({ tool, call }) => {
    const checked = await tool('check', preview([edit('Café', 'Hôtel'), edit('lake', 'pond')]));
    assert.equal(checked.ok, true);
    assert.match(
        checked.reminder,
        /saved file is unchanged.*send all edits against the saved revision/,
    );
    assert.deepEqual(checked.pages, [1]);
    assert.equal(checked.problems.length, 1);
    assert.match(checked.problems[0].message, /warning: .*style/);
    assert.equal(checked.pageCount, 1);
    assert(path.isAbsolute(checked.pdf) && checked.pdf.endsWith('.pdf'));
    assert.equal((await fs.readFile(checked.pdf)).subarray(0, 5).toString(), '%PDF-');
    assert.equal(await fs.readFile(file, 'utf8'), source);
    assert.deepEqual(checked.changes[0], {
        start: Buffer.from(source).indexOf('Café'),
        end: Buffer.from(source).indexOf('Café') + 5,
        old: 'Café',
        new: 'Hôtel',
    });
    const same = await tool('check', { revision: 1 });
    await assert.rejects(fs.stat(checked.pdf), { code: 'ENOENT' });
    await assert.rejects(fs.stat(checked.comparison), { code: 'ENOENT' });
    assert(!('comparison' in same));
    assert.deepEqual(same.pages, []);
    assert.equal(same.changedPages, 0);
    assert.equal((await call('check', { revision: 1, evaluate: true })).error.code, -32602);
    assert.match(await tool('check', { revision: 2 }, true), /revision/);
    const sorted = await tool('check', preview([edit('lake', 'pond'), edit('Walk', 'Run')]));
    assert.deepEqual(
        sorted.changes.map((x) => x.old),
        ['Walk', 'lake'],
    );
    for (const [edits, reason] of [
        [
            [edit('heading', 'Title')],
            /Change 1 .*found several times.*\nline 3, byte \d+\nline 5, byte \d+/,
        ],
        [[edit('Walk', 'Run'), edit('absent', 'something')], /Change 2 .*not found/],
        [[edit('', 'try')], /Change 1 .*start byte/],
        [[{ ...edit('West', 'East'), start: 0 }], /Change 1 .*not found at byte 0/],
        [[{ ...edit('Café', 'Hôtel'), end: 3 }], /Change 1 .*ends at byte/],
        [[edit('lake', 'pond'), edit('ake', 'ok')], /Change 2 overlaps change 1/],
        [[edit('ake', 'pond'), edit('lake', 'ok')], /Change 1 overlaps change 2/],
        [[{ ...edit('lake', 'pond'), path: 'here' }], /Change 1 .*old and new/],
        [[{ old: 'lake', new: 17 }], /Change 1 .*old and new/],
        [[{ ...edit('', ' '), start: Buffer.from(source).indexOf('é') + 1 }], /Change 1 .*UTF-8/],
    ])
        assert.match(await tool('check', preview(edits), true), reason);
    const bad = preview([edit('lake', '\\ocean{lake}')]);
    const refused = JSON.parse(await tool('check', bad, true));
    assert.equal(refused.ok, false);
    assert.equal(refused.pdf, null);
    assert(!('trial' in refused));
    const broken = pathOf('broken.litryn');
    await fs.writeFile(broken, source.replace('lake', '\\ocean{lake}'));
    const direct = spawnSync(bin, ['compile', broken, '--check', '--json'], { encoding: 'utf8' });
    assert.notEqual(direct.status, 0);
    sameProblems(refused, direct);
    assert.equal(refused.reminder, checked.reminder);
    assert(refused.problems.some((x) => x.line && x.column && x.message.includes('ocean')));
    expired = await tool('check', preview([edit('lake', 'pond')]));
});
await assert.rejects(fs.stat(expired.pdf), { code: 'ENOENT' });
await assert.rejects(fs.stat(expired.comparison), { code: 'ENOENT' });

const ten = Array.from({ length: 10 }, (_, i) => page(i + 1)).join('');
await serve(ten, async ({ tool }) => {
    const select = async (edits) => (await tool('check', preview(edits))).pages;
    assert.deepEqual(await select([edit('Visit 4.', 'New name.')]), [4, 5]);
    assert.deepEqual(await select([edit('Visit 4.', 'Visit 5.')]), [4, 5]);
    assert.deepEqual(await select([edit('Visit 4.', 'Visit 3.')]), [4, 5]);
    assert.deepEqual(await select([edit('Visit 10.', 'Closed.')]), [10]);
    assert.deepEqual(await select([edit(page(3), page(33) + page(3))]), [3, 4]);
    assert.deepEqual(await select([edit(page(3), '')]), [3]);
    assert.deepEqual(
        await select([1, 4, 7, 10].map((i) => edit('Visit ' + i + '.', 'See ' + i + '.'))),
        [1, 2, 4, 5, 7, 8],
    );
});
await serve('', async ({ tool }) => {
    const draft = await tool('check', preview([edit('', ten)]));
    assert.deepEqual(draft.pages, [1, 2, 3, 4, 5, 6]);
    assert.equal(draft.pageCount, 10);
    assert.equal(draft.changedPages, 10);
    assert.equal(await fs.readFile(file, 'utf8'), '');
});
// The numbers in a page's own paint definitions have no visible effect when it moves.
const gradient =
    '\\page{\\rectangle(width: 20mm, height: 20mm, fill: \\linear-gradient([black, white]))}\n';
await serve(page(1) + gradient.repeat(4), async ({ tool }) => {
    const result = await tool('check', preview([edit(page(1), page(2) + page(1))]));
    assert.deepEqual(result.pages, [1, 2]);
});
await fs.mkdir(pathOf('nearby'));
const localPicture = 'nearby/river.png';
const localFont = 'nearby/House.ttf';
const pic = '\\paginate{A \\image("nearby/river.png", width: 10mm, alt: "River") walk.}';
const face = '\\font("House", file: "nearby/House.ttf")\n\\document(font-family: "House")\n';
await serve(page(1), async ({ tool }) => {
    // Neither file existed at startup.
    await fs.copyFile('examples/resources/river.png', pathOf(localPicture));
    await fs.copyFile('dependencies/fonts/tinos/Tinos-Regular.ttf', pathOf(localFont));
    for (const draft of [pic, face + page(1), face + pic]) {
        const trial = await tool('check', preview([edit(page(1), draft)]));
        assert.equal(trial.pageCount, 1);
        assert.deepEqual(trial.problems, []);
        // The same source and files through the public compiler produce the same proof.
        const direct = pathOf('local.litryn');
        const pdf = pathOf('local.pdf');
        await fs.writeFile(direct, draft);
        const control = spawnSync(bin, ['compile', direct, '-o', pdf], { encoding: 'utf8' });
        assert.equal(control.status, 0, control.stderr);
        assert.deepEqual(await fs.readFile(trial.pdf), await fs.readFile(pdf));
    }
    await fs.copyFile('examples/resources/litryn-cmyk.icc', pathOf('other.icc'));
    await fs.writeFile(pathOf('other.litryn'), '\\let(silver: black)');
    for (const prefix of [
        '\\document(cmyk-profile: "other.icc")',
        '\\use(shop, file: "other.litryn")',
    ]) {
        assert.match(
            await tool('check', preview([edit(page(1), prefix + '\n' + page(1))]), true),
            /only new pictures and fonts/,
        );
    }
    for (const path of ['../river.png', '/river.png', 'nearby/../nearby/river.png', 'no.png']) {
        await tool('check', preview([edit(page(1), pic.replace(localPicture, path))]), true);
    }
    if (process.platform !== 'win32') {
        await fs.symlink(pathOf(localPicture), pathOf('other.png'));
        await fs.symlink(pathOf('nearby'), pathOf('linked'), 'dir');
        await tool('check', preview([edit(page(1), pic.replace(localPicture, 'other.png'))]), true);
        await tool(
            'check',
            preview([edit(page(1), face.replace('nearby', 'linked') + page(1))]),
            true,
        );
    }
});
await serve(pic, async ({ tool }) => {
    const same = await tool('check', { revision: 1 });
    const old = await fs.readFile(same.pdf);
    assert.deepEqual(same.pages, []);
    await fs.copyFile('examples/resources/river-brighter.png', pathOf(localPicture));
    const updated = await tool('check', { revision: 1 });
    assert.notDeepEqual(await fs.readFile(updated.pdf), old);
    assert.deepEqual(updated.pages, [1]);
    await fs.unlink(pathOf(localPicture));
    assert.match(await tool('check', { revision: 1 }, true), /river\.png|picture|image|file/);
});
await serve(face + page(1), async ({ tool }) => {
    await fs.writeFile(pathOf(localFont), 'no longer a font');
    await tool('check', { revision: 1 }, true);
    await fs.copyFile('dependencies/fonts/tinos/Tinos-Regular.ttf', pathOf(localFont));
    assert((await tool('check', { revision: 1 })).ok);
});
await fs.writeFile(pathOf('part.litryn'), page(8));
await fs.writeFile(pathOf('other-part.litryn'), page(9));
const withChapter = page(1) + '\\include("part.litryn")';
await serve(withChapter, async ({ tool }) => {
    await fs.writeFile(pathOf('part.litryn'), page(8) + page(9));
    const result = await tool('check', preview([edit('Visit 1.', 'Go.')]));
    assert.equal(result.pageCount, 3);
    assert.deepEqual(result.pages, [1, 2, 3]);
    const refusal = await tool('check', preview([edit('part.litryn', 'other-part.litryn')]), true);
    assert.match(refusal, /only new pictures and fonts/);
    await fs.unlink(pathOf('part.litryn'));
    await tool('check', { revision: 1 }, true);
});

// Prose changes may move an existing command. Check that the typed answer, its bold style
// and its forwarded input reach the PDF exactly as in a fresh authorized compile.
async function sameAsOpening(tool, body, delta) {
    const direct = pathOf('direct.litryn');
    const pdf = pathOf('direct.pdf');
    await fs.writeFile(direct, body.replace(delta.old, delta.new));
    const control = spawnSync(bin, ['compile', direct, '--evaluate', '-o', pdf], {
        encoding: 'utf8',
    });
    assert.equal(control.status, 0, control.stderr);
    const changed = await tool('check', preview([delta]));
    assert.deepEqual(await fs.readFile(changed.pdf), await fs.readFile(pdf));
    return changed;
}

const generated = [
    '\\command(mark, takes: inline){ return doc.content({doc.text("From Lua "), doc.strong({body=doc.forward(body)})}) }',
    '\\command(inset, inputs: (steps: 1), subject: steps, returns: length){ 12 * mm + steps * 3 * mm }',
    '\\paginate(margin: \\inset(2)){A trip to \\mark{Rome} today.}',
].join('\n');
// A grant at startup cannot execute a declaration that exists only in a proposed edit.
const declarationAdvice =
    /Checks never run Lua\. Add any new declaration yourself before starting litryn mcp FILE --evaluate\./;
for (const flags of [[], ['--evaluate']]) {
    await serve(
        '',
        async ({ tool }) => {
            for (const declaration of [
                generated,
                '\\lua{error("ran setup")}\n\\paginate{Hello}',
                '\\command(added){error("ran command")}\n\\paginate{\\added}',
            ]) {
                const result = JSON.parse(
                    await tool('check', preview([edit('', declaration)]), true),
                );
                assert.equal(result.ok, false);
                assert.match(result.problems[0].message, declarationAdvice);
                assert.doesNotMatch(
                    JSON.stringify(result),
                    /ran setup|ran command|pass --evaluate/,
                );
                assert.equal((await tool('read')).text, '');
            }
        },
        flags,
    );
}
await serve(generated, async ({ tool }) => {
    assert.match(await tool('check', { revision: 1 }, true), /Lua/i);
    assert.equal((await tool('read')).text, generated);
});
await serve(
    generated,
    async ({ tool }) => {
        for (const delta of [
            edit('A trip', 'A pleasant walk'),
            edit('today.', 'today. \\mark{Rome}'),
            edit('today.}', 'today.}\n\\paginate(margin: \\inset(2)){More about \\mark{Rome}.}'),
        ]) {
            const changed = await sameAsOpening(tool, generated, delta);
            assert(changed.pages.length);
        }
        for (const delta of [
            edit('Rome', 'Oslo'),
            edit('today.', 'today. \\mark{Paris}'),
            edit('\\inset(2)', '\\inset(3)'),
        ]) {
            const refused = JSON.parse(await tool('check', preview([delta]), true));
            assert.equal(refused.ok, false, JSON.stringify(delta));
            assert.equal(refused.problems[0].line, 3);
            assert.match(
                refused.problems[0].message,
                /Checks never run Lua\. Add this call yourself, then restart litryn mcp FILE --evaluate/,
            );
            assert.doesNotMatch(JSON.stringify(refused.problems), /trust/i);
        }
        const changedDeclaration = await tool(
            'check',
            preview([edit('From Lua ', 'Other ')]),
            true,
        );
        assert.match(changedDeclaration, /Lua declarations/);
        assert.match(changedDeclaration, declarationAdvice);
        const clean = await tool('check', { revision: 1 });
        assert.deepEqual(clean.pages, []);
    },
    ['--evaluate'],
);

// A field in running text and a label in a header are different answers to the same spelling.
const folio = '\\command(folio){ return doc.page_number() }\n';
const numbered =
    folio + '\\paginate(header: {Page \\folio}){Here \\folio.\n\\break(page)\nThere \\folio.}';
await serve(
    numbered,
    async ({ tool }) => {
        await sameAsOpening(tool, numbered, edit('There', 'Again \\folio.'));
        // The opening run did not see the label for a third page.
        await tool('check', preview([edit('There', 'There\n\\break(page)\nFurther')]), true);
    },
    ['--evaluate'],
);
await serve(
    folio + '\\paginate{Here \\folio.}',
    async ({ tool }) => {
        await tool('check', preview([edit('\\paginate', '\\paginate(header: {\\folio})')]), true);
    },
    ['--evaluate'],
);

// Failed calls have answers too. Compare the opening diagnostic and its new location with the
// compiler, both before and after the edit, including an error caught by native input binding.
for (const failure of [
    '\\command(oops){ return nothing() }\n\\paginate{A \\oops.}',
    '\\command(oops){ return 45 }\n\\paginate{A \\oops.}',
    '\\command(oops, inputs: (x: number), subject: x){ return "Here" }\n\\paginate{A \\oops("no").}',
    '\\command(oops){ return "Here" }\n\\paginate{A \\oops(extra: 7).}',
    '\\lua{foo()}\n\\command(oops){ return "one" }\n\\paginate{A \\oops.}',
    '\\command(halt){ while true do end }\n\\paginate{A \\halt.}',
    '\\command(inset, inputs: (n: 2), subject: n, returns: length){ missing() }\n' +
        '\\paginate(margin: \\inset(2)){A bad option.}',
]) {
    const body = '-- Before\n' + failure;
    await serve(
        body,
        async ({ tool }) => {
            for (const replacement of ['Before', 'A note.\n\n-- Before']) {
                const direct = pathOf('problem.litryn');
                await fs.writeFile(direct, body.replace('Before', replacement));
                const answer = spawnSync(
                    bin,
                    ['compile', direct, '--check', '--evaluate', '--json'],
                    {
                        encoding: 'utf8',
                    },
                );
                assert.notEqual(answer.status, 0);
                const args =
                    replacement === 'Before'
                        ? { revision: 1 }
                        : preview([edit('Before', replacement)]);
                const report = JSON.parse(await tool('check', args, true));
                sameProblems(report, answer);
                assert.doesNotMatch(JSON.stringify(report.problems), /trust the document/i);
            }
        },
        ['--evaluate'],
    );
}

// Bindings, bad values, spelling corrections and a warning point back to the
// command and option even in the absence of the terminal's source excerpt.
await serve('', async ({ tool }) => {
    for (const [text, name] of [
        ['\\paginate{\\table(inset: 24pt){\\row{Work | Amount}}}', '\\table, option inset'],
        ['\\style(shout, caps: true)\n\\paginate{\\block(shout){Open}}', '\\style, option caps'],
        ['\\paginate{\\block(algin: center){Hello}}', '\\block, option algin'],
        [
            '\\style(shout, color: black, leading: 20pt)\n\\paginate{\\format(shout){Open}}',
            '\\style, option leading',
        ],
        ['\\document(title: "Hello \\- world")\n\\paginate{Title}', '\\document, option title'],
    ]) {
        const warning = name.endsWith('leading');
        const result = await tool('check', preview([edit('', text)]), !warning);
        const { problems } = warning ? result : JSON.parse(result);
        assert(
            problems.some((p) => p.message.includes(name)),
            JSON.stringify(problems),
        );
        assert.doesNotMatch(JSON.stringify(problems), /--allow-problems/);
    }
    const missing = await tool('check', preview([edit('old proof', 'new proof')]), true);
    assert.match(
        missing,
        /Change 1 .*not found.*Copy the old text from read and send all edits again/,
    );
});

const library =
    '\\command(mark, inputs: (place: string), subject: place){ return doc.text(place) }';
await fs.writeFile(pathOf('marks.litryn'), library);
const using = '\\use(house, file: "marks.litryn")\n\\paginate{Visit \\house.mark("Rome").}';
await serve(
    using,
    async ({ tool }) => {
        const run = await tool('check', preview([edit('Visit', 'Come to')]));
        assert.equal(run.pageCount, 1);
        await tool('check', preview([edit('Rome', 'Oslo')]), true);
        await fs.writeFile(
            pathOf('marks.litryn'),
            library.replace('doc.text(place)', 'doc.text("altered")'),
        );
        assert.match(await tool('check', { revision: 1 }, true), /differ from the opening run/);
        await fs.unlink(pathOf('marks.litryn'));
        await tool('check', { revision: 1 }, true);
    },
    ['--evaluate'],
);
const suggestion = (trial) => ({ trial });
const exact = '\ufeff' + source;
const two = [edit('Café', 'Place du Marché'), edit('Walk', 'Cycle')];
await serve(exact, async ({ tool, call, offered, send, request, raw }) => {
    const writes = offered.filter((t) => !t.annotations.readOnlyHint);
    assert.deepEqual(
        writes.map((t) => t.name),
        ['suggest'],
    );
    assert.deepEqual(Object.keys(writes[0].inputSchema.properties), ['trial']);
    assert.deepEqual(writes[0]._meta, { 'anthropic/requiresUserInteraction': true });
    assert(offered.every((t) => t.name === 'suggest' || !t._meta));
    assert.deepEqual(writes[0].inputSchema.required, ['trial']);
    assert(!('approved' in writes[0].inputSchema.properties));
    const { trial } = await tool('check', preview(two));
    const head = '{"jsonrpc":"2.0","id":9,"method":"tools/call",';
    const params = '"params":{"name":"suggest","arguments":' + JSON.stringify(suggestion(trial));
    const twice = await raw(head + '"method":"ping",' + params + '}}');
    assert.equal(twice.error.code, -32600);
    for (const extra of ['"name":"read"', '"arguments":{}']) {
        const response = await raw(head + params + ',' + extra + '}}');
        assert.equal(response.error.code, -32602);
    }
    assert.equal((await call('suggest', { trial, approved: true })).error.code, -32602);
    assert.equal(
        (await call('suggest', { ...suggestion(trial), path: 'other' })).error.code,
        -32602,
    );
    assert.equal((await call('suggest', { trial, pagesSeen: true })).error.code, -32602);
    assert.match(await tool('suggest', suggestion(trial + 1), true), /trial/);
    send({ method: 'tools/call', params: { name: 'suggest', arguments: suggestion(trial) } });
    await request('ping', {});
    assert.equal(await fs.readFile(file, 'utf8'), exact);
    const previousMode = (await fs.stat(file)).mode;
    const receipt = await tool('suggest', suggestion(trial));
    assert.deepEqual(receipt, {
        written: true,
        revision: 2,
        changes: 2,
        rechecked: false,
        note: unseen,
    });
    assert.equal((await fs.stat(file)).mode, previousMode);
    const text = exact.replace('Café', 'Place du Marché').replace('Walk', 'Cycle');
    assert.equal(await fs.readFile(file, 'utf8'), text);
    assert.equal((await tool('read', { revision: 2 })).text, text);
    assert.match(await tool('suggest', suggestion(trial), true), /trial/);
    const second = await tool('check', preview([edit('Cycle', 'Run')], 2));
    await show(tool, 1);
    const seen = await tool('suggest', suggestion(second.trial));
    assert.equal(seen.note, viewer ? undefined : unseen);
    assert.equal(await fs.readFile(file, 'utf8'), text.replace('Cycle', 'Run'));
});
await serve(source, async ({ tool }) => {
    const draft = await tool('check', preview(two));
    const other = '-- Author note\r\n' + source.replace('Next.', 'June.');
    await fs.writeFile(file, other);
    await tool('outline');
    const receipt = await tool('suggest', { trial: draft.trial });
    assert.equal(receipt.note, unseen);
    assert(receipt.rechecked);
    assert.equal(receipt.revision, 3);
    assert.equal(
        await fs.readFile(file, 'utf8'),
        other.replace('Café', 'Place du Marché').replace('Walk', 'Cycle'),
    );
});
await serve(source, async ({ tool }) => {
    const first = await tool('check', preview(two));
    const second = await tool('check', preview(two));
    assert.match(await tool('suggest', suggestion(first.trial), true), /trial/);
    const changed = source.replace('Walk', 'Ride');
    await fs.writeFile(file, changed);
    assert.match(await tool('suggest', suggestion(second.trial), true), /Change 2 .*not found/);
    assert.equal(await fs.readFile(file, 'utf8'), changed);
    const trial = await tool('check', preview([edit('Ride', 'Cycle')], 2));
    await tool('check', preview([edit('Ride', '\\wrong')], 2), true);
    assert.match(await tool('suggest', suggestion(trial.trial), true), /trial/);
});
await serve(source, async ({ tool }) => {
    const { trial } = await tool('check', preview(two));
    const invalid = source.replace('Next.', '\\badthing{Next.}');
    await fs.writeFile(file, invalid);
    assert.match(await tool('suggest', suggestion(trial), true), /badthing/);
    assert.equal(await fs.readFile(file, 'utf8'), invalid);
});
await serve('', async ({ tool }) => {
    const { trial } = await tool('check', preview([edit('', page(42))]));
    await tool('suggest', suggestion(trial));
    assert.equal(await fs.readFile(file, 'utf8'), page(42));
});
await serve('\\paginate{Library Library}', async ({ tool }) => {
    const { trial } = await tool('check', preview([{ ...edit('Library', 'Workshop'), start: 10 }]));
    const other = '\\paginate{Library Library Library}';
    await fs.writeFile(file, other);
    assert.match(
        await tool('suggest', suggestion(trial), true),
        /Change 1 .*found several times.*\nline 1, byte 10\nline 1, byte 18\nline 1, byte 26/,
    );
    assert.equal(await fs.readFile(file, 'utf8'), other);
});
if (process.platform !== 'win32') {
    await serve(source, async ({ tool }) => {
        const { trial } = await tool('check', preview(two));
        const other = pathOf('other.litryn');
        await fs.rename(file, other);
        await fs.symlink(other, file);
        assert.match(await tool('suggest', suggestion(trial), true), /open document/);
        assert.equal(await fs.readFile(other, 'utf8'), source);
        await fs.unlink(file);
    });
}

// A form is a server request inside the outstanding tools/call. Only its own response
// can release that write. The tool arguments cannot answer the question.
async function ask({ send, next }, id, draft) {
    send({
        id,
        method: 'tools/call',
        params: { name: 'suggest', arguments: suggestion(draft.trial) },
    });
    const question = await next();
    assert.equal(question.method, 'elicitation/create', JSON.stringify(question));
    const schema = question.params.requestedSchema;
    assert.equal(schema.type, 'object');
    assert.deepEqual(schema.required, ['decision']);
    assert.deepEqual(Object.keys(schema.properties), ['decision']);
    const field = schema.properties.decision;
    assert.equal(field.type, 'string');
    assert.equal(field.title, 'Write these changes?');
    assert.deepEqual(field.enum, ["Don't write", 'Write']);
    assert(!('default' in field));
    const message = question.params.message;
    const [summary, pdf, seen] = message.split('\n');
    assert(summary.startsWith(draft.changes.length + ' change'));
    assert(pdf.includes(draft.pdf));
    assert(seen.startsWith('The AI '));
    assert.equal(draft.comparison, path.join(path.dirname(draft.pdf), 'review.txt'));
    assert(seen.includes('review.txt'));
    const full = await fs.readFile(draft.comparison, 'utf8');
    const quote = (s, limit) => {
        if (!s) return ' (empty)';
        const parts = s.split(/(?<=\r\n|[\n\v\f\u0085\u2028\u2029])|(?<=\r)(?!\n)/u);
        const left = parts.length - limit;
        const note = left > 0 ? ' (' + left + ' line' + (left === 1 ? '' : 's') + ' left out)' : '';
        return note + '\n    ' + parts.slice(0, limit).join('    ');
    };
    for (const c of draft.changes) {
        for (const [view, limit] of [
            [message, 20],
            [full, Infinity],
        ]) {
            assert(
                view.includes(
                    'Old text' + quote(c.old, limit) + '\nNew text' + quote(c.new, limit),
                ),
                view.slice(0, 1000),
            );
        }
    }
    return question;
}
async function answer({ send, next }, question, id, result) {
    send({ id: question.id, result });
    const response = await next();
    assert.equal(response.id, id);
    return response.result;
}
const form = { elicitation: { form: {} } };
const write = { action: 'accept', content: { decision: 'Write' } };
const skip = { action: 'accept', content: { decision: "Don't write" } };
// Check the actual image against its own PDF. Only one delivered picture per
// distinct changed page counts. No viewer request takes a filename or command.
await serve(
    '',
    async (client) => {
        const { tool, call } = client;
        assert.match(await tool('page', { page: 1 }, true), /no current PDF/);
        const twoPages = preview([edit('', page(1) + page(2))]);
        const draft = await tool('check', twoPages);
        for (const bad of [
            {},
            { page: 1, path: draft.pdf },
            { page: 1, command: 'pdftoppm' },
            { page: 1, trial: draft.trial },
        ])
            assert.equal((await call('page', bad)).error.code, -32602);
        for (const n of [0, -1, 1.1, '1', null, [], {}, 3, 1e30])
            assert.match(await tool('page', { page: n }, true), /page number from 1 to 2/);
        const second = await show(tool, 2);
        if (viewer) {
            const actual = spawnSync(
                'pdftoppm',
                ['-png', '-singlefile', '-scale-to', '1230', '-f', '2', '-l', '2', draft.pdf],
                { maxBuffer: 8 * 1024 * 1024 },
            );
            assert.equal(actual.status, 0, actual.stderr.toString());
            assert(second.equals(actual.stdout), 'page must show the requested page of this PDF');
            assert((await show(tool, 2)).equals(second));
        }
        const q = await ask(client, 61, draft);
        assert(
            q.params.message
                .split('\n')[2]
                .startsWith(viewer ? 'The AI was shown 1 of 2 changed pages' : unseen),
        );
        assert((await answer(client, q, 61, skip)).isError);
        assert.equal(await fs.readFile(file, 'utf8'), '');
        assert.match(await tool('page', { page: 2 }, true), /no current PDF/);
        const retry = await tool('check', twoPages);
        await show(tool, 1);
        await show(tool, 2);
        const all = await ask(client, 62, retry);
        assert(
            all.params.message.includes(viewer ? 'The AI was shown all 2 changed pages' : unseen),
        );
        await answer(client, all, 62, skip);
        const proof = await tool('check', twoPages);
        await show(tool, 1);
        const replaced = await tool('check', twoPages);
        await assert.rejects(fs.stat(proof.pdf), { code: 'ENOENT' });
        await fs.truncate(replaced.pdf, 1);
        assert((await tool('page', { page: 1 }, true)).includes(unseen));
        const reset = await ask(client, 63, replaced);
        assert(reset.params.message.includes(unseen));
        await answer(client, reset, 63, skip);
        await tool('check', twoPages);
        await tool('check', preview([edit('', '\\badthing')]), true);
        assert.match(await tool('page', { page: 1 }, true), /no current PDF/);
    },
    [],
    form,
);

// Even where Poppler is installed, an empty search path gives a real text-only
// session. An unusable renderer also cannot turn an error into a shown page.
const noProgram = pathOf('no-viewer');
await fs.mkdir(noProgram);
const viewerPaths = [noProgram];
if (process.platform !== 'win32') {
    const broken = pathOf('viewer with spaces');
    await fs.mkdir(broken);
    await fs.writeFile(path.join(broken, 'pdftoppm'), '#!/bin/sh\nprintf "not a PNG"\n', {
        mode: 0o700,
    });
    viewerPaths.push(broken);
}
for (const search of viewerPaths)
    await serve(
        page(1),
        async (client) => {
            const { tool } = client;
            const draft = await tool('check', preview([edit('Visit', 'Leave')]));
            const error = await tool('page', { page: 1 }, true);
            assert(error.includes('pdftoppm') && error.includes(unseen), error);
            const q = await ask(client, 64, draft);
            assert(q.params.message.includes(unseen));
            const result = await answer(client, q, 64, write);
            assert.equal(JSON.parse(result.content[0].text).note, unseen);
            assert.equal(await fs.readFile(file, 'utf8'), page(1).replace('Visit', 'Leave'));
            assert.match(await tool('page', { page: 1 }, true), /no current PDF/);
        },
        [],
        form,
        '2025-11-25',
        { ...environment, PATH: search },
    );

await serve(
    source,
    async ({ offered }) => {
        assert.deepEqual(offered.find((t) => t.name === 'suggest')._meta, {
            'anthropic/requiresUserInteraction': true,
        });
    },
    [],
    { elicitation: { url: {} } },
    '2025-11-25',
);
await serve(
    exact,
    async (client) => {
        const { tool, call, send, request, raw } = client;
        const trial = () => tool('check', preview([...two].reverse()));
        assert(client.offered.every((t) => !('_meta' in t)));
        const checked = await trial();
        for (const extra of [write.content, write, { content: write.content }]) {
            const attempt = await call('suggest', { trial: checked.trial, ...extra });
            assert.equal(attempt.error.code, -32602);
        }
        assert.equal(await fs.readFile(file, 'utf8'), exact);
        for (const decision of [
            skip,
            { action: 'decline' },
            { action: 'cancel' },
            { action: 'accept' },
            { action: 'accept', content: {} },
            { action: 'accept', content: { decision: 'write' } },
            { action: 'accept', content: { decision: true } },
            { action: 'accept', content: { decision: 'Write', extra: true } },
            { action: 'decline', content: write.content },
            { action: 'cancel', content: write.content },
            { action: 'yes', content: write.content },
        ]) {
            const draft = await trial();
            const q = await ask(client, 'first', draft);
            assert(q.params.message.includes(unseen));
            assert.equal(
                q.params.message.split('\n')[0],
                '2 changes, lines 3, 4: "Café" → "Place du Marché", "Walk" → "Cycle"',
            );
            assert.match(q.params.message, /Changed page 1 · /);
            assert.deepEqual(q.params.message.match(/^Change .+$/gm), [
                'Change 1 on line 3',
                'Change 2 on line 4',
            ]);
            assert(!q.params.message.includes('byte'));
            assert.equal(await fs.readFile(file, 'utf8'), exact);
            assert.deepEqual((await request('ping', {})).result, {});
            assert((await call('suggest', suggestion(draft.trial))).error);
            assert((await call('check', preview(two))).error);
            assert((await call('page', { page: 1 })).error);
            assert((await answer(client, q, 'first', decision)).isError);
            send({ id: q.id, result: write });
            await request('ping', {});
            assert.equal(await fs.readFile(file, 'utf8'), exact);
            assert.match(await tool('suggest', suggestion(draft.trial), true), /trial/);
        }
        const fail = await ask(client, 30, await trial());
        send({ id: fail.id, error: { code: -32601, message: 'form unavailable' } });
        assert((await client.next()).result.isError);
        for (const extra of [
            '"action":"decline","content":{"decision":"Write"}',
            '"content":{"decision":"Write"},"content":{}',
            '"content":{"decision":"Write","decision":"Write"}',
        ]) {
            const duplicate = await ask(client, 31, await trial());
            const invalid = await raw(
                '{"jsonrpc":"2.0","id":' +
                    JSON.stringify(duplicate.id) +
                    ',"result":{"action":"accept",' +
                    extra +
                    '}}',
            );
            assert(invalid.result.isError);
            assert.equal(await fs.readFile(file, 'utf8'), exact);
        }
        const cancelled = await ask(client, 32, await trial());
        send({ method: 'notifications/cancelled', params: { requestId: 32 } });
        const draft = await trial();
        await show(tool, 1);
        const q = await ask(client, 'final', draft);
        assert(q.params.message.includes(viewer ? 'The AI was shown the changed page' : unseen));
        send({ id: cancelled.id, result: write });
        await request('ping', {});
        assert.equal(await fs.readFile(file, 'utf8'), exact);
        const saved = await answer(client, q, 'final', write);
        await assert.rejects(fs.stat(draft.comparison), { code: 'ENOENT' });
        assert(!saved.isError);
        assert(JSON.parse(saved.content[0].text).written);
        assert.equal(
            await fs.readFile(file, 'utf8'),
            exact.replace('Walk', 'Cycle').replace('Café', 'Place du Marché'),
        );
    },
    [],
    form,
    '2025-11-25',
);

// The first three lines must stand on their own when a window hides the passages.
const notice = '\\paginate{\n\\heading{Hours}\n\nOpen Monday from 10 to 4.\n}';
await serve(
    notice,
    async (client) => {
        for (const old of ['Monday', 'Open Monday from 10 to 4.']) {
            const draft = await client.tool(
                'check',
                preview([edit(old, old.replace('Monday', 'Tuesday'))]),
            );
            const q = await ask(client, 50, draft);
            const [summary, pdf, seen] = q.params.message.split('\n');
            assert.equal(summary, '1 change, line 4: "Monday" → "Tuesday"');
            assert(pdf.slice(0, 70).includes('review.pdf'));
            assert(pdf.endsWith('Changed page 1 · ' + draft.pdf));
            assert.equal(seen, unseen + ' · Full comparison in review.txt');
            assert((await answer(client, q, 50, skip)).isError);
            await assert.rejects(fs.stat(draft.comparison), { code: 'ENOENT' });
            await assert.rejects(fs.stat(path.dirname(draft.pdf)), { code: 'ENOENT' });
            assert.equal(await fs.readFile(file, 'utf8'), notice);
        }
    },
    [],
    form,
);

const hundred = [
    '\\paginate{',
    ...Array.from({ length: 98 }, (_, i) => 'Line ' + (i + 2) + '.'),
    '}',
];
await serve(
    '',
    async (client) => {
        const body = hundred.join('\r\n') + '\r\n';
        const draft = await client.tool('check', preview([edit('', body)]));
        const q = await ask(client, 51, draft);
        assert.match(q.params.message, /^1 change, line 1: add 100 lines \(80 left out\), /);
        assert.match(q.params.message, /New text \(80 lines left out\)/);
        assert.equal(q.params.message.match(/^    /gm).length, 20);
        assert(q.params.message.endsWith('    Line 20.\r\n'));
        assert(!q.params.message.includes('Line 21.'));
        assert((await fs.readFile(draft.comparison, 'utf8')).includes('    Line 99.\r\n    }'));
        await answer(client, q, 51, write);
        assert.equal(await fs.readFile(file, 'utf8'), body);
    },
    [],
    form,
);
await serve(
    hundred.join('\n'),
    async (client) => {
        for (const n of [20, 21]) {
            const before = hundred.slice(1, n + 1).join('\n');
            const after = before.replaceAll('Line', 'Row').replaceAll('\n', '\u2028');
            const draft = await client.tool('check', preview([edit(before, after)]));
            const q = await ask(client, 52, draft);
            assert.equal(
                (q.params.message.match(/1 line left out/g) || []).length,
                n === 20 ? 0 : 2,
            );
            assert.equal(q.params.message.match(/^    /gm).length, 40);
            await answer(client, q, 52, skip);
        }
    },
    [],
    form,
);

// A document can contain words that look like the form itself. Every line stays quoted.
const lines = 'First line.\r\nChange 2 on line 3\rOld text\nLast line.';
const replacement = 'New text\nChange 4 on line 5\r\nOne more.\u2028Change 7 on line 1';
await serve(
    '\\paginate{\r\n' + lines + '\r\nSome more.\n}',
    async (client) => {
        const draft = await client.tool(
            'check',
            preview([edit('Some more.', ''), edit(lines, replacement)]),
        );
        const q = await ask(client, 21, draft);
        assert.deepEqual(q.params.message.match(/^Change .+$/gm), [
            'Change 1 on lines 2–5',
            'Change 2 on line 6',
        ]);
        assert((await answer(client, q, 21, skip)).isError);
        const note = await client.tool(
            'check',
            preview([{ ...edit('', '-- A note.\n'), start: 0 }]),
        );
        assert.equal(note.changedPages, 0);
        const quiet = await ask(client, 22, note);
        assert.match(quiet.params.message, /No visible changes/);
        assert.match(quiet.params.message, /Change 1 on line 1\nOld text \(empty\)/);
        await answer(client, quiet, 22, skip);
    },
    [],
    form,
);

for (const conflict of [false, true])
    await serve(
        source,
        async (client) => {
            const draft = await client.tool('check', preview(two));
            await show(client.tool, 1);
            const q = await ask(client, 46, draft);
            const during = source.replace(conflict ? 'Walk' : 'Next.', 'April.');
            await fs.writeFile(file, during);
            assert(client.offered.every((t) => !('_meta' in t)));
            const answerToCall = await answer(client, q, 46, write);
            assert.equal(answerToCall.isError, conflict);
            if (conflict) assert.match(answerToCall.content[0].text, /Change 2 .*not found/);
            assert.equal(
                await fs.readFile(file, 'utf8'),
                conflict
                    ? during
                    : during.replace('Walk', 'Cycle').replace('Café', 'Place du Marché'),
            );
            if (!conflict) assert.equal(JSON.parse(answerToCall.content[0].text).note, unseen);
        },
        [],
        { elicitation: {} },
    );

await serve(
    ten,
    async (client) => {
        const draft = await client.tool(
            'check',
            preview([1, 4, 7, 10].map((i) => edit('Visit ' + i + '.', 'See ' + i + '.'))),
        );
        assert.equal(draft.changedPages, 4);
        for (const [seen, count] of [
            [draft.pages, 3],
            [[1, 2, 4, 5, 1], 2],
            [[2], 0],
        ]) {
            const check = await client.tool('check', preview(draft.changes));
            for (const number of seen) await show(client.tool, number);
            const q = await ask(client, 42, check);
            assert.match(q.params.message, /Changed pages 1, 4, 7, 10 · /);
            const note = viewer ? 'The AI was shown ' + count + ' of 4 changed pages' : unseen;
            assert(q.params.message.includes(note), q.params.message);
            await answer(client, q, 42, skip);
        }
        assert.equal(await fs.readFile(file, 'utf8'), ten);
    },
    [],
    form,
);
const longReport = Array.from({ length: 169 }, (_, i) => page(i + 1)).join('');
await serve(
    longReport,
    async (client) => {
        const all = longReport.substring(page(1).length);
        const draft = await client.tool(
            'check',
            preview([edit(all, all.replaceAll('Visit', 'See'))]),
        );
        assert.equal(draft.pageCount, 169);
        assert.equal(draft.changedPages, 168);
        assert.deepEqual(draft.pages, [2, 3, 4, 5, 6, 7]);
        for (const number of draft.pages) await show(client.tool, number);
        const q = await ask(client, 12, draft);
        assert.match(q.params.message, /Changed pages 2–169 · /);
        const note = viewer ? 'The AI was shown 6 of 168 changed pages' : unseen;
        assert(q.params.message.includes(note));
        assert.equal(JSON.parse((await answer(client, q, 12, write)).content[0].text).note, note);
    },
    [],
    form,
);

await fs.writeFile(pathOf('part.litryn'), page(4));
await serve(
    withChapter,
    async (client) => {
        const draft = await client.tool('check', preview([edit('Visit', 'Leave')]));
        await show(client.tool, 1);
        const question = await ask(client, 33, draft);
        await fs.writeFile(pathOf('part.litryn'), '\\badchange');
        const reply = await answer(client, question, 33, write);
        assert(reply.isError);
        assert.equal(await fs.readFile(file, 'utf8'), withChapter);
    },
    [],
    form,
);
