// Explicit content ownership through every host, from one table of small documents: the
// root admits declarations only, decided without running anything; empty sources create
// nothing; `main` means nothing; receivers and placement behave as declared.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { OP } from '../apps/editor/host/protocol_constants.mjs';
import { createNativePublishing, nextCommand } from '../apps/publishing/native.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
import { pdfText } from './pdf_streams.mjs';

const [litryn, executable] = process.argv.slice(2).map((p) => path.resolve(p));
const fontDir = path.resolve('dependencies/fonts/tinos');
const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.join(fontDir, `Tinos-${f}.ttf`),
);
// The build's own maths face, which `litryn compile` uses by default: the session is given it too.
const mathFont = path.resolve('dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf');
const directory = temporaryDirectory('litryn-ownership-');
const number = (n) => {
    const b = Buffer.alloc(8);
    b.writeBigUInt64BE(BigInt(n));
    return b;
};
let inputs = 0;
const inputFile = async (source) => {
    const input = path.join(directory, `input-${inputs++}.litryn`);
    await fs.writeFile(input, source);
    return input;
};
const compile = async (source, ...extra) =>
    spawnSync(litryn, ['compile', await inputFile(source), '--font-dir', fontDir, ...extra], {
        encoding: 'utf8',
    });
const outputFile = (name) => path.join(directory, name);
async function session(source, use) {
    const worker = new EditorWorker(executable, ['Tinos', ...faces, mathFont]);
    try {
        const bytes = Buffer.from(source);
        let r = await worker.request(OP.open, 1, 0, 0, bytes);
        assert.equal(r.status, 0, 'Open accepts any UTF-8 source');
        assert.equal(r.steps, 0, 'Open records nothing');
        return await use(worker);
    } finally {
        worker.close();
    }
}
const prepared = async (worker) => {
    let r = await worker.request(8, 1, 1, 1);
    assert.equal(r.status, 0);
    r = await worker.request(6, 1, 0, 1);
    return r;
};
const factsOf = async (worker, r) => {
    const facts = await worker.request(44, 1, 0, 1, number(r.publication));
    assert.equal(facts.status, 0);
    return facts.facts;
};
const pagesIn = (factsBase64) => {
    const b = Buffer.from(factsBase64, 'base64');
    assert.equal(b.subarray(0, 6).toString(), 'LTF1LE');
    return Number(b.readBigUInt64LE(8));
};
const story = (id, text) => `\\paginate(${id}){${text}}\n`;

// 1. Root admission: located, from the nodes alone, with no execution and exact bytes.
const hint = 'put it in \\paginate{...}';
const belongs = "such as `\\paginate`, not at the file's root";
const refusals = [
    { source: 'Hello\n', code: 3005, at: 0, where: '1:1', text: hint },
    { source: '\n\nHello\n', code: 3005, at: 2, where: '3:1', text: hint },
    { source: '{Hello}\n', code: 3006, at: 0, where: '1:1', text: hint },
    { source: '\\registered{x}\n', code: 3007, at: 0, where: '1:1', text: 'did not run' },
    { source: '\\heading(level:1){T}\n', code: 3321, at: 0, where: '1:1', text: belongs },
    { source: '\\blankline\n', code: 3321, at: 0, where: '1:1', text: belongs },
    { source: '\\strong{T}\n', code: 3321, at: 0, where: '1:1', text: belongs },
    { source: '\\frame{T}\n', code: 3321, at: 0, where: '1:1', text: 'belongs on a page' },
    {
        source: '\\page(a,width:1in,height:1in)\n\nProse\n',
        code: 3005,
        at: 'Prose',
        where: '3:1',
        text: hint,
    },
    {
        source: '\\paginate(s){A}\n\nStray\n',
        code: 3005,
        at: 'Stray',
        where: '3:1',
        text: hint,
    },
    { source: '\\lua{}\n\\lua{}\n', code: 3008, at: 7, where: '2:1', text: 'one root \\lua' },
    {
        // The setup and the call would both report if they ran. The root call refuses first.
        source: "\\lua{error('setup ran')}\n\\boom\n",
        code: 3007,
        at: '\\boom',
        where: '2:1',
        text: 'did not run',
    },
];
for (const { source, code, at, where, text } of refusals) {
    const refused = await compile(source, '--check', '--evaluate');
    assert.equal(refused.status, 3, `${source}: ${refused.stderr}`);
    assert(refused.stderr.includes(`:${where}: `), refused.stderr);
    assert(refused.stderr.includes(text), refused.stderr);
    assert(!refused.stderr.includes('ran'), refused.stderr);
    await session(source, async (worker) => {
        const r = await prepared(worker);
        const problem = r.problems.find((p) => p.code === code);
        assert(problem, `${source}: ${JSON.stringify(r.problems)}`);
        assert.equal(problem.from, typeof at === 'string' ? source.indexOf(at) : at);
        assert(problem.to > problem.from, 'the refusal covers the unowned bytes');
        assert.equal(r.source, Buffer.from(source).toString('base64'), 'exact bytes kept');
        assert.equal(r.steps, 0, 'no source change, no history');
        // Left out: what is written composes, and the problem makes no story or page of its own.
        const graph = await worker.request(24, 1, 0, 1);
        const written = (name) => source.split(`\\${name}(`).length - 1;
        assert.equal(graph.publishing.stories.length, written('paginate'), 'no hidden story');
        assert.equal(
            graph.publishing.pages.length,
            written('paginate') + written('page'),
            'no hidden page',
        );
    });
}
console.log('PASS root text, Content and calls are problems where they stand, with nothing run');

