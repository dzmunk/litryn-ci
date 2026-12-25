import { test } from 'node:test';
import assert from 'node:assert/strict';
import { refusal, say } from '../messages/say';
import type { PublishingState } from '../protocol';
import type { LayersVerb } from '../state/events';
import { heldReading, reading, type Read } from '../testing/held_reading';
import { listenToPageObjects } from './page_objects';
import { objectSpecs } from './object_commands';
import type { CommandContext } from './registry';
import { textObjectSpecs } from './text_object_commands';

const spec = (id: string) => [...objectSpecs, ...textObjectSpecs].find((s) => s.id === id)!;

const side = ['1', '1', '1', '1'].map((numerator) => ({ numerator, denominator: '1' }));
const shape = (id: string, node: number) => ({
    id,
    node,
    page: 0,
    shape: 'rectangle',
    lengths: side,
});
/** A page with the shape `post` (#0) and a shape with no id (#1); `more` shapes are written
 * before them, which renumbers every `#N`. */
function page(more = 0): unknown {
    const nodes = Array.from({ length: more + 2 }, (_, at) => ({
        kind: 'graphic',
        owner: 0,
        parent: null,
        id: at === more ? 'post' : '',
    }));
    return {
        outcome: 0,
        values: [],
        images: [],
        frames: [],
        pages: [{ id: 'cover' }],
        owners: [{ kind: 'page', id: 'cover' }],
        graphics: nodes.map((n, at) => shape(n.id, at)),
        nodes,
    };
}

/** The commands at revision 4 with the page's objects owned as the editor owns them, Layers
 * planning `verb` by the keys it is given; `cleared` counts selections a Delete cleared. */
function owned(held: Read, now: Read) {
    const fixture = heldReading(held, now);
    const planned: [LayersVerb, readonly string[], PublishingState][] = [];
    const done = { cleared: 0, after: 0 };
    listenToPageObjects(fixture.events, {
        subject: () => fixture.read.subject as never,
        blocked: () => false,
        clear: () => void done.cleared++,
        layers: async () => ({
            plan(action, keys, graph) {
                planned.push([action, keys, graph]);
                return {
                    change: { kind: 'page-tree', action: action as 'front', ids: [...keys] },
                    after: () => void done.after++,
                };
            },
            perform: async () => '',
        }),
    });
    return { ...fixture, planned, done };
}
const object = (key: string, publication = 'p') =>
    ({ kind: 'object', key, page: 1, publication, what: 'Shape' }) as const;
const quarter = { numerator: '1', denominator: '4', negative: false };
const run = (id: string, context: CommandContext) => spec(id).run!(context, undefined);

test('Delete, Duplicate and a Layers verb pressed while their objects are read again act on them once the reading lands', async () => {
    for (const [id, subject, written] of [
        ['object.delete', object('#1'), { action: 'delete', ids: ['#1'] }],
        [
            'object.duplicate',
            object('#1'),
            { action: 'copy', ids: ['#1'], dx: quarter, dy: quarter, given: 'nudged' },
        ],
        [
            'object-menu.front',
            { ...object(''), rows: ['post', '#1'] },
            { action: 'front', ids: ['post', '#1'] },
        ],
    ] as const) {
        const { context, changes, read, asked, land, planned, done } = owned(
            reading('3', page()),
            reading('4', page()),
        );
        read.subject = subject;
        const pending = run(id, context);
        const first = await Promise.race([asked.then(() => 'read'), pending]);
        assert.equal(first, 'read', `${id}: it waits for the reading`);
        read.subject = { ...subject };
        read.subject = object('post');
        assert.equal(changes.length, 0, `${id}: nothing is written while it is read`);
        land();
        assert.deepEqual(await pending, { kind: 'ok' }, id);
        assert.deepEqual(changes, [[{ kind: 'page-tree', ...written }, '1', '4']], id);
        if ('rows' in subject) {
            assert.equal(planned[0]![2], read.publishing.graph, `${id}: planned on the reading`);
            assert.equal(done.after, 1, `${id}: what follows the change once written`);
        }
        assert.equal(done.cleared, 0, `${id}: another selection is kept`);
    }
});

test('a deleted object still selected is no longer', async () => {
    const { context, read, asked, land, done } = owned(reading('3', page()), reading('4', page()));
    read.subject = object('post');
    const pending = run('object.delete', context);
    void asked.then(land);
    assert.deepEqual(await pending, { kind: 'ok' });
    assert.equal(done.cleared, 1);
});

test('Delete, Duplicate and a Layers verb are refused when their key may name another object, never acting on a guess', async () => {
    const again = { kind: 'refused', reason: say('canvas.select-again') };
    for (const [id, subject, held, now] of [
        // A shape written before the one selected renumbers it.
        ['object.delete', object('#1'), page(), page(1)],
        ['object.duplicate', object('#1'), page(), page(1)],
        ['object-menu.front', { ...object(''), rows: ['#1'] }, page(), page(1)],
        // Selected on a publication no longer held, `#1` cannot be proved the object seen, even
        // in a tree of the same shape.
        ['object.delete', object('#1', 'p0'), page(), page()],
    ] as const) {
        const { context, changes, read, asked, land, planned } = owned(
            reading('3', held),
            reading('4', now),
        );
        read.subject = subject;
        const pending = run(id, context);
        void asked.then(land);
        assert.deepEqual(await pending, again, id);
        assert.deepEqual([changes.length, planned.length], [0, 0], id);
    }
});

