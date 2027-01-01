// The real shared host and native worker: the graph explains which fields read a shared value, a
// gesture's planner refuses to overwrite them and says why, and the two ways on are separate exact
// source writes with Undo.
import assert from 'node:assert/strict';
import path from 'node:path';
import fs from 'node:fs/promises';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { VERSION } from '../apps/editor/host/protocol_constants.mjs';

const executable = path.resolve(process.argv[2]);
const worker = new EditorWorker(executable, [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
]);
const base64 = (bytes) => Buffer.from(bytes).toString('base64');
const source = [
    '\\let(margin:1in)',
    '\\let(double:margin * 2)',
    '\\style(basic,font-family:"Tinos")\n\\document(style:basic)',
    '\\story(a,through:[left]){Alpha.}',
    '\\story(b,through:[right]){Beta.}',
    '\\page(p,width:8in,height:9in){',
    '  \\frame(left,x:margin,y:1in,width:double,height:2in)',
    '  \\frame(right,x:margin,y:4in,width:2in,height:2in)',
    '}',
    '',
].join('\n');
const exact = (n, d = 1) => ({ numerator: String(n), denominator: String(d) });

try {
    const host = await createEditorHost({
        worker,
        starter: await fs.readFile('examples/authoring-blank.litryn'),
        manifest: { workerProtocol: VERSION },
    });
    const writer = 'values-writer-aaaaaaaaaaaaaa',
        page = 'values-page-aaaaaaaaaaaaaaaa';
    let current = await host.post('lease', { writer, page });
    const post = (route, extra = {}) =>
        host.post(route, {
            writer,
            page,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    const sequence = () => String(BigInt(current.highWater) + 1n);
    const command = async (kind, extra = {}) => {
        const next = await post('command', { kind, sequence: sequence(), ...extra });
        current = next; // A refusal consumes its sequence and leaves the revision.
        return next;
    };
    current = await post('open', {
        sequence: sequence(),
        bytes: base64(source),
        name: 'values.litryn',
    });
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);

    // The explanation: each value's exact result and readers, each field's owner.
    let graph = (await post('publishing-state')).publishing;
    const row = (id) => graph.values.find((v) => v.id === id);
    assert.equal(row('margin').spelled, '1in');
    assert.equal(row('margin').expression, '1in');
    assert.equal(row('margin').readers, 3);
    assert.equal(row('double').spelled, '2in');
    assert.equal(row('double').expression, 'margin * 2');
    const fields = (id) =>
        graph.bindings
            .filter((b) => b.owner === id)
            .map((b) => `${b.field}:${graph.values[b.value].id}=${b.spelled}`)
            .sort();
    assert.deepEqual(fields('left'), ['width:double=2in', 'x:margin=1in']);
    assert.deepEqual(fields('right'), ['x:margin=1in']);

    // A move refuses with a stated reason, in Layers and at the frame's own command; the source
    // is untouched and a field reading nothing still takes its edit.
    const before = current.revision;
    let refused = await command('page-tree', {
        action: 'translate',
        ids: ['left'],
        dx: exact(1, 4),
        dy: exact(0),
    });
    assert.notEqual(refused.status, 0);
    assert.equal(refused.treeRefusal, 'relationship');
    assert.equal(current.revision, before);
    refused = await command('frame-geometry', { frame: 'left', values: { x: exact(2) } });
    assert.notEqual(refused.status, 0);
    assert.equal(refused.treeRefusal, 'relationship');
    assert.equal(current.revision, before);
    await command('frame-geometry', { frame: 'left', values: { y: exact(2) } });
    assert.notEqual(current.revision, before);
    graph = (await post('publishing-state')).publishing;
    assert.deepEqual(fields('left'), ['width:double=2in', 'x:margin=1in']);

    // Change the shared definition: every reader follows, and one Undo restores the bytes.
    const beforeSet = current.revision;
    await command('value-set', { value: 'margin', expression: '1.5in' });
    assert.notEqual(current.revision, beforeSet);
    graph = (await post('publishing-state')).publishing;
    assert.deepEqual(fields('left'), ['width:double=3in', 'x:margin=1.5in']);
    assert.deepEqual(fields('right'), ['x:margin=1.5in']);
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);

    // A definition that would not resolve is refused, whatever makes it so, and writes nothing.
    for (const expression of ['margin + 1', 'double', 'nowhere', '(', '"text"', '0in - 1in']) {
        const held = current.revision;
        const bad = await command('value-set', { value: 'margin', expression });
        assert.notEqual(bad.status, 0, expression);
        assert.equal(bad.treeRefusal, 'value-invalid', expression);
        assert.equal(current.revision, held, expression);
    }

    // A new value is one declaration.
    await command('value-set', { value: 'gutter', expression: 'margin / 3' });
    graph = (await post('publishing-state')).publishing;
    assert.equal(graph.values.find((v) => v.id === 'gutter').spelled, '0.5in');

    // A fixed value: the exact value it has now, at those fields alone; the other keeps reading.
    const left = graph.bindings.filter((b) => b.owner === 'left');
    const beforeFix = current.revision;
    await command('value-fix', { starts: left.map((b) => b.start) });
    assert.notEqual(current.revision, beforeFix);
    graph = (await post('publishing-state')).publishing;
    assert.deepEqual(fields('left'), []);
    assert.deepEqual(fields('right'), ['x:margin=1.5in']);
    const moved = graph.frames.find((f) => f.id === 'left');
    assert.deepEqual(
        [moved.lengths[0].numerator, moved.lengths[0].denominator],
        ['3', '2'],
        'a fixed field has the exact value it had',
    );
    // Now it is an ordinary literal, and the move it refused goes through.
    await command('frame-geometry', { frame: 'left', values: { x: exact(2) } });
    graph = (await post('publishing-state')).publishing;
    assert.equal(graph.frames.find((f) => f.id === 'left').lengths[0].numerator, '2');

    // Undo restores the relationship exactly.
    current = await post('command', { kind: 'undo', sequence: sequence() });
    current = await post('command', { kind: 'undo', sequence: sequence() });
    graph = (await post('publishing-state')).publishing;
    assert.deepEqual(fields('left'), ['width:double=3in', 'x:margin=1.5in']);

    // A field holding no relationship has nothing to fix.
    const none = await command('value-fix', { starts: [0] });
    assert.notEqual(none.status, 0);

    console.log('PASS the graph explains relationships, and a planner keeps them until chosen');

    // A text property written as an expression gives a value, which Replace with Fixed Value
    // writes in its place: in a style and on a paragraph, a value read by name or computed; a
    // literal gives none, nor does a byte where no field's value starts.
    const prose = [
        '\\let(body:12pt)',
        '\\style(basic,font-family:"Tinos",font-size:body * 1.1,space-after:body / 2)',
        '\\document(style:basic)',
        '\\paginate(text,width:6in,height:4in){',
        '\\block(space-before:body,leading:14pt,hyphenate-min-before:body / 6pt + 1){Alpha.}',
        '}',
        '',
    ].join('\n');
    current = await post('open', {
        sequence: sequence(),
        bytes: base64(prose),
        name: 'prose.litryn',
    });
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, current.diagnostic);
    const at = (text) => Buffer.from(prose.slice(0, prose.indexOf(text))).length;
    const utf16 = (text) => [prose.indexOf(text), prose.indexOf(text) + text.length];
    const starts = [
        at('body * 1.1'),
        at('body / 2'),
        at('body,leading'),
        at('body / 6pt'),
        at('14pt'),
        1,
    ];
    const { given } = await post('value-given', { starts });
    assert.deepEqual(given, [
        ['13.2pt', ...utf16('body * 1.1')],
        ['6pt', ...utf16('body / 2')],
        ['12pt', prose.indexOf('body,leading'), prose.indexOf('body,leading') + 4],
        ['3', ...utf16('body / 6pt + 1')],
        null,
        null,
    ]);
    // Any number of starts, here 300, each answered in order.
    const many = Array.from({ length: 300 }, (_, k) => starts[k % starts.length]);
    const answered = (await post('value-given', { starts: many })).given;
    assert.equal(answered.length, 300);
    assert.deepEqual(answered.slice(294), given);
    const unfixed = current.revision;
    await command('value-fix', { starts: [at('body * 1.1')] });
    assert.notEqual(current.revision, unfixed);
    assert(
        current.projection.includes('font-size:13.2pt,space-after:body / 2'),
        current.projection,
    );
    current = await post('command', { kind: 'undo', sequence: sequence() });
    assert.equal(current.projection, prose, 'one Undo step restores the expression');
    console.log(
        'PASS a text property written as an expression gives its value, and takes it fixed',
    );
} finally {
    await worker.close?.();
    worker.terminate?.();
}
