// `litryn lsp` as an editor meets it (PUBLISHING_SDK "Language server"): a process it speaks to over
// standard input and output, on files as they lie on the disk. What it says is wrong is what
// `litryn compile --check` says, which is asked here for every document.
// argv: litryn CLI.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { spawn, spawnSync } from 'node:child_process';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { LanguageClient } from './lsp_client.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const litryn = path.resolve(process.argv[2]);
const directory = temporaryDirectory('litryn-lsp-');
const uriOf = (at) => pathToFileURL(at).href;
const write = async (name, text) => {
    const at = path.join(directory, name);
    await fs.mkdir(path.dirname(at), { recursive: true });
    await fs.writeFile(at, text);
    return at;
};
/** Lists counted in bytes, as `litryn compile` counts its columns. */
const inBytes = (root) => ({
    rootUri: root && uriOf(root),
    capabilities: { general: { positionEncodings: ['utf-8'] } },
});

/** What `litryn compile --check` finds wrong with a document, by the path of each file: line,
 * column and what is said, in their order. It says a mistake in a header once for each page. */
async function checked(file, ...options) {
    let said = '';
    const run = spawn(litryn, ['compile', file, '--check', '--json', ...options]);
    run.stdout.on('data', (bytes) => (said += bytes));
    await new Promise((resolve) => run.on('close', resolve));
    const files = {};
    for (const one of JSON.parse(said).diagnostics) {
        if (one.line === undefined) continue; // How many there are.
        const at = one.file ? path.resolve(path.dirname(file), one.file) : path.resolve(file);
        const told = [one.line, one.column, one.message.replace(/^warning: /, '')];
        const list = (files[at] ??= []);
        if (!list.some((other) => JSON.stringify(other) === JSON.stringify(told))) list.push(told);
    }
    return files;
}
const placed = (list) =>
    list?.map((one) => [one.range.start.line + 1, one.range.start.character + 1, one.message]);
const sorted = (list) => JSON.stringify([...(list ?? [])].sort());

/** Waits until what is told of a file is `wanted`, in any order. */
async function tells(client, uri, wanted, what) {
    const told = () => client.lists.has(uri) && sorted(placed(client.lists.get(uri)));
    await client
        .until(what, () => (told() === sorted(wanted) ? true : undefined))
        .catch((error) => {
            assert.deepEqual(placed(client.lists.get(uri)), wanted, what);
            throw error;
        });
}

/** Runs `work` on each of `all`, four at a time. */
async function each(all, work) {
    let next = 0;
    const one = async () => {
        while (next < all.length) await work(all[next++]);
    };
    await Promise.all([one(), one(), one(), one()]);
}

// Every bundled example, opened as it lies there, a chapter or a library as part of the first
// document that names it. What only setting its lines finds is not told.
{
    const composed = [
        /^this paragraph sets lines beyond its tolerance/,
        /^this image prints at fewer than/,
        /^this text is in a language with no hyphenation patterns/,
        /^story .* blocks output: overset/,
    ];
    const files = (await fs.readdir('examples', { recursive: true }))
        .filter((name) => name.endsWith('.litryn'))
        .map((name) => path.resolve('examples', name))
        .sort();
    assert(files.length > 150, `${files.length} examples`);
    const texts = new Map();
    const holds = new Map(); // The document each file is part of.
    for (const file of files) {
        texts.set(file, await fs.readFile(file));
        for (const [, name] of texts
            .get(file)
            .toString()
            .matchAll(/"([^"\n]+\.litryn)"/g)) {
            const part = path.resolve(path.dirname(file), name);
            if (files.includes(part) && !holds.has(part)) holds.set(part, file);
        }
    }
    assert(holds.size >= 4, `${holds.size} files that are part of another`);
    // It is asked with leave to run Lua: the server runs none, and asks for no leave.
    const found = new Map();
    await each(files, async (file) => found.set(file, await checked(file, '--evaluate')));
    const client = new LanguageClient(litryn);
    await client.start(inBytes(path.resolve('examples')));
    for (const file of files) {
        const uri = uriOf(file);
        const wanted = (found.get(holds.get(file) ?? file)[file] ?? []).filter(
            ([, , said]) => !composed.some((one) => one.test(said)),
        );
        client.open(uri, texts.get(file));
        await tells(client, uri, wanted, file);
        client.close(uri);
    }
    assert.equal(await client.stop(), 0);
    console.log(`PASS lsp: ${files.length} examples, each told as litryn compile --check does`);
}