// 2. Empty sources: no story, page or frame, and output needing pages says so.
for (const source of [
    '',
    ' \n\n',
    '\ufeff',
    '-- a comment\n',
    '\\style(basic,font-size:9pt)\n\\document(style:basic)\n',
]) {
    const checked = await compile(source, '--check', '--json');
    assert.equal(checked.status, 0, checked.stderr);
    const facts = outputFile('empty.ltf');
    assert.equal((await compile(source, '-o', facts)).status, 0);
    assert.equal(pagesIn((await fs.readFile(facts)).toString('base64')), 0, 'facts: zero pages');
    for (const name of ['empty.pdf', 'empty.svg']) {
        const output = outputFile(name);
        const refused = await compile(source, '-o', output);
        assert.equal(refused.status, 8, refused.stderr);
        assert(refused.stderr.includes('no pages'), refused.stderr);
        await assert.rejects(fs.access(output), 'no blank page is fabricated');
    }
    await session(source, async (worker) => {
        const r = await prepared(worker);
        assert.equal(r.renderStatus, 0);
        assert.equal(r.source, Buffer.from(source).toString('base64'));
        assert.equal(r.steps, 0);
        const token = number(r.publication);
        const graph = await worker.request(24, 1, 0, 1);
        for (const list of ['pages', 'stories', 'frames', 'flows'])
            assert.equal(graph.publishing[list].length, 0, list);
        const preflight = await worker.request(45, 1, 0, 1, token);
        assert.equal(preflight.status, 0);
        assert.equal(preflight.preflight.pages, 0);
        assert.notEqual(
            (await worker.request(46, 1, 0, 1, Buffer.concat([token, number(0)]))).status,
            0,
            'proof refuses',
        );
        assert.equal(pagesIn(await factsOf(worker, r)), 0);
    });
}
console.log('PASS empty sources create nothing, and paged output reports no pages');

// 3. Ordinary names: a consistent rename changes only the name.
const named = (id) =>
    `\\style(basic,font-size:11pt)
\\document(style:basic)\n\\page(cover,width:6in,height:9in){\n` +
    `  \\frame(side-frame,x:1in,y:1in,width:3in,height:1in)\n}\n` +
    story(id, 'One.\n\nTwo \\strong{three}.') +
    `\\story(side-${id},through:[side-frame]){Side.}\n`;
const outputs = {};
for (const id of ['main', 'memo', 'body', 'text']) {
    const pdf = outputFile(`${id}.pdf`);
    const done = await compile(named(id), '-o', pdf);
    assert.equal(done.status, 0, done.stderr);
    outputs[id] = (await fs.readFile(pdf)).toString('base64');
}
assert.equal(outputs.main, outputs.memo);
assert.equal(outputs.main, outputs.body);
assert.equal(outputs.main, outputs.text);
{
    // main keeps no reserved form: it may name a paginate, and be absent.
    const other = '\\paginate(main){A}\n';
    assert.equal((await compile(other, '--check')).status, 0);
    const missing = await compile('\\story(s,through:[main]){A}\n', '--check');
    assert.equal(missing.status, 3, 'undeclared, like any other name: it stands in');
    assert.match(missing.stderr, /no frame has this id/);
    // Other declarations neither create nor place a story.
    const unplaced = await compile(
        '\\page(p,width:2in,height:2in)\n\\story(main,through:[]){A}\n',
        '--check',
    );
    assert.equal(unplaced.status, 7, unplaced.stderr);
    assert.match(unplaced.stderr, /story main blocks output:.*unplaced/);
}
console.log('PASS main is an ordinary name: renames compose to identical bytes');

// 4. Explicit receivers: same facts on every host; no placement, no geometry; owned
// anonymous Content works; lazy Content stays unevaluated.
const receivers = {
    flow: story('s', 'Flowing text.'),
    fixed:
        '\\page(p,width:4in,height:4in){\n' +
        '  \\frame(f,x:1in,y:1in,width:2in,height:2in)\n' +
        '}\n' +
        '\\story(s,through:[f]){Fixed text.}\n' +
        '\n',
    owned:
        '\\page(p,width:4in,height:4in){\n' +
        '  \\frame(f,x:1in,y:1in,width:2in,height:2in)\n' +
        '}\n' +
        '\\story(s,through:[f]){\\heading(level:1){T}\n' +
        '\n' +
        '\\list{\\item{One}}\n' +
        '\n' +
        'A \\strong{b} \\format(font-weight:700){c}.}\n' +
        '\n' +
        '\\artwork(folio){\\frame(n,x:0in,y:3in,width:1in,height:1in){\\page-number}}\n' +
        '\\page(q,width:4in,height:4in,decorations:[folio])\n',
    lazy:
        "\\command(skip, takes: inline){ return doc.text('kept') }\n" +
        story('s', '\\skip{\\never-registered{not evaluated}}'),
};
const sdk = process.env.LITRYN_EDITOR_ASSETS
    ? await createNativePublishing({
          worker: executable,
          assets: process.env.LITRYN_EDITOR_ASSETS,
          fonts: faces,
          mathFont,
      })
    : null;
