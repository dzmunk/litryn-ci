// The page tree through the hosts that have no GUI: checked SDK actions change exact source with
// the stated refusals, and `litryn compile` reproduces the result from that source alone. Output
// is compared as canonical drawing facts, since group identity may legitimately differ.
// argv: worker, litryn CLI. LITRYN_EDITOR_ASSETS names the matching editor assets.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, cli] = process.argv.slice(2).map((p) => path.resolve(p));
const assets = process.env.LITRYN_EDITOR_ASSETS;
const root = temporaryDirectory('litryn-page-tree-');
const fonts = ['--font-dir', 'dependencies/fonts/tinos'];
let counter = 0;
const scratch = async (name, bytes) => {
    const directory = path.join(root, String(++counter));
    await fs.mkdir(directory);
    const at = path.join(directory, name);
    await fs.writeFile(at, bytes);
    return at;
};
// One batch; commands committed before a refusal stay, as the batch format promises.
async function run(source, commands, committed = commands.length) {
    const input = await scratch('input.litryn', source);
    const batch = path.join(path.dirname(input), 'batch.json');
    await fs.writeFile(
        batch,
        JSON.stringify({
            version: 1,
            commands: commands.map((command, i) => ({
                expected: {
                    document: '2',
                    revision: String(1 + Math.min(i, committed)),
                    sequence: String(2 + i),
                },
                command,
            })),
        }),
    );
    const output = path.join(path.dirname(input), 'out');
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
            input,
            '--output',
            output,
            '--batch',
            batch,
        ],
        { encoding: 'utf8' },
    );
    return {
        status: done.status,
        output: await fs.readFile(path.join(output, 'source.litryn'), 'utf8'),
        result: JSON.parse(await fs.readFile(path.join(output, 'result.json'), 'utf8')),
    };
}
// The drawing records of the standalone publisher's canonical facts: what paints, in order.
async function facts(source) {
    const input = await scratch('facts.litryn', source);
    const out = input + '.ltf';
    const done = spawnSync(cli, ['compile', input, '--format', 'facts', '-o', out, ...fonts], {
        encoding: 'utf8',
    });
    assert.equal(done.status, 0, done.stderr);
    return (await fs.readFile(out)).toString('latin1');
}
// The PDF proof bytes of the same source, for equal-paint comparisons.
async function proof(source) {
    const input = await scratch('proof.litryn', source);
    const out = input + '.pdf';
    const done = spawnSync(cli, ['compile', input, '-o', out, ...fonts], { encoding: 'utf8' });
    assert.equal(done.status, 0, done.stderr);
    return (await fs.readFile(out)).toString('latin1');
}
// A drawn shape has no id (LANGUAGE §3): its fill tells it here, and the SDK names it `#N`.
const rect = (r) => `\\rectangle(x:1in,y:1in,width:2in,height:2in,fill:(r:${r},g:0,b:0))`;
const tree = (action, ids, more = {}) => ({ kind: 'page-tree', action, ids, ...more });