/** A text, on lines and in bytes, with the edits of an answer made. */
function edited(text, edits) {
    const bytes = Buffer.from(text);
    const at = ({ line, character }) => {
        let start = 0;
        for (; line; --line) start = bytes.indexOf('\n', start) + 1;
        return start + character;
    };
    let from = 0;
    const parts = [];
    for (const { range, newText } of edits) {
        parts.push(bytes.subarray(from, at(range.start)), Buffer.from(newText));
        from = at(range.end);
    }
    return Buffer.concat([...parts, bytes.subarray(from)]).toString();
}

// One mistake at a time, in every place that holds text, and the mistakes only evaluating a text
// finds: the one problem `litryn compile --check` prints, where it prints it, and none once the
// mistake is put right by an edit, or by any of the fixes offered for it. A mistake is written
// «wrong|right».
{
    const page = (body) =>
        `\\page(p, width: 4in, height: 4in, bleed: 0in){\\frame(f, x: 0in, y: 0in, width: 3in, height: 3in)${body}}`;
    const places = {
        'running text': '\\paginate(t){Words * go on.}',
        'a heading': '\\paginate(t){\\heading{Words *}}',
        'a footnote': '\\paginate(t){Words\\footnote{A note *.}.}',
        'an endnote': '\\paginate(t){Words\\endnote{A note *.}.\n\n\\endnotes}',
        'a table cell': '\\paginate(t){\\table{\\row{a | Words *}}}',
        'a list item': '\\paginate(t){\\list{\\item{Words *}}}',
        'a caption':
            '\\paginate(t){\\figure{\\rectangle(width: 1in, height: 1in)\\caption{Words *}}}',
        'a quotation': '\\paginate(t){\\quote{Words *}}',
        'a link': '\\paginate(t){\\link("https://litryn.example"){Words *}}',
        "a page's frame": page('{Words *}'),
        'a story': `\\story(s, through: [f]){Words *}\n${page('')}`,
        "an artwork's text": `\\artwork(a){\\frame(g, x: 0in, y: 0in, width: 3in, height: 3in){Words *}}\n\\page(p, width: 4in, height: 4in){\\a(x: 0in, y: 0in)}`,
        "a decoration's text":
            '\\artwork(a){\\frame(g, x: 1in, y: 0.2in, width: 3in, height: 0.5in){Words *}}\n\\paginate(t, decorations: [a]){Words.}',
        'a header': '\\paginate(t, header: {Words *}){Words.}',
        "a document's footer": '\\document(footer: {Words *})\n\\paginate(t){Words.}',
        'an included chapter': '\\paginate(t){Words * go on.}',
    };
    const mistakes = {
        2005: '\\«strng|strong»{x}',
        3018: '\\format(«colr|color»: black){x}',
        3035: '\\format(font-weight: «bold|700»){x}',
        3170: '\\format(«nosuch|quiet»){x}',
        3150: '\\(\\«alhpa|alpha»\\)',
        3380: 'a«\u0002\u0003|»b',
        3321: '\\«item|strong»{x}',
    };
    const alone = [
        [3035, '\\style(s, font-weight: «bold|700»)\n\\paginate(t){\\block(s){A}}'],
        [3035, '\\style(s, align: «centre|center»)\n\\paginate(t){\\block(s){A}}'],
        [3035, '\\document(align: «centre|center»)\n\\paginate(t){A}'],
        [3035, '\\paginate(t){\\block(align: «centre|center»){A}}'],
        [3035, '\\paginate(t){\\heading(align: «centre|center»){A}}'],
        [3035, '\\paginate(t){\\list(kind: «numbred|numbered»){\\item{A}}}'],
        [3035, '\\paginate(t){\\link("«page.html|https://litryn.example»"){A}}'],
        [3035, '\\paginate(t){\\color(«blck|black»){A}}'],
        [
            3170,
            '\\style(s, italic: true)\n\\paginate(t){\\table(style: s){\\row{a}}\\table(style: «t|s»){\\row{a}}}',
        ],
        [3302, '\\paginate(t){\\block(first-indent: «-10mm|0mm»){A}}'],
        [3321, '\\paginate(t){\\heading{\\«equation{x}|(x\\)»}}'],
        [
            3310,
            '\\artwork(c){\\line(to: (x: 1in, y: «0in|1in»), stroke: black)}\n\\paginate(t){\\figure{\\c}}',
        ],
        [3314, '\\paginate(t){\\list(«numbered|kind: numbered»){\\item{A}}}'],
        [3321, '\\paginate(t){A«\\document(size: a5)|»}'],
        [3321, '\\paginate(t){\\«strong|quote»{\\block{A}}}'],
        [3321, '\\paginate(t){\\«item|quote»{A}}'],
        [3345, '\\paginate(t){\\equation(numbering: arabic, align: «end|start»){x}}'],
        [3423, '\\paginate(t){\\table{\\row{a | b}\\row{c«|| d»}}}'],
        [3380, '\\paginate(t){\\(a«\u0002|»b\\)}'],
        [3380, '\\paginate(t){\\verb{a«\u0002|»b}}'],
        [5, '\\document(title: "a«\u0002|»b")\n\\paginate(t){A}'],
        [3430, '\\command(w, inputs: (n: 1), value: n * 2mm«, nosuch: 1|»)\n\\paginate(t){A}'],
    ];
    const cases = alone.map(([code, text]) => ({
        code: Number(code),
        text,
        where: `alone ${text}`,
    }));
    for (const [place, around] of Object.entries(places))
        for (const [code, mistake] of Object.entries(mistakes))
            cases.push({
                code: Number(code),
                text: `\\style(quiet, italic: true)\n\\paginate(q){\\format(quiet){q}}\n${around.replace('*', () => mistake)}`,
                where: place,
            });
    const written = (text, right) =>
        text.replace(/«([^|]*)\|(.*?)»/s, (_, a, b) => (right ? b : a));
    await each([...cases.entries()], async ([i, one]) => {
        const chapter = one.where === 'an included chapter';
        one.file = await write(`one/${i}/text.litryn`, written(one.text, false) + '\n');
        const main = chapter
            ? await write(`one/${i}/book.litryn`, '\\include("text.litryn")\n')
            : one.file;
        one.wanted = (await checked(main))[one.file];
        assert.equal(one.wanted?.length, 1, `${one.where} ${one.code}: ${sorted(one.wanted)}`);
    });
    const client = new LanguageClient(litryn);
    const start = inBytes(path.join(directory, 'one'));
    start.capabilities.textDocument = { codeAction: { codeActionLiteralSupport: {} } };
    assert.deepEqual((await client.start(start)).capabilities.codeActionProvider, {
        codeActionKinds: ['quickfix'],
    });
    const offered = {}; // How many fixes of each kind.
    for (const { code, text, where, file, wanted } of cases) {
        const uri = uriOf(file);
        const wrong = written(text, false) + '\n';
        let version = 1;
        client.open(uri, wrong);
        await tells(client, uri, wanted, where);
        const [problem] = client.lists.get(uri);
        assert.equal(problem.code, code, where);
        const fixes = await client.request('textDocument/codeAction', {
            textDocument: { uri },
            range: problem.range,
            context: { diagnostics: [problem] },
        });
        for (const { title, kind, diagnostics, edit } of fixes) {
            assert.deepEqual(diagnostics, [problem], where);
            assert.deepEqual(Object.keys(edit.changes), [uri], where);
            client.change(uri, ++version, edited(wrong, edit.changes[uri]));
            await tells(client, uri, [], `${where}: ${title}`);
            client.change(uri, ++version, wrong);
            await tells(client, uri, wanted, `${where} without: ${title}`);
            offered[kind] = (offered[kind] ?? 0) + 1;
        }
        client.change(uri, ++version, written(text, true) + '\n');
        await tells(client, uri, [], `${where}, put right`);
        client.close(uri);
    }
    assert.equal(await client.stop(), 0);
    const around = Object.keys(places).length;
    assert(offered['quickfix.rename'] >= 3 * around, JSON.stringify(offered));
    // Each command that is none or out of its place goes, but the equation, whose body would read
    // otherwise without it.
    const placed = alone.filter(([code, text]) => code === 3321 && !text.includes('equation'));
    assert.equal(offered['quickfix.remove-command'], 2 * around + placed.length);
    assert.equal(offered['quickfix.remove-option'], around);
    console.log(
        `PASS lsp: ${cases.length} documents of one mistake, each told and gone once put right, ` +
            `as by each of ${Object.values(offered).reduce((a, b) => a + b)} fixes`,
    );
}

