// Project-local libraries through `litryn compile`: both example documents, located refusals
// for every way a dependency can fail, trust, and project input equal to source input.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import {
    decodeProject,
    encodeProject,
    readProjectEntries,
    writeProjectEntries,
} from '../apps/editor/host/project.mjs';
import { storySource } from './story_fixture.mjs';
import { OP } from '../apps/editor/host/protocol_constants.mjs';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [litryn, executable] = process.argv.slice(2).map((p) => path.resolve(p));
const fontDir = path.resolve('dependencies/fonts/tinos');
const example = path.resolve('examples/house-style');
const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'];
const facePaths = faces.map((f) => path.join(fontDir, `Tinos-${f}.ttf`));
const directory = temporaryDirectory('litryn-library-hosts-');
const compile = (input, ...args) =>
    spawnSync(litryn, ['compile', input, '--font-dir', fontDir, ...args], { encoding: 'utf8' });
const raw = (input, ...args) =>
    spawnSync(litryn, ['compile', input, ...args], { encoding: 'utf8' });
const write = async (name, bytes) => {
    const at = path.join(directory, name);
    await fs.mkdir(path.dirname(at), { recursive: true });
    await fs.writeFile(at, bytes);
    return at;
};
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');

async function refused(name, doc, exit, pattern, ...args) {
    const input = await write(name, doc);
    const result = compile(input, '--check', '--evaluate', ...args);
    assert.equal(result.status, exit, `${name}: ${result.stderr}`);
    assert.match(result.stderr, pattern, name);
}