try {
    const flat = [
        '-- exact comment',
        '\\story(s,through:[t]){Text in a frame.}',
        '\\page(p,width:6in,height:9in){',
        `  ${rect(10)}`,
        `  ${rect(20)}`,
        '  \\frame(t,x:1in,y:1in,width:2in,height:2in)',
        '}',
        '',
    ].join('\n');
    // The rectangles are nodes 0 and 1 of the page's body, the frame node 2.
    const [a, b] = ['#0', '#1'];

    // Group changes bytes but not the drawing; Ungroup restores the exact bytes. A group has no
    // id: it is `#N`, here node 0, the first of the page's body.
    let done = await run(flat, [tree('group', [a, b])]);
    assert.equal(done.status, 0);
    assert(done.output.includes('\\group{'), done.output);
    assert.equal(await proof(done.output), await proof(flat), 'grouping paints the same');
    const grouped = done.output;
    done = await run(grouped, [tree('ungroup', ['#0'])]);
    assert.equal(done.output, flat);

    // Sibling order alone changes the drawing, and a rename does not.
    done = await run(flat, [tree('front', [a])]);
    assert.notEqual(await proof(done.output), await proof(flat));
    const renamed = await run(flat, [tree('rename', ['t'], { name: 'renamed' })]);
    assert(renamed.output.includes('\\frame(renamed,'), renamed.output);
    assert.equal(await proof(renamed.output), await proof(flat), 'a rename does not restack');

    // A refusal commits nothing and says why, in the SDK's own result.
    for (const [command, reason] of [
        [tree('group', [a, 't']), 'noncontiguous'],
        [tree('group', [a, a]), 'duplicate'],
        // A drawn shape has no name to change.
        [tree('rename', [a], { name: 'b' }), 'derived'],
        [tree('ungroup', [a]), 'not-group'],
        [tree('delete', ['missing']), 'unknown'],
        [tree('delete', ['@x/1']), 'derived'],
    ]) {
        done = await run(flat, [command], 0);
        assert.notEqual(done.status, 0);
        assert.equal(done.output, flat);
        const failed = done.result.automation;
        assert.equal(failed.results.at(-1)?.treeRefusal, reason, JSON.stringify(failed));
    }

    // The retired field has no route through the SDK either: its shape refuses, nothing commits.
    done = await run(
        flat,
        [{ kind: 'frame-properties', frame: 't', columns: 2, columnBalance: false, z: 1 }],
        0,
    );
    assert.notEqual(done.status, 0);
    assert.equal(done.output, flat);
    assert.match(done.result.automation.failure, /Command 1/);

    // Move: one exact delta, each object once; one invalid member moves nothing.
    done = await run(flat, [
        tree('translate', [a, 't'], {
            dx: { numerator: '1', denominator: '2' },
            dy: { numerator: '1', denominator: '4', negative: true },
        }),
    ]);
    // A worked-out length is written in the unit it had; those the move leaves keep their spelling.
    assert(
        done.output.includes('\\rectangle(x:1.5in,y:0.75in,width:2in,height:2in,fill:(r:10,'),
        done.output,
    );
    assert(done.output.includes('\\frame(t,x:1.5in,y:0.75in,width:2in'), done.output);
    assert(
        done.output.includes('\\rectangle(x:1in,y:1in,width:2in,height:2in,fill:(r:20,'),
        done.output,
    );
    done = await run(
        flat,
        [
            tree('translate', [a, 't'], {
                dx: { numerator: '2', denominator: '1', negative: true },
            }),
        ],
        0,
    );
    assert.equal(done.output, flat, 'a frame stays nonnegative, so nothing moves');
    // A shape alone may leave the page: its coordinates are signed. A line's end moves with it.
    done = await run(flat, [
        tree('translate', [a], { dx: { numerator: '2', denominator: '1', negative: true } }),
    ]);
    assert(
        done.output.includes('\\rectangle(x:-1in,y:1in,width:2in,height:2in,fill:(r:10,'),
        done.output,
    );
    const lined = flat.replace(rect(20), '\\line(x:1in,y:1in,to:(x:2in,y:1in))');
    done = await run(lined, [
        tree('translate', [b], { dx: { numerator: '1', denominator: '2', negative: true } }),
    ]);
    assert(done.output.includes('\\line(x:0.5in,y:1in,to:(x:2in,y:1in))'), done.output);

    // Composition fields, one at a time, through the checked action; null removes one.
    const composed = [
        '\\let(lens: \\ellipse(width: 2in, height: 2in))',
        '\\artwork(fade){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:0,b:0))}',
        '\\page(p,width:6in,height:9in){',
        '  \\group{',
        `    ${rect(10)}`,
        '  }',
        '}',
        '',
    ].join('\n');
    // The artwork's rectangle is node 0, the group node 1 and its rectangle node 2: nodes are
    // bodies' declarations in source order.
    const g = '#1',
        leaf = '#2';
    const whole = (n, d = 1, negative = false) => ({
        numerator: String(n),
        denominator: String(d),
        negative,
    });
    for (const [field, value, spelled] of [
        ['position', [whole(1, 2), whole(1, 4, true)], 'x: 36pt, y: -18pt'],
        // A turn is the source's own: counter-clockwise degrees.
        ['rotation', whole(15, 1, true), 'rotation: -15deg'],
        ['scale', [whole(3, 2), whole(3, 2)], 'scale: 150%'],
        ['scale', [whole(1, 2), whole(2)], 'scale: (x: 50%, y: 200%)'],
        ['origin', [whole(1), whole(2)], 'origin: (x: 72pt, y: 144pt)'],
        ['clip', 'lens', 'clip: lens'],
        [
            'clip',
            { rect: [whole(0), whole(1, 2, true), whole(1), whole(2)] },
            'clip: \\rectangle(x: 0pt, y: -36pt, width: 72pt, height: 144pt)',
        ],
        ['mask', 'fade', 'mask: fade'],
        ['opacity', whole(4, 5), 'opacity: 80%'],
    ]) {
        done = await run(composed, [tree('set', [g], { field, value })]);
        assert.equal(done.status, 0, field);
        assert(done.output.includes(`\\group(${spelled}){`), `${field}: ${done.output}`);
        // Its only option goes with its parentheses.
        const removed = await run(done.output, [tree('set', [g], { field, value: null })]);
        assert.equal(removed.output, composed);
    }
    // A leaf places and paints: its transform, mask and opacity are a group's, so setting one
    // refuses and commits nothing; its clip goes through the same action as a group's.
    for (const [field, value] of [
        ['position', [whole(1), whole(0)]],
        ['rotation', whole(15)],
        ['mask', 'fade'],
        ['opacity', whole(1, 2)],
    ]) {
        done = await run(composed, [tree('set', [leaf], { field, value })], 0);
        assert.equal(done.output, composed, field);
        assert.equal(done.result.automation.results.at(-1)?.treeRefusal, 'not-group', field);
    }
    // A clip is a group's too: a graphic has none to set.
    done = await run(composed, [tree('set', [leaf], { field: 'clip', value: 'lens' })], 0);
    assert.equal(done.output, composed);
    assert.equal(done.result.automation.results.at(-1)?.treeRefusal, 'not-group');
    for (const [command, reason] of [
        [tree('set', [g], { field: 'clip', value: 'absent' }), 'unknown'],
        [tree('set', [g], { field: 'mask', value: 'absent' }), 'unknown'],
        [tree('set', [g], { field: 'scale', value: [whole(0), whole(1)] }), 'geometry'],
    ]) {
        done = await run(composed, [command], 0);
        assert.equal(done.output, composed);
        assert.equal(done.result.automation.results.at(-1)?.treeRefusal, reason);
    }
    // Moving an effectful group writes the coordinate it moves, spaced as the call is, and its
    // ungroup refuses with the reason.
    done = await run(composed.replace('\\group{', '\\group(rotation:10deg){'), [
        tree('translate', [g], { dx: whole(1), dy: whole(0) }),
    ]);
    assert(done.output.includes('\\group(x:72pt,rotation:10deg)'), done.output);
    done = await run(
        composed.replace('\\group{', '\\group(rotation:10deg){'),
        [tree('ungroup', [g])],
        0,
    );
    assert.equal(done.result.automation.results.at(-1)?.treeRefusal, 'effect');

    // One use of an artwork has no id: the SDK moves it by its node, writing its x and y.
    const used = [
        '\\artwork(art){',
        `  \\rectangle(x:0in,y:0in,width:6in,height:1in,fill:(r:1,g:2,b:3))`,
        '}',
        '\\page(p,width:6in,height:9in){',
        '  \\art(x:1in,y:1in)',
        '}',
        '',
    ].join('\n');
    done = await run(used, [
        tree('translate', ['#1'], {
            dx: { numerator: '1', denominator: '2' },
            dy: { numerator: '1', denominator: '4' },
        }),
    ]);
    assert.equal(done.status, 0);
    assert(done.output.includes('\\art(x:1.5in,y:1.25in)'), done.output);
    // There is no override of a use's parts: the action is not one the SDK knows.
    done = await run(used, [tree('instance-override', ['#1'], { name: 'wash' })], 0);
    assert.notEqual(done.status, 0);
    assert.equal(done.output, used);

    // Detach a decoration copy: the page paints what the decoration painted, now its own, and
    // the list keeps the rest; `litryn compile` paints the same from the source alone.
    const decorated = [
        '\\artwork(band){',
        `  ${rect(30)}`,
        '}',
        '\\page(p,width:6in,height:9in,decorations:[band]){',
        `  ${rect(10)}`,
        '}',
        '',
    ].join('\n');
    done = await run(decorated, [tree('detach', [], { target: 'p', name: 'band' })]);
    assert.equal(done.status, 0);
    assert(
        done.output.includes(
            'decorations:none){\n  \\rectangle(x:1in,y:1in,width:2in,height:2in,fill:(r:30,',
        ),
        done.output,
    );
    assert.equal(
        await facts(done.output),
        await facts(decorated),
        'a detached copy paints the same',
    );
    done = await run(decorated, [tree('detach', [], { target: 'p', name: 'missing' })], 0);
    assert.equal(done.result.automation.results.at(-1)?.treeRefusal, 'unknown');
    // A master page applied: its content after the target's, its decorations the target's.
    done = await run(decorated + '\\page(q,width:6in,height:9in)\n', [
        tree('page-copy', ['p'], { target: 'q' }),
    ]);
    assert.equal(done.status, 0);
    assert(
        done.output.includes('\\page(q,width:6in,height:9in, decorations: [band]){'),
        done.output,
    );
    // The mask tool: a new group masks the shape through the artwork. The artwork's shape is node
    // 0, the decoration 1 and the page's shape 2; then the new group is 2, its shape 3.
    done = await run(decorated, [tree('mask', ['#2'], { name: 'band' })]);
    assert.equal(done.status, 0);
    assert(done.output.includes('\\group(mask: band){'), done.output);
    done = await run(done.output, [tree('mask', ['#3'], { value: null })]);
    assert.equal(done.status, 0);
    assert(!done.output.includes('mask: band'), done.output);

    // Convert to path writes plain rings as the outline's value; the result stays what paints.
    const boolean = [
        '\\let(ring:\\subtract{',
        '  \\rectangle(width: 2in, height: 2in)',
        '  \\rectangle(x:0.5in,y:0.5in,width:1in,height:1in)',
        '})',
        '\\page(p,width:6in,height:9in){',
        '  \\ring(x:1in,y:1in,fill:(r:1,g:2,b:3))',
        '}',
        '',
    ].join('\n');
    done = await run(boolean, [tree('materialize', ['ring'])]);
    assert.equal(done.status, 0);
    assert(/\\let\(ring:\s*\\path\{\s*\\move\(/.test(done.output), done.output);
    assert(!done.output.includes('subtract'), done.output);
    // Renaming the outline renames its name and where it is drawn, together.
    done = await run(boolean, [tree('rename', ['ring'], { name: 'washer' })]);
    assert.equal(done.status, 0);
    assert(done.output.includes('\\let(washer:\\subtract{'), done.output);
    assert(done.output.includes('  \\washer(x:1in,y:1in,'), done.output);

    // A comment inside a moved declaration moves with it; comment lines around it stay.
    const commented = [
        '\\page(p,width:6in,height:9in){',
        '  -- about the group',
        '  \\group{',
        '    -- about a',
        `    ${rect(10)}`,
        '  }',
        `  ${rect(20)}`,
        '}',
        '',
    ].join('\n');
    // The group is node 0, the first of the page's body.
    done = await run(commented, [tree('front', ['#0'])]);
    assert.equal(done.status, 0);
    assert(done.output.indexOf('(r:20,') < done.output.indexOf('-- about a'), done.output);
    assert(done.output.indexOf('-- about the group') < done.output.indexOf('(r:20,'), done.output);
    done = await run(commented + '\\page(q,width:6in,height:9in)\n', [
        { kind: 'page-order', order: ['q', 'p'] },
    ]);
    assert.equal(done.status, 0);
    assert(done.output.indexOf('\\page(q') < done.output.indexOf('-- about a'), done.output);

    // Paint edits leave the thread and the page order alone.
    const threaded = [
        '\\story(s,through:[one,two]){Thread.}',
        '\\page(first,width:6in,height:9in){',
        '  \\frame(one,x:1in,y:1in,width:2in,height:2in)',
        '  \\frame(two,x:3in,y:1in,width:2in,height:2in)',
        '}',
        '\\page(second,width:6in,height:9in)',
        '',
    ].join('\n');
    done = await run(threaded, [tree('front', ['one'])]);
    assert(done.output.includes('through:[one,two]'), done.output);
    assert(done.output.indexOf('\\frame(two') < done.output.indexOf('\\frame(one'));
    assert(done.output.indexOf('\\page(first') < done.output.indexOf('\\page(second'));
    // Deleting the head leaves the rest of the list and keeps the text.
    done = await run(threaded, [tree('delete', ['one'])]);
    assert(done.output.includes('\\story(s,through:two){Thread.}'), done.output);

    // Generated pages with decorations and text, and a page written in that text, reopen with no
    // GUI.
    const example = await fs.readFile('examples/layers.litryn', 'utf8');
    const first = await facts(example);
    assert.equal(await facts(example), first, 'facts come from source alone');
    done = await run(example, [tree('rename', ['note-frame'], { name: 'pin' })]);
    assert(
        done.output.includes('\\frame(pin,') && !done.output.includes('note-frame'),
        done.output,
    );
    assert.equal(await proof(done.output), await proof(example), 'a rename paints the same');
    // A frame that no story lists has no text owner: a located problem.
    const input = await scratch(
        'broken.litryn',
        example +
            '\\page(extra,width:6in,height:9in){\n' +
            '  \\frame(twice,x:1in,y:1in,width:2in,height:1in)\n}\n',
    );
    const broken = spawnSync(cli, ['compile', input, '--check', ...fonts], { encoding: 'utf8' });
    assert.equal(broken.status, 3, broken.stderr);
    assert.match(broken.stderr, /each frame takes its text from one place/);
    console.log('PASS page tree in the SDK and standalone publisher');
} finally {
    await fs.rm(root, { recursive: true, force: true });
}