// A book as it lies on the disk, one chapter of it open: what is wrong is told of the file it is in,
// and told again when a file changes, goes, comes back or cannot be read.
{
    const root = path.join(directory, 'A book, 2 ü');
    const book = await write('A book, 2 ü/book.litryn', '');
    const [one, two, picture] = ['parts/one.litryn', 'parts/two.litryn', 'pictures/a.png'].map(
        (name) => path.join(root, name),
    );
    const put = (file, text) => write(path.relative(directory, file), text);
    const tide = (id) => `\\paginate(two){\n\\heading(${id}){Tide}\n}\n`;
    const start =
        '\\document(size: a6)\n\\include("parts/one.litryn")\n\\include("parts/two.litryn")\n';
    await put(book, start);
    await put(one, '\\paginate(one){\n\\heading{Weir}\n\nSee \\ref(tide, show: title).\n}\n');
    await put(two, tide('tide'));

    const client = new LanguageClient(litryn);
    await client.start(inBytes(root));
    const changed = (...files) =>
        client.notify('workspace/didChangeWatchedFiles', {
            changes: files.map((file) => ({ uri: uriOf(file), type: 2 })),
        });
    /** Waits until every file is told of as `litryn compile --check` finds it on the disk. */
    const agrees = async (what, problems) => {
        const found = await checked(book);
        // A file that is not open is named by its path, whatever the client would write for it.
        const told = (file) =>
            [...client.lists]
                .filter(([uri]) => fileURLToPath(uri) === file)
                .flatMap(([, list]) => placed(list));
        const files = [book, one, two];
        assert.equal(
            Object.values(found).flat().length,
            problems,
            `${what}: ${JSON.stringify(found)}`,
        );
        await client
            .until(what, () =>
                client.lists.has(uriOf(one)) &&
                files.every((file) => sorted(told(file)) === sorted(found[file]))
                    ? true
                    : undefined,
            )
            .catch((error) => {
                for (const file of files) assert.deepEqual(told(file), found[file] ?? [], what);
                throw error;
            });
    };
    client.open(uriOf(one), await fs.readFile(one));
    await agrees('a chapter of a book', 0);
    await put(two, tide('ebb'));
    changed(two);
    await agrees('the other chapter changed on the disk', 1);
    await fs.rename(two, `${two}.away`);
    changed(two);
    await agrees('the other chapter gone', 2); // And what the first names in it.
    await fs.rename(`${two}.away`, two);
    await put(two, tide('tide'));
    changed(two);
    await agrees('the other chapter back', 0);

    // A picture that is not there, that no reader takes, and one that is a picture.
    await put(
        book,
        `${start}\\page(p, width: 2in, height: 2in){\\image("pictures/a.png", x: 0in, y: 0in, width: 1in)}\n`,
    );
    changed(book);
    await agrees('a picture that is not there', 1);
    await put(picture, 'no picture');
    changed(picture);
    await agrees('a file that is no picture', 1);
    await put(picture, await fs.readFile('examples/resources/river-brighter.png'));
    changed(picture);
    await agrees('a picture', 0);

    // Of the disk what a path can lead to is offered: no link, nothing hidden, no name a path
    // cannot spell; and of the other chapter its ids.
    for (const name of ['b c.png', '.c.png', 'notes.txt', 'more/d.jpg', 'no way/e.png'])
        await put(path.join(root, 'pictures', name), '');
    await fs.symlink(root, path.join(root, 'pictures', 'up'));
    await fs.symlink(picture, path.join(root, 'pictures', 'twin.png'));
    let version = 1;
    const offered = async (line) => {
        client.change(uriOf(one), ++version, `\\paginate(one){\n${line.replace('|', '')}\n}\n`);
        const { items } = await client.request('textDocument/completion', {
            textDocument: { uri: uriOf(one) },
            position: { line: 1, character: line.indexOf('|') },
        });
        return items.map((item) => item.label);
    };
    const image = (at) => offered(`\\figure{\\image("${at}|")}`);
    assert.deepEqual(await image('pictures/'), ['a.png', 'more/']);
    assert.deepEqual(await image('pictures/more/'), ['d.jpg']);
    assert.deepEqual(await image('pictures/up/'), []);
    assert.deepEqual(await image('../'), []);
    assert((await offered('See \\ref(|).')).includes('tide'));
    client.change(uriOf(one), ++version, await fs.readFile(one, 'utf8'));
    await agrees('a chapter as it was', 0);

    // The text the client has comes before the file's, under the name the client gives it.
    const spelled = uriOf(two).replace(',', '%2C').replace('%C3%BC', '%c3%bc');
    client.open(spelled, tide('ebb'));
    await client.until('an open chapter', () => client.lists.get(uriOf(one))?.length);
    assert.equal(client.lists.has(uriOf(two)), false, 'the file is told of by its own name');
    client.close(spelled);
    await client.until('a closed chapter', () => !client.lists.get(uriOf(one)).length || undefined);
    for (const uri of client.lists.keys())
        assert([book, one, two].includes(fileURLToPath(uri)), uri);
    assert.equal(await client.stop(), 0);
    assert.equal(client.errors, '');
    console.log('PASS lsp: a book on the disk, its files changed, gone, back and open');
}

// Ways to leave, and what is written on the command line.
{
    const client = new LanguageClient(litryn);
    await client.start();
    client.notify('exit');
    assert.equal(await client.ended, 1, 'it was told to exit before it was told to shut down');
    const cut = new LanguageClient(litryn);
    await cut.start();
    cut.child.stdin.end();
    assert.equal(await cut.ended, 1, 'its input ended');
    const run = (...args) => spawnSync(litryn, ['lsp', ...args], { encoding: 'utf8', input: '' });
    const help = run('--help');
    assert.equal(help.status, 0);
    assert.match(help.stdout, /^Usage: litryn lsp /);
    const wrong = run('--port', '9');
    assert.equal(wrong.status, 2);
    assert.match(wrong.stderr, /unknown option --port/);
    assert.equal(wrong.stdout, '', 'standard output is for messages');
    assert.match(spawnSync(litryn, ['--help'], { encoding: 'utf8' }).stdout, /litryn lsp/);
    console.log('PASS lsp: every way to leave, and its command line');
}