try {
    const library = await fs.readFile(path.join(example, 'styles/house.litryn'));
    await write('styles/house.litryn', library);
    const styleOnly = '\\style(body, font-size: 11pt)\n';
    await write('styles/plain.litryn', styleOnly);

    // Both example documents compose, deterministically and from the same exact bytes.
    const facts = {};
    for (const name of ['report', 'letter']) {
        const output = path.join(directory, name + '.ltf');
        const input = path.join(example, name + '.litryn');
        let result = compile(input, '-o', output, '--evaluate', '--json');
        assert.equal(result.status, 0, result.stderr);
        const report = JSON.parse(result.stdout);
        assert.equal(report.libraries.length, 1);
        assert.equal(report.libraries[0].path, 'styles/house.litryn');
        assert.equal(report.libraries[0].sha256, sha(library));
        assert.equal(report.libraries[0].pinned, false);
        facts[name] = await fs.readFile(output);
        const again = path.join(directory, name + '-again.ltf');
        result = compile(input, '-o', again, '--evaluate');
        assert.equal(result.status, 0, result.stderr);
        assert.deepEqual(await fs.readFile(again), facts[name], 'deterministic resolution');
        // Built by the library's Lua with `..`, a number input concatenating as a Lua number.
        const words = facts[name].toString('latin1');
        assert.match(words, /Finding: |Note: /, "the library's Lua text reached the page");
        assert.match(
            words,
            /Editorial desk \/ 2 copies|The editors \/ 1 copies/,
            'a number default concatenated onto the page',
        );
        // Untrusted: a used library's Lua is refused before anything runs: naming the library, or
        // at the first call the pages draw from it (`\rule-mark` in the library's page mark,
        // located in the library's bytes).
        result = compile(input, '--check');
        assert.equal(result.status, 2, result.stderr);
        assert.match(
            result.stderr,
            /library (house|office) contains Lua; pass --evaluate|house\.litryn:\d+:\d+: this value comes from a library's Lua; pass --evaluate/,
        );
    }
    assert.notDeepEqual(facts.report, facts.letter);

    // A document with no Lua of its own whose margin calls a library's Lua-valued command
    // (LANGUAGE §9): untrusted, nothing runs (the body would stop with 3199 if it did);
    // trusted, the Lua computes the margin.
    await write(
        'styles/measure.litryn',
        '\\command(gutter, inputs: (n: 1), subject: n, returns: length){ n * 3 * mm }\n' +
            '\\command(broken, returns: length){ error("ran") }\n',
    );
    for (const [call, status, message] of [
        ['\\house.broken', 2, /:2:22: this value comes from a library's Lua; pass --evaluate/],
        ['\\house.gutter(4)', 2, /pass --evaluate/],
    ]) {
        const measured = await write(
            'measured.litryn',
            `\\use(house, file: "styles/measure.litryn")\n\\paginate(r, margin: ${call}){Text.}\n`,
        );
        const refused = compile(measured, '--check');
        assert.equal(refused.status, status, refused.stderr);
        assert.match(refused.stderr, message);
    }
    const measured = await write(
        'measured.litryn',
        '\\use(house, file: "styles/measure.litryn")\n\\paginate(r, margin: \\house.gutter(4)){Text.}\n',
    );
    const literal = await write('literal.litryn', '\\paginate(r, margin: 12mm){Text.}\n');
    const computed = compile(measured, '-o', path.join(directory, 'measured.pdf'), '--evaluate');
    assert.equal(computed.status, 0, computed.stderr);
    assert.equal(
        compile(literal, '-o', path.join(directory, 'literal.pdf'), '--evaluate').status,
        0,
    );
    assert.deepEqual(
        await fs.readFile(path.join(directory, 'measured.pdf')),
        await fs.readFile(path.join(directory, 'literal.pdf')),
        "the library's Lua gave the margin written out",
    );

    // An untrusted document with a style-only library needs no grant.
    const styled =
        '\\use(house, file: "styles/plain.litryn")\n\n\\paginate(s){\\format(house.body){Hi}}\n';
    let input = await write('styled.litryn', styled);
    let result = compile(input, '--check');
    assert.equal(result.status, 0, result.stderr);

    // Generated output and refusal never reach a qualifier the document did not declare.
    const use = '\\use(house, file: "styles/house.litryn")\n\n';
    await refused(
        'unqualified.litryn',
        use + '\\paginate(s){\n\\note{x}\n}\n',
        3,
        /:4:1: .*no command has this name: .* \(\\note\)/,
    );
    await refused(
        'other.litryn',
        use + '\\paginate(s){\\other.note{x}}\n',
        3,
        /no command has this name: .* \(\\other\.note\)/,
    );
    await refused(
        'undeclared-style.litryn',
        use + '\\paginate(s){\\block(other.body){x}}\n',
        3,
        /:3:21: no style has this name/,
    );

    // Missing dependency: a problem located at the \use, which is left out, exit 3.
    await refused(
        'missing.litryn',
        '\n\\use(x, file: "styles/none.litryn")\n',
        3,
        /:2:1: .*no file is at this path/,
    );
    // Collision: a repeated qualifier or path is a problem at the later \use, left out.
    await refused(
        'collision.litryn',
        '\\use(x, file: "styles/plain.litryn")\n\\use(x, file: "styles/house.litryn")\n',
        3,
        /:2:.*already used under another name/,
    );
    await refused(
        'collision-path.litryn',
        '\\use(a, file: "styles/plain.litryn")\n\\use(b, file: "styles/plain.litryn")\n',
        3,
        /:2:.*already used under another name/,
    );
    // Traversal and absolute paths are language errors, never filesystem reads.
    for (const spelled of ['../outside.litryn', '/etc/x.litryn', 'a/../b.litryn', 'a\\\\b.litryn'])
        await refused(
            'path.litryn',
            `\\use(x, file: "${spelled}")\n`,
            3,
            /:1:1: .*library path is relative/,
        );
    // A symbolic link cannot redirect an admitted path out of the root.
    const outside = await write('outside/secret.litryn', styleOnly);
    await write('root/placeholder', '');
    await fs.symlink(outside, path.join(directory, 'root/link.litryn'));
    await fs.symlink(path.dirname(outside), path.join(directory, 'root/dir'));
    const root = path.join(directory, 'root');
    for (const spelled of ['link.litryn', 'dir/secret.litryn'])
        await refused(
            'root/link-doc.litryn',
            `\\use(x, file: "${spelled}")\n`,
            3,
            /no file is at this path/,
        );
    // --library-root replaces the input's directory, and only reads inside it.
    await write('elsewhere/l.litryn', styleOnly);
    input = await write('rooted.litryn', storySource('\\use(h, file: "l.litryn")\n\n', 'Hi.'));
    assert.equal(compile(input, '--check').status, 3);
    assert.equal(
        compile(input, '--check', '--library-root', path.join(directory, 'elsewhere')).status,
        0,
    );
    assert.equal(root.length > 0, true);
    // What is wrong in a library is told at its \use, with its own file, line and column.
    await write('styles/bad.litryn', '\\style(a)\n\nSome prose.\n');
    await refused(
        'bad.litryn',
        '\\use(x, file: "styles/bad.litryn")\n',
        3,
        /bad\.litryn:1:1: .*\(styles\/bad\.litryn:3:1: a library admits only/,
    );
    // An authored pin: immutable, and changed bytes are diagnosed at the \use.
    const pinned = (digest) =>
        storySource(`\\use(x, file: "styles/plain.litryn", sha256: "${digest}")\n\n`, 'Hi.');
    await refused('pinned-bad.litryn', pinned('0'.repeat(64)), 3, /:1:1: .*differ from the sha256/);
    input = await write('pinned.litryn', pinned(sha(Buffer.from(styleOnly))));
    result = compile(input, '--check', '--json');
    assert.equal(result.status, 0, result.stderr);
    assert.equal(JSON.parse(result.stdout).libraries[0].pinned, true);

    // Project input: the carried closure gives the same facts as source input, and needs a
    // grant all over again. Reopen preserves exact module identities and carries no trust.
    const fonts = await Promise.all(facePaths.map((p) => fs.readFile(p)));
    const license = await fs.readFile(path.join(fontDir, 'OFL.txt'));
    const profile = Buffer.from(
        JSON.stringify(
            {
                format: 'litryn-layout-profile',
                version: 1,
                defaults: { family: 'Tinos' },
                fonts: faces.map((role, i) => ({
                    role,
                    sha256: sha(fonts[i]),
                    face: 0,
                    instance: 'static',
                })),
                fontLicense: sha(license),
            },
            null,
            2,
        ) + '\n',
    );
    const source = await fs.readFile(path.join(example, 'report.litryn'));
    const written = await writeProjectEntries({
        source,
        profile,
        fonts,
        licenses: [license],
        libraries: [{ path: 'styles/house.litryn', bytes: library }],
    });
    const encoded = await encodeProject(written);
    const reopened = await decodeProject(encoded);
    assert.equal(reopened.libraries.length, 1);
    assert.equal(reopened.libraries[0].path, 'styles/house.litryn');
    assert.equal(reopened.libraries[0].sha256, sha(library));
    assert.deepEqual(Buffer.from(reopened.libraries[0].bytes), library);
    assert.deepEqual(await encodeProject(reopened), encoded, 'project reopen is exact');
    const project = await write('report.litryn-project', encoded);
    result = raw(project, '--check');
    assert.equal(result.status, 2, result.stderr);
    assert.match(
        result.stderr,
        /library house contains Lua|house\.litryn:\d+:\d+: this value comes from a library's Lua/,
        'a project imports no trust',
    );
    const fromProject = path.join(directory, 'project.ltf');
    result = raw(project, '-o', fromProject, '--evaluate');
    assert.equal(result.status, 0, result.stderr);
    assert.deepEqual(await fs.readFile(fromProject), facts.report, 'project equals source input');
    // Options naming outside inputs do not apply to a closed project.
    assert.equal(raw(project, '--check', '--font-dir', fontDir).status, 2);
    assert.equal(raw(project, '--check', '--library-root', directory).status, 2);

    // Changed bytes against the project pin, and other tampering, refuse by name.
    const tampered = new Map(reopened.entries);
    const key = `libraries/${sha(library)}.litryn`;
    tampered.set(key, Buffer.concat([library, Buffer.from('\n')]));
    const reencode = (entries) =>
        Buffer.from(
            JSON.stringify(
                {
                    format: 'litryn-project-transfer',
                    version: 1,
                    entries: [...entries]
                        .sort(([a], [b]) => (a < b ? -1 : 1))
                        .map(([p, b]) => ({ path: p, bytes: Buffer.from(b).toString('base64') })),
                },
                null,
                2,
            ) + '\n',
        );
    await assert.rejects(readProjectEntries(tampered), /identity mismatch/);
    result = raw(await write('tampered.litryn-project', reencode(tampered)), '--check');
    assert.equal(result.status, 5, result.stderr);
    assert.match(result.stderr, /differ from the identity pinned.*libraries\//);
    const absent = new Map(reopened.entries);
    absent.delete(key);
    result = raw(await write('absent.litryn-project', reencode(absent)), '--check');
    assert.equal(result.status, 5, result.stderr);
    assert.match(result.stderr, /listed project entry is absent/);
    const unlisted = new Map(reopened.entries);
    unlisted.set(`libraries/${'a'.repeat(64)}.litryn`, Buffer.from('x'));
    result = raw(await write('unlisted.litryn-project', reencode(unlisted)), '--check');
    assert.equal(result.status, 2, result.stderr);
    assert.match(result.stderr, /unlisted entry/);
    // Noncanonical transport refuses rather than parsing loosely.
    const spaced = Buffer.from(encoded.toString().replace('\n  "version"', '\n   "version"'));
    result = raw(await write('spaced.litryn-project', spaced), '--check');
    assert.equal(result.status, 2, result.stderr);
    assert.match(result.stderr, /not a canonical project transfer/);
    const oldManifest = new Map(reopened.entries);
    oldManifest.set(
        'project.json',
        Buffer.from(
            reopened.entries.get('project.json').toString().replace('"version": 5', '"version": 4'),
        ),
    );
    result = raw(await write('old.litryn-project', reencode(oldManifest)), '--check');
    assert.equal(result.status, 2, result.stderr);
    assert.match(result.stderr, /project version is not supported/);

    // Source completion lists qualified declared commands while untrusted; nothing executes,
    // though this library's setup would fail if it ever ran.
    const worker = new EditorWorker(executable, ['Tinos', ...facePaths]);
    try {
        const failing = Buffer.from(
            '\\command(boom, takes: inline){ error("must not run") }\n\\lua{error("must not run")}\n',
        );
        const call = '\\house.boom{Text.}';
        const doc = Buffer.from(storySource('\\use(house, file: "lib.litryn")\n\n', call));
        let r = await worker.request(1, 1, 0, 0, doc);
        assert.equal(r.status, 0);
        r = await worker.request(74, 1, 0, 1, libraryFrame('lib.litryn', failing));
        assert.equal(r.status, 0);
        const asked = {
            method: 'textDocument/completion',
            params: { position: { line: 0, character: doc.indexOf(call) + 1 } },
        };
        r = await worker.request(OP.language, 1, 0, 1, Buffer.from(JSON.stringify(asked)));
        assert.equal(r.status, 0);
        assert.equal(r.trusted, false);
        const offered = JSON.parse(r.json).items.map((item) => item.label);
        assert.deepEqual(
            offered.filter((label) => label.startsWith('house.')),
            ['house.boom'],
        );
        r = await worker.request(75, 1, 0, 1, Buffer.alloc(8));
        assert.equal(r.status, 0);
        const state = JSON.parse(r.json);
        assert.equal(state.uses[0].library, 'house');
        assert.equal(state.uses[0].path, 'lib.litryn');
        assert.equal(state.uses[0].status, 'ready');
        assert.equal(state.uses[0].writable, true);
        assert.equal(state.uses[0].sha256, sha(failing));
        assert.equal(state.uses[0].commands, 1);
        assert.equal(state.uses[0].lua, true);
        assert.equal(state.trustRequired, true);
    } finally {
        await worker.close?.();
    }
    {
        // `for:` styles of equal specificity: the document's hide a library's and a later
        // library's an earlier one's; only two of one origin setting one property refuse.
        await write('for/a.litryn', '\\style(for: \\heading, font-size: 30pt, italic: true)\n');
        await write('for/b.litryn', '\\style(for: \\heading, font-size: 26pt)\n');
        const body = '\\paginate(s){\n\\heading(level: 1){Title}\n}\n';
        const uses = '\\use(a, file: "a.litryn")\n\\use(b, file: "b.litryn")\n';
        for (const [name, doc, exit] of [
            ['libraries.litryn', uses + body, 0],
            ['document.litryn', uses + '\\style(for: \\heading, font-size: 20pt)\n' + body, 0],
            [
                'tie.litryn',
                '\\style(for: \\heading, font-size: 20pt)\n' +
                    '\\style(for: \\heading, font-size: 22pt)\n' +
                    body,
                3,
            ],
        ]) {
            const result = compile(await write(`for/${name}`, doc), '--check');
            assert.equal(result.status, exit, `${name}: ${result.stderr}`);
        }
        // An element's own `style:` names a library's style qualified, as `\\format` does.
        await write('for/lead.litryn', '\\style(lead, italic: true)\n');
        const own = (style) =>
            '\\use(house, file: "lead.litryn")\n' +
            `\\paginate(s){\n\\heading(style: ${style}){Title}\n}\n`;
        let result = compile(await write('for/qualified.litryn', own('house.lead')), '--check');
        assert.equal(result.status, 0, result.stderr);
        result = compile(await write('for/unqualified.litryn', own('lead')), '--check');
        assert.equal(result.status, 3);
        assert.match(result.stderr, /unqualified\.litryn:3:17: no style has this name/);
    }

    // Parity (LANGUAGE "Project-local libraries"): each text property, its values and its notes'
    // numbering in a library's style print exactly as the same style written in the document,
    // and a library's Lua names its own lines and colours unqualified.
    {
        const values =
            '\\let(rust: (c: 0%, m: 60%, y: 80%, k: 10%), ' +
            'gold: (spot: "Gold", fallback: (c: 0%, m: 20%, y: 90%, k: 0%)), ' +
            'rule: (paint: rust, width: 0.5pt, dash: [2pt, 1pt]), gap: 0.05em, ' +
            'card: (ink: gold, edge: rule), ' +
            'pen: (paint: gold, width: 0.3pt, join: bevel), sea: (c: 80%, m: 10%, y: 0%, k: 0%), ' +
            'tide: \\linear-gradient([rust, sea], angle: 0deg))\n';
        const text = '{Office 1/2 fi 0123 Text\\footnote{One} more\\footnote{Two}}';
        const pdf = async (name, source) => {
            const output = path.join(directory, `parity/${name}.pdf`);
            const result = compile(await write(`parity/${name}.litryn`, source), '-o', output);
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            return fs.readFile(output);
        };
        const properties = [
            'font-size: 14pt',
            'color: rust',
            'color: gold',
            'color: card.ink',
            'color: \\tint(rust, amount: 40%)',
            'underline: rule',
            'underline: (paint: gold, width: 1pt)',
            'overline: rust',
            'strike: true',
            'strike: card.edge',
            'caps: small',
            'digits: oldstyle',
            'digit-spacing: tabular',
            'kerning: none',
            'ligatures: false',
            'discretionary-ligatures: true',
            'fractions: true',
            'ordinals: true',
            'swash: true',
            'stylistic-sets: [1, 3]',
            'tracking: gap',
            'italic: true',
            'language: da',
            'text-stroke: rust',
            'text-stroke: (paint: gold, width: 0.6pt, join: round)',
            'text-stroke: (width: 0.4pt)',
            'text-stroke: pen',
            'text-stroke: card.ink',
            'text-stroke: pen, overprint: stroke',
            'overprint: fill',
            'overprint: none',
            'color: black, overprint: none',
            'color: tide',
            'color: \\radial-gradient([sea, rust])',
        ];
        for (const [i, property] of properties.entries()) {
            const style = `\\style(s, ${property})\n`;
            const own = await pdf(
                `own-${i}`,
                values + style + `\\paginate(t){\\block(s)${text}}\n`,
            );
            await write(`parity/styles/lib-${i}.litryn`, values + style);
            const used = await pdf(
                `used-${i}`,
                `\\use(h, file: "styles/lib-${i}.litryn")\n\\paginate(t){\\block(h.s)${text}}\n`,
            );
            assert.deepEqual(used, own, `a library's ${property} prints as the document's`);
        }
        const notes = '\\style(for: \\footnote, numbering: symbols, font-size: 8pt)\n';
        await write('parity/styles/notes.litryn', notes);
        assert.deepEqual(
            await pdf(
                'notes-used',
                `\\use(h, file: "styles/notes.litryn")\n\\paginate(t)${text}\n`,
            ),
            await pdf('notes-own', notes + `\\paginate(t)${text}\n`),
            "a library's for: \\footnote style numbers the document's notes",
        );
        const grid =
            '\\command(grid, returns: blocks){ return doc.table({stroke = "rule", fill = "rust", ' +
            'body = {doc.row({body = {"a", "b"}})}}) }\n' +
            "\\command(steps, returns: blocks){ return doc.list({kind = 'numbered', " +
            "body = {doc.item({body = 'x'})}}) }\n" +
            // A text colour by name reads the library's own colour too, and a text stroke its line.
            '\\command(tinted){ return doc.color({color = "rust", body = "c"}) }\n' +
            '\\command(stroked){ return doc.format({text_stroke = "pen", body = "s"}) }\n';
        await write('parity/styles/grid.litryn', values + grid);
        const evaluated = async (name, source) => {
            const output = path.join(directory, `parity/${name}.pdf`);
            const result = compile(
                await write(`parity/${name}.litryn`, source),
                '-o',
                output,
                '--evaluate',
            );
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            return fs.readFile(output);
        };
        assert.deepEqual(
            await evaluated(
                'grid-used',
                '\\use(h, file: "styles/grid.litryn")\n\\paginate(t){\\h.grid\n\n\\h.steps\n\nA \\h.tinted \\h.stroked}\n',
            ),
            await evaluated(
                'grid-own',
                values + grid + '\\paginate(t){\\grid\n\n\\steps\n\nA \\tinted \\stroked}\n',
            ),
            "a library's Lua names its own line and colour",
        );
        // Lua's constructors take what source's options take (LANGUAGE §9): a gradient's name
        // as a colour and overprint's words, each printing as the same text written in source.
        const painted =
            '\\command(tinted){ return doc.color({color = "tide", body = "Gradient words"}) }\n' +
            '\\command(over){ return doc.format({overprint = "both", color = "gold", ' +
            'body = "Printed over"}) }\n';
        assert.deepEqual(
            await evaluated(
                'painted-lua',
                values + painted + '\\paginate(t){A \\tinted, \\over.}\n',
            ),
            await evaluated(
                'painted-source',
                values +
                    painted +
                    '\\paginate(t){A \\format(color: tide){Gradient words}, ' +
                    '\\format(overprint: both, color: gold){Printed over}.}\n',
            ),
            "Lua's gradient colour and overprint print as source's",
        );
        // Lua's text_stroke takes what source's text-stroke takes: a line's or a colour's name, an
        // RGB colour, a record of paint, width and join merging by part over the stroke the text
        // inherits, and 'none'; each prints as the same text written in source.
        const strokes = [
            ['"pen"', 'pen'],
            ['"gold"', 'gold'],
            ['{r = 0, g = 0, b = 255}', '(r: 0, g: 0, b: 255)'],
            ['"#0000ff"', '#0000ff'],
            [
                '{paint = "gold", width = 0.6 * pt, join = "round"}',
                '(paint: gold, width: 0.6pt, join: round)',
            ],
            ['{width = 2 * pt}', '(width: 2pt)'],
            ['"none"', 'none'],
        ];
        for (const [i, [lua, own]] of strokes.entries()) {
            const command =
                `\\command(stroked){ return doc.format({text_stroke = ${lua}, ` +
                'overprint = "stroke", body = "Stroked"}) }\n';
            assert.deepEqual(
                await evaluated(
                    `stroke-lua-${i}`,
                    values +
                        command +
                        '\\paginate(t){A \\format(text-stroke: rust){b \\stroked c}}\n',
                ),
                await evaluated(
                    `stroke-source-${i}`,
                    values +
                        command +
                        '\\paginate(t){A \\format(text-stroke: rust){b ' +
                        `\\format(text-stroke: ${own}, overprint: stroke){Stroked} c}}\n`,
                ),
                `Lua's text_stroke = ${lua} prints as text-stroke: ${own}`,
            );
        }
        // A gradient in tints of one spot ink: the library's stop is its ink, found in the
        // document by its name, where another spot comes first.
        const blue = '\\let(blue: (spot: "Blue", fallback: (c: 100%, m: 0%, y: 0%, k: 0%)))\n';
        const shine = '\\style(s, color: \\linear-gradient([gold, white], angle: 0deg))\n';
        await write('parity/styles/shine.litryn', values + shine);
        assert.deepEqual(
            await pdf(
                'shine-used',
                blue +
                    '\\use(h, file: "styles/shine.litryn")\n\\paginate(t){\\format(color: blue){B} ' +
                    '\\format(h.s){Shine}}\n',
            ),
            await pdf(
                'shine-own',
                blue +
                    values +
                    shine +
                    '\\paginate(t){\\format(color: blue){B} \\format(s){Shine}}\n',
            ),
            "a library's spot gradient prints in the document's ink of that name",
        );
        // Gradient text's underline in its colour paints its gradient (LANGUAGE §5), from a
        // library's style or Lua as in the document: the library's PDF is the document's own.
        await write(
            'parity/styles/lined.litryn',
            values + '\\style(s, color: tide, underline: true)\n',
        );
        const lined = {};
        for (const [name, source] of [
            [
                'lined-own',
                values + '\\style(s, color: tide, underline: true)\n\\paginate(t){\\block(s){x}}\n',
            ],
            [
                'lined-used',
                '\\use(h, file: "styles/lined.litryn")\n\\paginate(t){\\block(h.s){x}}\n',
            ],
            [
                'lined-lua',
                values +
                    '\\command(g){ return doc.format({color = "tide", underline = true, body = "x"}) }\n' +
                    '\\paginate(t){\\g}\n',
            ],
        ]) {
            const output = path.join(directory, `parity/${name}.pdf`);
            const result = compile(
                await write(`parity/${name}.litryn`, source),
                '-o',
                output,
                '--evaluate',
            );
            assert.equal(result.status, 0, `${name}: ${result.stderr}`);
            lined[name] = await fs.readFile(output);
        }
        assert(
            lined['lined-used'].equals(lined['lined-own']),
            "a library's gradient text underlines as the document's own style",
        );
    }
    // A project path of any length (LANGUAGE "Limits"): a library and an included file named past
    // 256 bytes are read, a problem in that file names its path whole on the terminal and in
    // --json, and a project carries a library at such a path.
    {
        const deep = Array.from({ length: 40 }, (_, i) => `segment-${i % 10}/`).join('');
        const libraryPath = `styles/${deep}house.litryn`,
            chapterPath = `ch/${deep}one.litryn`;
        assert(libraryPath.length > 400 && chapterPath.length > 400);
        const style = Buffer.from('\\style(lead, italic: true)\n');
        await write(`deep/${libraryPath}`, style);
        await write(`deep/${chapterPath}`, '\\paginate(river){The weir.}\n');
        const main = await write(
            'deep/main.litryn',
            `\\use(house, file: "${libraryPath}")\n` +
                '\\paginate(opening){\\format(house.lead){Opening}}\n' +
                `\\include("${chapterPath}")\n`,
        );
        let result = compile(main, '--check', '--json');
        assert.equal(result.status, 0, result.stderr);
        await write(`deep/${chapterPath}`, '\\paginate(river){A}\n\\paginate(opening){B}\n');
        result = compile(main, '--check', '--json');
        assert.notEqual(result.status, 0);
        assert(
            // The input's directory as the system writes it, then the include's path as given.
            result.stderr.includes(
                `${path.join(directory, 'deep')}${path.sep}${chapterPath}:2:11:`,
            ),
            result.stderr,
        );
        assert.equal(JSON.parse(result.stdout).diagnostics[0].file, chapterPath);
        const carried = await writeProjectEntries({
            source: Buffer.from(storySource(`\\use(house, file: "${libraryPath}")\n\n`, 'Hi.')),
            profile,
            fonts,
            licenses: [license],
            libraries: [{ path: libraryPath, bytes: style }],
        });
        const reopened = await decodeProject(await encodeProject(carried));
        assert.equal(reopened.libraries[0].path, libraryPath);
        result = raw(await write('deep.litryn-project', await encodeProject(carried)), '--check');
        assert.equal(result.status, 0, result.stderr);
    }
} finally {
    await fs.rm(directory, { recursive: true, force: true });
}

function libraryFrame(library, bytes) {
    const name = Buffer.from(library);
    const head = Buffer.alloc(8);
    head.writeBigUInt64BE(BigInt(name.length));
    return Buffer.concat([head, name, bytes]);
}
