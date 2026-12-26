// Fit frame to text and Extend to fit through the real host and native worker: plain
// source results, the height-only and add-only contracts, bound and refusal
// transactions, one-step exact Undo, and agreement with an independent compile.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { VERSION } from '../apps/editor/host/protocol_constants.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [workerPath, cliPath] = process.argv.slice(2).map((p) => path.resolve(p));
const worker = new EditorWorker(workerPath, [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
]);
const host = await createEditorHost({
    worker,
    starter: Buffer.alloc(0),
    manifest: { workerProtocol: VERSION },
    fontIdentities: [],
});
const owner = { writer: 'frame-fit-writer-aaaaaaaaaaa', page: 'frame-fit-page-aaaaaaaaaaaaa' };
const directory = temporaryDirectory('litryn-fit-');
const sentence = 'One line of steady ordinary text set in this frame. ';
// Short paragraphs, so the bounded paragraph search is not what any assertion measures.
const words = (n) =>
    Array.from({ length: Math.ceil(n / 6) }, (_, i) =>
        sentence.repeat(Math.min(6, n - i * 6)).trim(),
    ).join('\n\n');
const decode = (reply) => Buffer.from(reply.source, 'base64').toString();
try {
    let current = await host.post('lease', owner);
    const post = (route, extra = {}) =>
        host.post(route, {
            ...owner,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    const next = () => String(BigInt(current.highWater) + 1n);
    const open = async (source) => {
        current = await post('open', {
            sequence: next(),
            bytes: Buffer.from(source).toString('base64'),
            name: 'fit.litryn',
        });
        assert.equal(current.status, 0);
    };
    const command = async (kind, extra = {}) =>
        (current = await post('command', { kind, sequence: next(), ...extra }));
    const fit = (frame, action = 'fit') => command('frame-fit', { frame, action });
    // Overset through the session's own adopted publication, never the plan's claim.
    const overset = async (story) => {
        current = await post('render', { story: null, sections: true });
        assert.equal(current.preview, 'current');
        const checked = await post('preflight', { publication: current.artifact.publication });
        assert.equal(checked.status, 0);
        const graph = await post('publishing-state');
        const index = graph.publishing.stories.findIndex((s) => s.id === story);
        return (checked.preflight.flags[index] & 1) !== 0;
    };
    // The saved bytes alone reproduce the state: no session, history or plan.
    const compiled = (source, name) => {
        const input = path.join(directory, name + '.litryn');
        return fs
            .writeFile(input, source)
            .then(() =>
                spawnSync(cliPath, [
                    'compile',
                    input,
                    '--check',
                    '--font-dir',
                    path.resolve('dependencies/fonts/tinos'),
                ]),
            );
    };

    const finite = (body, height = '1in', extra = '') =>
        `\\style(basic,font-family:"Tinos",font-size:11pt)
\\document(style:basic)\n` +
        `-- keep this comment\n` +
        `\\page(a,width:6in,height:9in){\n` +
        `  \\frame(f,x:1in,y:1in,width:4in,height:${height})${extra}\n` +
        `}\n` +
        `\\page(spare,width:6in,height:9in)\n` +
        `\\story(s,through:[f]){\\block(composer:line){${body}}}\n`;

    // Fit grows an overset frame: only its height value changes.
    let before = finite(words(30));
    await open(before);
    assert.equal(await overset('s'), true);
    const blocked = await compiled(before, 'overset');
    assert.equal(blocked.status, 7, 'an overset story blocks the independent compile');
    await fit('f');
    assert.equal(current.status, 0);
    assert.equal(current.fit.outcome, 'ready');
    assert(current.fit.probes >= 3 && current.fit.probes <= 24);
    const grown = decode(current);
    // In the frame's own inches; the fit's grid is a hundredth of one.
    const match = /x:1in,y:1in,width:4in,height:([0-9.]+)in\)/.exec(grown);
    assert(match, grown);
    const height = Number(match[1]);
    assert(height > 1 && height < 8);
    assert.equal(grown, before.replace('height:1in)', `height:${match[1]}in)`));
    assert.equal(await overset('s'), false);
    assert.equal((await compiled(grown, 'grown')).status, 0, 'saved source compiles headlessly');
    // One grid step shorter is overset, so the result just fits.
    const shorter = (Math.round(height * 100) - 1) / 100;
    assert.equal(
        (await compiled(before.replace('height:1in)', `height:${shorter}in)`), 'short')).status,
        7,
    );
    // One Undo restores the exact bytes and the overset.
    const steps = current.steps;
    await command('undo');
    assert.equal(decode(current), before);
    assert.equal(current.steps, steps);
    assert.equal(await overset('s'), true);
    await command('redo');
    assert.equal(decode(current), grown);
    // Nothing reruns on its own: rendering and a later edit keep the fixed size.
    assert.equal(await overset('s'), false);
    const storyStart = grown.indexOf('composer:line)){') + 'composer:line)){'.length;
    await command('source', {
        changes: [{ from: storyStart, to: storyStart, text: 'More. ' }],
    });
    assert(decode(current).includes(`width:4in,height:${match[1]}in)`));
    // Fit again at the exact fit is an empty no-op with no history entry.
    await open(grown);
    await fit('f');
    assert.equal(current.status, 0);
    assert.equal(current.fit.outcome, 'unchanged');
    assert.equal(decode(current), grown);
    assert.equal(current.steps, 0);

    // Fit shrinks an underfull frame.
    before = finite(words(3), '7in');
    await open(before);
    await fit('f');
    assert.equal(current.fit.outcome, 'ready');
    assert(Number(/width:4in,height:([0-9.]+)in\)/.exec(decode(current))[1]) < 1);
    assert.equal(await overset('s'), false);

    // A height in another unit goes by that unit's steps.
    for (const [unit, step] of [
        ['mm', 0.5],
        ['pt', 1],
    ]) {
        await open(finite(words(30), `10${unit}`));
        await fit('f');
        assert.equal(current.fit.outcome, 'ready');
        const [, tall] = new RegExp(`width:4in,height:([0-9.]+)${unit}\\)`).exec(decode(current));
        assert.equal(Number(tall) % step, 0, tall);
        assert.equal(await overset('s'), false);
        await open(finite(words(30), `${Number(tall) - step}${unit}`));
        assert.equal(await overset('s'), true);
    }

    // A selected earlier frame changes only the thread's tail.
    before =
        `\\page(a,width:6in,height:9in){\n` +
        `  \\frame(head,x:1in,y:1in,width:4in,height:1in)\n` +
        `  \\frame(tail,x:1in,y:3in,width:4in,height:0.5in)\n` +
        `}\n\\story(s,through:[head,tail]){\\block(composer:line){${words(20)}}}\n`;
    await open(before);
    await fit('head');
    assert.equal(current.fit.outcome, 'ready');
    assert(decode(current).includes('\\frame(head,x:1in,y:1in,width:4in,height:1in)'));
    assert(!decode(current).includes('y:3in,width:4in,height:0.5in)'));

    // Refusals change nothing and say why.
    const refuses = async (source, frame, action, outcome) => {
        await open(source);
        await fit(frame, action);
        assert.notEqual(current.status, 0, outcome);
        assert.equal(current.fit.outcome, outcome);
        assert.equal(current.committed, false);
        assert.equal(decode(current), source);
        assert.equal(current.steps, 0);
    };
    await refuses(finite(words(60)), 'f', 'fit', 'no-room');
    await refuses(finite(words(3)), 'missing', 'fit', 'no-frame');
    await refuses(
        `\\page(a,width:6in,height:9in){\n` +
            `  \\frame(head,x:1in,y:1in,width:4in,height:7in)\n` +
            `  \\frame(tail,x:1in,y:8in,width:4in,height:0.5in)\n` +
            `}\n\\story(s,through:[head,tail]){\\block(composer:line){${words(20)}}}\n`,
        'tail',
        'fit',
        'no-text',
    );
    // A frame below its page has no room to give.
    await refuses(finite(words(30)).replace('y:1in', 'y:9in'), 'f', 'fit', 'no-room');
    // A comment beside the replaced value stays exactly where it is.
    await open(finite(words(30)).replace('height:1in', 'height:\n-- measured\n1in'));
    await fit('f');
    assert.equal(current.fit.outcome, 'ready');
    assert(/height:\n-- measured\n[0-9.]+in\)/.test(decode(current)));
    // Lua needs authorization before anything is composed for measurement.
    await open(`\\lua{}\n` + finite(words(30)));
    await fit('f');
    assert.notEqual(current.status, 0);
    assert.equal(current.fit.outcome, 'unauthorized');
    assert.equal(current.fit.probes, 0);

    // Extend adds declarations directly after the thread's page, and nothing else moves.
    before = finite(words(40));
    await open(before);
    assert.equal(await overset('s'), true);
    await fit('f', 'extend');
    assert.equal(current.status, 0);
    assert.equal(current.fit.outcome, 'ready');
    const added = current.fit.added;
    assert(added >= 1 && added <= 16);
    let source = decode(current);
    assert.equal(await overset('s'), false);
    assert.equal((await compiled(source, 'extended')).status, 0);
    // Each new page has no id (nothing names it), its paper the reference page's in its unit; each new frame has one, threaded.
    assert.equal(
        source.split('\\page(width: 6in, height: 9in)').length -
            before.split('\\page(width: 6in, height: 9in)').length,
        added,
        source,
    );
    for (let i = 1; i <= added; ++i) assert(source.includes(`\\frame(\n    frame${i},\n`), source);
    assert(source.startsWith(before.slice(0, before.indexOf('\\page(spare'))));
    assert(source.includes('-- keep this comment'));
    assert(source.includes(`through:[f,frame1`));
    assert(source.includes('\\page(spare,width:6in,height:9in)'), 'the blank page stays');
    const graph = (await post('publishing-state')).publishing;
    assert.deepEqual(
        graph.pages.map((p) => p.id),
        ['a', ...Array.from({ length: added }, (_, i) => `@page${i + 1}`), 'spare'],
    );
    // One step of history, whatever the page count.
    await command('undo');
    assert.equal(decode(current), before);
    assert.equal(await overset('s'), true);
    await command('redo');
    assert.equal(decode(current), source);
    // The fewest pages: without the last added frame the text is overset again.
    await command('page-tree', { action: 'delete', ids: [`frame${added}`] });
    assert.equal(current.status, 0);
    assert.equal(await overset('s'), true);

    // The compact preference writes the same declarations on compact options.
    await open(before);
    await command('frame-fit', { frame: 'f', action: 'extend', sourceFormat: 'compact' });
    assert.equal(current.fit.outcome, 'ready');
    assert(decode(current).includes('\\page(width:6in,height:9in)'), decode(current));
    assert.equal(await overset('s'), false);

    // A painted frame's new frames copy its own paint and its object style as written, a
    // value written over several lines on one; the style brings what the tail takes from it.
    const painted = (comment = '') =>
        `\\let(sand:(r:222,g:203,b:164),rust:(r:180,g:80,b:40))\n` +
        `\\style(boxed,stroke:(paint:rust,width:1pt))\n` +
        finite(words(40), '1in', '').replace(
            'height:1in)',
            `height:1in,columns:2,fill:sand,\n    stroke:(top:rust,${comment}\n      bottom:(paint:rust,width:2pt)),corner:(top-left:4pt),column-rule:rust,\n    style:boxed)`,
        );
    before = painted();
    await open(before);
    await fit('f', 'extend');
    assert.equal(current.fit.outcome, 'ready');
    source = decode(current);
    assert(
        source.includes(
            'height: 1in, columns: 2,\n    fill: sand,\n    stroke: (top:rust, bottom:(paint:rust,width:2pt)),\n' +
                '    corner: (top-left:4pt),\n    column-rule: rust,\n    style: boxed\n  )\n}',
        ),
        source,
    );
    assert.equal((await compiled(source, 'painted')).status, 0);
    await open(before);
    await command('frame-fit', { frame: 'f', action: 'extend', sourceFormat: 'compact' });
    assert.equal(current.fit.outcome, 'ready');
    assert(
        decode(current).includes(
            'height:1in,columns:2,fill:sand,stroke:(top:rust,bottom:(paint:rust,width:2pt)),' +
                'corner:(top-left:4pt),column-rule:rust,style:boxed)',
        ),
        decode(current),
    );
    // A comment in a value it would copy refuses, leaving the source as it was.
    await refuses(painted(' -- the rule\n'), 'f', 'extend', 'source');

    // Extend over a clear story is a no-op.
    await open(finite(words(3)));
    await fit('f', 'extend');
    assert.equal(current.status, 0);
    assert.equal(current.fit.outcome, 'unchanged');
    assert.equal(current.steps, 0);

    // A line that fits no frame refuses after the bound, leaving no partial pages.
    const tiny = `\\style(basic,font-family:"Tinos",font-size:11pt)
\\document(style:basic)\n\\page(a,width:6in,height:9in){\n  \\frame(f,x:1in,y:1in,width:4in,height:0.05in)\n}\n\\story(s,through:[f]){\\block(composer:line){${words(30)}}}\n\n`;
    await refuses(tiny, 'f', 'extend', 'page-bound');
    // Text that needs more than sixteen more short frames also refuses whole.
    await refuses(finite(words(60), '0.3in'), 'f', 'extend', 'page-bound');
    // Past the former 32-page ceiling of declared pages, Extend still adds pages (DEVELOPMENT "No artificial limits").
    const crowded =
        `\\style(basic,font-family:"Tinos",font-size:11pt)
\\document(style:basic)\n` +
        `\\page(p0,width:6in,height:9in){\n` +
        `  \\frame(f,x:1in,y:1in,width:4in,height:1in)\n}\n` +
        Array.from({ length: 30 }, (_, i) => `\\page(p${i + 1},width:6in,height:9in)\n`).join('') +
        `\\story(s,through:[f]){\\block(composer:line){${words(60)}}}\n`;
    await open(crowded);
    await fit('f', 'extend');
    assert.equal(current.status, 0);
    assert.equal(current.fit.outcome, 'ready');
    assert(current.fit.added >= 1);

    // Stale requests never reach measurement or the journal.
    await open(finite(words(30)));
    const stale = current.revision;
    await command('source', { changes: [{ from: 0, to: 0, text: '\n' }] });
    const held = decode(current);
    const reply = await post('command', {
        kind: 'frame-fit',
        sequence: next(),
        revision: stale,
        frame: 'f',
        action: 'fit',
    }).catch((error) => error);
    if (!(reply instanceof Error)) {
        assert.notEqual(reply.status, 0);
        current = reply;
    }
    assert.equal(decode(current), held);
} finally {
    host.close?.();
    worker.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