try {
    for (const [name, source] of Object.entries(receivers)) {
        const file = outputFile(`${name}.ltf`);
        const done = await compile(source, '--evaluate', '-o', file);
        assert.equal(done.status, 0, `${name}: ${done.stderr}`);
        const cli = (await fs.readFile(file)).toString('base64');
        const hosted = await session(source, async (worker) => {
            const r = await prepared(worker);
            assert.equal(r.renderStatus, 0, name);
            return factsOf(worker, r);
        });
        assert.equal(hosted, cli, `${name}: session facts equal compile facts`);
        if (sdk) {
            let s = await sdk.snapshot();
            s = await sdk.openSource(nextCommand(s), Buffer.from(source));
            s = await sdk.mutate(nextCommand(s), { kind: 'trust' });
            const token = { document: s.document, revision: s.revision };
            s = await sdk.compose(token);
            const facts = await sdk.facts(
                { document: s.document, revision: s.revision },
                s.layout.publication.publication,
            );
            assert.equal(
                facts.bytes.toString('base64'),
                cli,
                `${name}: SDK facts equal compile facts`,
            );
        }
    }
} finally {
    sdk?.close();
}
{
    const quiet = '\\story(quiet,through:[]){Words.}\n';
    const facts = outputFile('quiet.ltf');
    const unplaced = await compile(quiet, '-o', facts);
    assert.equal(unplaced.status, 7);
    assert.match(unplaced.stderr, /quiet blocks output:.*unplaced/);
    await session(quiet, async (worker) => {
        const r = await prepared(worker);
        assert.equal(r.renderStatus, 0);
        const graph = await worker.request(24, 1, 0, 1);
        assert.equal(graph.publishing.pages.length, 0);
        assert.equal(graph.publishing.frames.length, 0);
        assert.equal(graph.publishing.stories[0].firstFrame, null);
    });
}
console.log('PASS explicit receivers agree across hosts; unplaced stories create no geometry');

// 6. Placement: fixed capacity oversets, a flow grows and shrinks without source, two flows
// keep their own stories and a story without its last placement keeps its text.
const para = (n) =>
    Array.from(
        { length: n },
        (_, i) => `Paragraph ${i} grows a story across generated pages.`,
    ).join('\n\n');
const pdfPages = (pdf) => (pdfText(pdf).match(/\/Type\s*\/Page\b/g) ?? []).length;
const composed = async (source) => {
    const pdf = outputFile('placement.pdf');
    const done = await compile(source, '-o', pdf);
    assert.equal(done.status, 0, done.stderr);
    return pdfPages(await fs.readFile(pdf));
};
{
    const overset = await compile(
        '\\page(p,width:3in,height:3in){\n' +
            '  \\frame(f,x:0.5in,y:0.5in,width:2in,height:2in)\n}\n' +
            `\\story(s,through:[f]){${para(40)}}\n`,
        '--check',
    );
    assert.equal(overset.status, 7);
    assert.match(overset.stderr, /story s blocks output:.*overset/);
    const small = await composed(story('s', para(3)));
    const large = await composed(story('s', para(120)));
    assert.equal(small, 1);
    assert(large > 2, `${large} pages`);
    // A paginate with empty text derives one page, whatever its name.
    for (const id of ['main', 'any']) assert.equal(await composed(story(id, '')), 1);
    // Two paginates coexist, in declaration order, each with its own text and count.
    const two = await composed(story('a', para(120)) + story('b', 'Short.'));
    assert.equal(two, large + 1);
    // Deleting the last placement leaves the text authored, reported, and nowhere else.
    const placed =
        '\\page(p,width:3in,height:3in){\n' +
        '  \\frame(f,x:0.5in,y:0.5in,width:2in,height:2in)\n' +
        '}\n' +
        '\\story(s,through:[f]){Kept words.}\n' +
        '\n';
    assert.equal((await compile(placed, '--check')).status, 0);
    const gone = placed.replace(/\\frame.*\n/, '').replace('through:[f]', 'through:[]');
    const kept = await compile(gone, '--check');
    assert.equal(kept.status, 7);
    assert.match(kept.stderr, /story s blocks output:.*unplaced/);
    await session(gone, async (worker) => {
        const r = await prepared(worker);
        assert.equal(Buffer.from(r.source, 'base64').toString(), gone);
    });
}
console.log('PASS placement: overset, growth, shrink, two flows and a retained unplaced story');
await fs.rm(directory, { recursive: true, force: true });
