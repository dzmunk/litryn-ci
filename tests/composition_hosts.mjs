// The standalone command and the interactive session are one publication route:
// the same source and resources give byte-identical canonical facts and proofs,
// and the same blocking documents refuse in both.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { OP } from '../apps/editor/host/protocol_constants.mjs';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { fixtures } from './editor_prose_fixtures.mjs';
import { storySource } from './story_fixture.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
const [litryn, executable] = process.argv.slice(2).map((p) => path.resolve(p));
const fontDir = path.resolve('dependencies/fonts/tinos');
const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
    path.join(fontDir, `Tinos-${f}.ttf`),
);
// The build's own maths face, which `litryn compile` uses by default: the session is given it too.
const mathFont = path.resolve('dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf');
const number = (n) => {
    const b = Buffer.alloc(8);
    b.writeBigUInt64BE(BigInt(n));
    return b;
};
const directory = temporaryDirectory('litryn-composition-hosts-');
const compile = (input, ...extra) =>
    spawnSync(litryn, ['compile', input, '--font-dir', fontDir, '--evaluate', '--json', ...extra], {
        encoding: 'utf8',
    });
// Exit status separates a refusal from a passing document; the session must agree.
async function session(source, files) {
    const worker = new EditorWorker(executable, ['Tinos', ...faces, mathFont]);
    try {
        let r = await worker.request(OP.open, 1, 0, 0, source);
        assert.equal(r.status, 0);
        // The project's files, at the paths its images name.
        for (const { path: p, bytes } of files) {
            const name = Buffer.from(p);
            r = await worker.request(
                OP.library_supply,
                1,
                0,
                1,
                Buffer.concat([number(name.length), name, bytes]),
            );
            assert.equal(r.status, 0);
        }
        r = await worker.request(8, 1, 1, 1);
        assert.equal(r.status, 0);
        r = await worker.request(6, 1, 0, 1);
        assert.equal(r.source, source.toString('base64'));
        if (r.renderStatus) return { renderStatus: r.renderStatus, usage: r.usage };
        const token = number(r.publication),
            facts = await worker.request(44, 1, 0, 1, token),
            preflight = await worker.request(45, 1, 0, 1, token),
            // Each export's last word: 0, a document with problems is refused.
            proof = await worker.request(46, 1, 0, 1, Buffer.concat([token, number(0)]));
        assert.equal(facts.status, 0);
        assert.equal(preflight.status, 0);
        const svg = await worker.request(47, 1, 0, 1, Buffer.concat([token, number(0), number(0)]));
        return {
            renderStatus: 0,
            facts: facts.facts,
            proof: proof.status ? null : proof.proof,
            svg: svg.status ? null : svg.proof,
            blocked: preflight.preflight?.blocked,
        };
    } finally {
        worker.close();
    }
}
// Relative to the example's own directory, as `litryn compile` reads it.
const river = 'resources/river.png';
try {
    const inputs = [
        'typography',
        'hyphenation',
        'danish',
        'microspacing',
        'optical',
        'authority',
        'fit-comparison',
        'book',
        'prose-100',
    ].map((name) => ({
        name,
        input: `examples/editor-${name}.litryn`,
    }));
    inputs.push(
        { name: 'field-notes', input: 'examples/field-notes.litryn', files: [river] },
        { name: 'continuation', input: 'examples/continuation.litryn' },
        { name: 'bell-street', input: 'examples/bell-street.litryn' },
        { name: 'decorations', input: 'examples/decorations.litryn' },
        { name: 'explicit-blank', input: 'examples/publishing-blank.litryn' },
        { name: 'unequal-stories', input: 'examples/publishing-stories.litryn' },
    );
    const write = async (name, bytes) => {
        const input = path.join(directory, name + '.litryn');
        await fs.writeFile(input, bytes);
        inputs.push({ name, input });
    };
    await write('blank-starter', await fs.readFile('examples/starters/blank.litryn'));
    await write(
        'story-prose',
        storySource('', 'A document that is only prose.\n\nIt has two paragraphs.'),
    );
    await write('empty', '');
    // A word wider than its column runs past it, and text longer than its frame is overset: the
    // first is written, with a warning, and the second blocks output.
    await write(
        'overfull-word',
        storySource(
            '\\style(basic, align: justify, hyphenate: false)\n\\document(style: basic)\n',
            `A ${'overfull'.repeat(16)} word.`,
        ),
    );
    await write(
        'overset',
        '\\page(p, width: 3in, height: 3in){\\frame(f, x: 0in, y: 0in, width: 2in, height: 0.5in)}\n' +
            `\\story(s, through: [f]){${'word '.repeat(100)}}\n`,
    );
    inputs.at(-1).exit = 7;
    // The formatting-leaf stress body composes to the same bytes in both hosts.
    await write(
        'formatting-leaves',
        fixtures().find((row) => row.name === 'formatting-leaves').source,
    );
    for (const row of fixtures().filter(
        (r) => r.name.includes('prose-100') && r.name !== 'repeated-prose-100',
    ))
        await write(row.name, row.source);
    let compared = 0;
    for (const { name, input, files = [], exit = 0 } of inputs) {
        const source = await fs.readFile(input);
        const supplied = await Promise.all(
            files.map(async (p) => ({
                path: p,
                bytes: await fs.readFile(path.join(path.dirname(input), p)),
            })),
        );
        const remote = await session(source, supplied);
        const facts = path.join(directory, name + '.ltf');
        const compiled = compile(input, '-o', facts);
        assert.equal(compiled.status, exit, `${name}: ${compiled.stderr}`);
        if (exit === 7) {
            // Preflight blocks in both: composed by the session, refused as proof.
            assert.equal(remote.renderStatus, 0, name);
            assert(remote.blocked > 0, `${name}: the session preflight also blocks`);
            assert.equal(remote.proof, null, `${name}: the session also refuses proof`);
            continue;
        }
        if (exit) {
            assert(remote.renderStatus, `${name}: the session also refuses`);
            continue;
        }
        const report = JSON.parse(compiled.stdout);
        if (name === 'empty') {
            // Empty source has no pages: compile says so and neither host invents a proof.
            assert.equal(report.pages, 0, 'empty source has no pages');
            const refused = path.join(directory, name + '.pdf');
            assert.equal(compile(input, '-o', refused).status, 8, name);
            assert.equal(remote.proof ?? null, null, `${name}: the session also has no proof`);
            assert.equal(remote.svg ?? null, null, `${name}: the session also has no page SVG`);
            assert.deepEqual(await fs.readFile(input), source, `${name}: input unchanged`);
            ++compared;
            continue;
        }
        assert.equal(remote.renderStatus, 0, name);
        assert.equal(
            (await fs.readFile(facts)).toString('base64'),
            remote.facts,
            `${name}: canonical facts`,
        );
        const pdf = path.join(directory, name + '.pdf');
        assert.equal(compile(input, '-o', pdf).status, 0, name);
        assert.equal(
            (await fs.readFile(pdf)).toString('base64'),
            remote.proof,
            `${name}: PDF proof`,
        );
        if (report.pages === 1) {
            const svg = path.join(directory, name + '.svg');
            assert.equal(compile(input, '-o', svg).status, 0, name);
            assert.equal(
                (await fs.readFile(svg)).toString('base64'),
                remote.svg,
                `${name}: standalone SVG`,
            );
        }
        assert.deepEqual(await fs.readFile(input), source, `${name}: input unchanged`);
        console.log(JSON.stringify({ example: name, pages: report.pages, exact: true }));
        ++compared;
    }
    assert.equal(compared, inputs.filter((row) => !row.exit).length);
} finally {
    await fs.rm(directory, { recursive: true, force: true });
}
