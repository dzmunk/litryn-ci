// Each authoring operation of the checked batch format through tools/publish.mjs:
// real planners, exact source results, and the batch's own refusal reporting.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { temporaryDirectory } from './temporary_directory.mjs';

const worker = path.resolve(process.argv[2]),
    assets = process.env.LITRYN_EDITOR_ASSETS;
const root = temporaryDirectory('litryn-batch-');
const exact = (numerator, denominator = 1) => ({
    numerator: String(numerator),
    denominator: String(denominator),
});
const signed = (numerator, denominator = 1) => ({
    ...exact(numerator, denominator),
    negative: false,
});
const box = {
    x: exact(1),
    y: exact(5),
    width: exact(4),
    height: exact(1),
    'inset-top': exact(0),
    'inset-right': exact(0),
    'inset-bottom': exact(0),
    'inset-left': exact(0),
    gutter: exact(0),
};
const source =
    '\\style(basic,font-family:"Tinos",font-size:11pt)\n\\document(style:basic)\n' +
    '\\page(a,width:6in,height:9in){\n' +
    '  \\frame(f,x:1in,y:1in,width:4in,height:1in)\n' +
    '  \\frame(g,x:1in,y:3in,width:4in,height:1in)\n' +
    '}\n' +
    '\\page(b,width:6in,height:9in){\n' +
    '  \\frame(h,x:1in,y:1in,width:4in,height:1in)\n' +
    '}\n' +
    '\\style(loud,font-size:13pt,composer:line)\n' +
    '\\story(s,through:[f,g]){Short text in a frame.}\n' +
    '\n' +
    '\n' +
    '\\story(t,through:[h]){Second story.}\n' +
    '\n';