test('an object gone by the time the reading lands is said to be', async () => {
    const { context, changes, read, asked, land } = owned(
        reading('3', page()),
        reading('4', { ...(page() as object), graphics: [] }),
    );
    read.subject = object('post');
    const pending = run('object.duplicate', context);
    void asked.then(land);
    assert.deepEqual(await pending, { kind: 'refused', reason: say('canvas.object-gone') });
    assert.equal(changes.length, 0);
});

test('a change Layers asks by the keys it names is written once the reading lands, unless a key may name another object', async () => {
    const write = (context: CommandContext, asked: object, seen: unknown) =>
        spec('object.change').run!(context, { asked, seen });
    const renamed = { kind: 'page-tree', action: 'rename', ids: ['post'], name: 'sign' };
    const sized = { kind: 'use-input', use: '#1', input: 'size', expression: '2in' };
    for (const [asked, now, written] of [
        [renamed, page(1), true],
        [sized, page(), true],
        // A shape written before it: `#1` is another object now.
        [sized, page(1), false],
    ] as const) {
        const {
            context,
            changes,
            asked: wanted,
            land,
        } = owned(reading('3', page()), reading('4', now));
        const seen = (context.state().model.publishing as Read).graph;
        const pending = write(context, asked, seen);
        const first = await Promise.race([wanted.then(() => 'read'), pending]);
        assert.equal(first, 'read', 'it waits for the reading');
        land();
        const outcome = await pending;
        assert.deepEqual(
            outcome,
            written ? { kind: 'ok' } : { kind: 'refused', reason: say('canvas.select-again') },
        );
        assert.deepEqual(changes, written ? [[asked, '1', '4']] : []);
    }
});

test('Add and Delete Page, an object drawn and a picture replaced are planned on the reading at the session’s revision by the keys they name', async () => {
    // The page `@page1` as the press read it, with one shape; now with another written on it,
    // which leaves the page's name standing.
    const pageOne = (more: number) => ({
        ...(page(more) as object),
        owners: [{ kind: 'page', id: '' }],
    });
    const drawn = { kind: 'graphic-edit', operation: 'create', pageId: '@page1' };
    for (const [asked, now, written] of [
        [{ asked: { kind: 'page-create', pageId: '@page1' } }, pageOne(1), true],
        [{ keys: ['@page1'], plan: () => drawn, again: 'canvas.draw-again' }, pageOne(1), true],
        // A page written before it: `@page1` may be another page now.
        [
            { keys: ['@page1'], plan: () => drawn, again: 'canvas.draw-again' },
            {
                ...pageOne(0),
                owners: [
                    { kind: 'page', id: '' },
                    { kind: 'page', id: '' },
                ],
            },
            false,
        ],
        [
            { asked: { kind: 'page-create', pageId: '@page1' } },
            {
                ...pageOne(0),
                owners: [
                    { kind: 'page', id: 'cover' },
                    { kind: 'page', id: '' },
                ],
            },
            false,
        ],
    ] as const) {
        const {
            context,
            changes,
            asked: wanted,
            land,
        } = owned(reading('3', pageOne(0)), reading('4', now));
        const seen = (context.state().model.publishing as Read).graph;
        const pending = spec('object.change').run!(context, { ...asked, seen });
        const first = await Promise.race([wanted.then(() => 'read'), pending]);
        assert.equal(first, 'read', 'it waits for the reading');
        land();
        const why = 'again' in asked ? asked.again : 'canvas.select-again';
        assert.deepEqual(
            await pending,
            written ? { kind: 'ok' } : { kind: 'refused', reason: say(why) },
        );
        const change = 'asked' in asked ? asked.asked : drawn;
        assert.deepEqual(changes, written ? [[change, '1', '4']] : []);
    }
});

test('a change planned at the session’s revision is planned on that reading, and its own refusal is said', async () => {
    const { context, changes, asked, land, read } = owned(
        reading('3', page()),
        reading('4', page(1)),
    );
    const planned: unknown[] = [];
    const plan = (graph: unknown) => {
        planned.push(graph);
        throw refusal('publishing.page-gone');
    };
    const pending = spec('object.change').run!(context, { keys: ['cover'], plan, seen: null });
    void asked.then(land);
    assert.deepEqual(await pending, { kind: 'refused', reason: say('publishing.page-gone') });
    assert.deepEqual(planned, [read.publishing.graph], 'planned on the reading landed');
    assert.equal(changes.length, 0);
});

test('a change whose reading meets another in flight waits for it, never refused for it', async () => {
    const { context, changes, read, asked, land } = owned(
        reading('3', page()),
        reading('4', page()),
    );
    // The session refuses a second reading while the page's own is in flight, as it does.
    const { queries } = context.services;
    const reads = queries.publishing.bind(queries);
    let refusedOnce = false;
    queries.publishing = async () => {
        if (refusedOnce) return reads();
        refusedOnce = true;
        throw refusal('editor.still-updating');
    };
    read.subject = object('post');
    const pending = run('object.delete', context);
    void asked.then(land);
    assert.deepEqual(await pending, { kind: 'ok' });
    assert.equal(refusedOnce, true, 'the first reading was refused');
    assert.deepEqual(changes, [[{ kind: 'page-tree', action: 'delete', ids: ['post'] }, '1', '4']]);
});