let counter = 0;
// Runs one batch from `input`, with revisions predicted by committed commands.
async function run(input, commands, { committed = commands.length, status = 0 } = {}) {
    const directory = path.join(root, String(++counter));
    await fs.mkdir(directory);
    const file = path.join(directory, 'input.litryn'),
        batch = path.join(directory, 'batch.json');
    await fs.writeFile(file, input);
    await fs.writeFile(
        batch,
        JSON.stringify({
            version: 1,
            commands: commands.map((command, i) => ({
                expected:
                    command.kind === 'reveal'
                        ? { document: '2', revision: '1' }
                        : {
                              document: '2',
                              revision: String(1 + Math.min(i, committed)),
                              sequence: String(2 + i),
                          },
                command,
            })),
        }),
    );
    const done = spawnSync(
        process.execPath,
        [
            'tools/publish.mjs',
            '--worker',
            worker,
            '--assets',
            assets,
            '--fonts',
            'dependencies/fonts/tinos',
            '--input',
            file,
            '--output',
            path.join(directory, 'out'),
            '--evaluate',
            '--batch',
            batch,
        ],
        { encoding: 'utf8', timeout: 120000 },
    );
    assert(done.stdout, done.stderr);
    if (!status) assert.equal(done.status, 0, done.stderr + done.stdout);
    return {
        result: JSON.parse(await fs.readFile(path.join(directory, 'out', 'result.json'), 'utf8')),
        output: await fs.readFile(path.join(directory, 'out', 'source.litryn'), 'utf8'),
    };
}
const replaced = (from, to) => {
    assert(source.includes(from));
    return source.replace(from, to);
};
try {
    // Creation through the native namer and the exact properties route.
    let { output, result } = await run(source, [
        { kind: 'frame-create', pageId: 'b', story: '', after: '', values: box, columns: 1 },
        { kind: 'page-create', pageId: 'a' },
    ]);
    assert(output.includes('\\story(story1, through: frame1){}'), output);
    assert(
        output.includes(
            '\\frame(h,x:1in,y:1in,width:4in,height:1in)\n' + '  \\frame(\n    frame1,\n',
        ),
        output,
    );
    // A new page's paper is in the unit of the page it is added beside.
    assert(output.includes('\\page(width: 6in, height: 9in)'), output);
    assert.equal(result.history.steps, 2);
    ({ output, result } = await run(source, [
        {
            kind: 'frame-create',
            frame: 'lead',
            pageId: 'b',
            story: '',
            after: '',
            values: box,
            columns: 1,
        },
    ]));
    assert(output.includes('\\story(story1, through: lead){}'), output);
    assert.equal(result.history.steps, 1);
    // Move and resize change exactly the owned values.
    ({ output } = await run(source, [
        { kind: 'frame-geometry', frame: 'f', values: { x: exact(2), height: exact(3, 2) } },
    ]));
    assert.equal(
        output,
        replaced(
            'x:1in,y:1in,width:4in,height:1in)\n  \\frame(g',
            'x:2in,y:1in,width:4in,height:1.5in)\n  \\frame(g',
        ),
    );
    // Duplicate is a create with copied values and a new ID; delete keeps the story.
    ({ output } = await run(source, [
        {
            kind: 'frame-create',
            frame: 'copy',
            pageId: 'b',
            story: 's',
            after: 'g',
            values: box,
            columns: 1,
        },
        { kind: 'page-tree', action: 'delete', ids: ['f'] },
    ]));
    assert(
        output.includes(
            '\\frame(h,x:1in,y:1in,width:4in,height:1in)\n' + '  \\frame(\n    copy,\n',
        ),
        output,
    );
    assert(!output.includes('\\frame(f,'));
    assert(output.includes('\\story(s,through:[g,copy]){Short text in a frame.}'), output);
    // Threading rewrites only the story's list.
    ({ output } = await run(source, [{ kind: 'frame-thread', story: 's', order: ['g', 'f'] }]));
    assert.equal(output, replaced('through:[f,g]', 'through:[g,f]'));
    // Page ordering moves records and keeps every byte of them.
    ({ output } = await run(source, [{ kind: 'page-order', order: ['b', 'a'] }]));
    assert(
        output.indexOf('\\page(b,width:6in,height:9in)') <
            output.indexOf('\\page(a,width:6in,height:9in)'),
    );
    // Style application, on one story and back to document defaults.
    ({ output } = await run(source, [{ kind: 'story-style', story: 's', style: 'loud' }]));
    assert(
        output.includes('\\story(s,text-style:loud,through:[f,g]){Short text in a frame.}'),
        output,
    );
    ({ output } = await run(
        source.replace('\\story(s,through:', '\\story(s,text-style:loud,through:'),
        [{ kind: 'story-style', story: 's', style: '' }],
    ));
    assert(output.includes('\\story(s,through:[f,g]){Short text in a frame.}'), output);
    // Graphic and image placement, with the resource supplied in the same command.
    ({ output } = await run(source, [
        {
            kind: 'graphic-edit',
            operation: 'create',
            graphicId: '',
            pageId: 'a',
            shape: 'rectangle',
            lengths: [signed(1), signed(6), signed(4), signed(1), signed(0)],
            rgb: [0, 0, 0],
        },
        // A drawn shape has no id: it is node 2, after page a's two frames.
        { kind: 'page-tree', action: 'delete', ids: ['#2'] },
    ]));
    assert.equal(output, source);
    const png = await fs.readFile('examples/resources/gradient.png');
    ({ output } = await run(source, [
        {
            kind: 'image-edit',
            operation: 'create',
            imageId: '',
            pageId: 'b',
            digest: '27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019',
            lengths: [exact(1), exact(4), exact(2), null],
            png: png.toString('base64'),
        },
        // Fit it to the box it fills: a new group wraps it, and nothing moves. An image has no
        // id: it is node 3, after the three frames.
        { kind: 'image-edit', operation: 'fit', imageId: '#3', fit: 'contain' },
    ]));
    assert(
        output.includes(
            '"images/27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019.png"',
        ) && !/\\image\([^)]*id:/.test(output),
        output,
    );
    assert.match(
        output,
        /\\group\([^)]*fit: contain[^)]*\)\{\s*\\image\(\s*"images\/27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019\.png"/,
    );
    // Fit and Extend, including a refusal that keeps earlier committed commands.
    const long = 'A steady line of ordinary text for the frame. '.repeat(30).trim();
    const overset =
        '\\style(basic,font-family:"Tinos",font-size:11pt)\n\\document(style:basic)\n' +
        '\\page(a,width:6in,height:9in){\n' +
        '  \\frame(f,x:1in,y:1in,width:4in,height:1in)\n' +
        '}\n' +
        `\\story(s,through:[f]){\\block(composer:line){${long}}}\n`;
    // A shared value through the SDK: a move refuses, by its reason; changing it is one command.
    const related =
        '\\let(gap:1in)\n\\story(s,through:[f]){Words.}\n' +
        '\\page(p,width:6in,height:9in){\\frame(f,x:gap,y:1in,width:4in,height:2in)}\n';
    ({ output } = await run(related, [{ kind: 'value-set', value: 'gap', expression: '1.5in' }]));
    assert.match(output, /\\let\(gap:1\.5in\)/);
    ({ output, result } = await run(
        related,
        [
            {
                kind: 'frame-geometry',
                frame: 'f',
                values: { x: { numerator: '2', denominator: '1' } },
            },
        ],
        { committed: 0, status: 1 },
    ));
    assert.equal(output, related);
    assert.match(result.automation.failure, /relationship/);
    ({ output, result } = await run(overset, [{ kind: 'frame-fit', frame: 'f', action: 'fit' }]));
    assert.match(output, /x:1in,y:1in,width:4in,height:[0-9.]+in\)/);
    assert.deepEqual(result.preflight.flags, [0]);
    assert.equal(result.automation.results[0].fit.outcome, 'ready');
    ({ output, result } = await run(overset, [
        { kind: 'frame-fit', frame: 'f', action: 'extend' },
    ]));
    assert(output.includes('\\page(width: 6in, height: 9in)'), output);
    assert.deepEqual(result.preflight.flags, [0]);
    ({ output, result } = await run(
        overset,
        [{ kind: 'frame-fit', frame: 'absent', action: 'fit' }],
        { committed: 0, status: 1 },
    ));
    assert.equal(output, overset);
    assert.match(result.automation.failure, /no-frame/);
    // Reveal proves a real source range against the composed publication.
    ({ result } = await run(source, [
        {
            kind: 'reveal',
            from: source.indexOf('Short text'),
            to: source.indexOf('Short text') + 5,
        },
    ]));
    assert.equal(result.automation.failure, null);
    assert.equal(result.history.steps, 0, 'reveal records no history');
    assert(Array.isArray(result.automation.results[0].target), 'reveal returns an exact target');
    console.log(
        'PASS checked batch: creation, geometry, duplicate/delete, thread, order, style, graphic, image, reveal, fit, extend',
    );
} finally {
    await fs.rm(root, { recursive: true, force: true });
}
