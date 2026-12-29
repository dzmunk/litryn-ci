import { test } from 'node:test';
import assert from 'node:assert/strict';
import { say } from '../messages/say';
import { heldReading, reading } from '../testing/held_reading';
import { objectPropertySpecs } from './object_property_commands';
import type { CommandContext } from './registry';

const run = (id: string, context: CommandContext, arg?: unknown) =>
    objectPropertySpecs.find((spec) => spec.id === id)!.run!(context, arg);

const turn = (numerator: string) => ({ numerator, denominator: '3', negative: false });
/** A page with a group (#0) holding the text frame `lead` (#2), the group turned `rotation`, and
 * a decoration (#3) drawn from an artwork. */
const page = (rotation: string, id = '') => ({
    outcome: 0,
    values: [],
    images: [],
    graphics: [],
    owners: [{ kind: 'page', id: 'cover' }],
    frames: [{ generated: false, id: 'lead', node: 2, columns: 1, columnBalance: false }],
    nodes: [
        {
            kind: 'group',
            owner: 0,
            parent: null,
            id,
            effects: { matrix: false },
            values: { rotation: turn(rotation) },
        },
        {},
        { kind: 'frame', owner: 0, parent: null, id: 'lead', values: {} },
        {
            kind: 'instance',
            owner: 0,
            parent: null,
            id: '',
            artwork: 0,
            use: false,
            values: { wrap: 'bounds' },
        },
    ],
});
const group = { kind: 'object', key: '#0', group: true, page: 1, publication: 'p', what: 'Group' };
const lead = { kind: 'object', key: 'lead', page: 1, publication: 'p', what: 'Text frame' };
const decoration = {
    kind: 'object',
    key: '',
    decoration: 3,
    page: 1,
    publication: 'p',
    what: 'Decoration',
};
const at = reading('3', null).key;

/** Each command a field or the Object menu runs on the page tree, its subject, what it is given
 * and what it writes on the graph the reading lands. */
const cases = [
    [
        'group.set',
        group,
        { field: 'shadow', part: 'effect', value: true },
        { action: 'set', ids: ['#0'], field: 'shadow', part: 'effect', value: true },
    ],
    [
        'object.transform',
        lead,
        { field: 'rotation', value: turn('9') },
        { action: 'transform', ids: ['lead'], field: 'rotation', value: turn('9') },
    ],
    [
        'object.appearance',
        lead,
        { field: 'style', value: 'boxed' },
        { action: 'set', ids: ['lead'], field: 'style', part: undefined, value: 'boxed' },
    ],
    [
        'object.appearance',
        lead,
        { field: 'mask', value: 'fade' },
        { action: 'mask', ids: ['lead'], name: 'fade' },
    ],
    [
        'object.wrap',
        decoration,
        { field: 'wrap', value: 'jump' },
        { action: 'set', ids: ['#3'], field: 'wrap', part: undefined, value: 'jump' },
    ],
    [
        'object.wrap',
        decoration,
        { field: 'wrap-gap', value: '3mm', edge: 'left' },
        {
            action: 'set',
            ids: ['#3'],
            field: 'wrap-gap',
            part: undefined,
            value: '3mm',
            edge: 'left',
        },
    ],
    // A quarter turn is worked out on the turn the reading has: 2/3 of a degree, not the 1/3 shown.
    [
        'object-menu.rotate-right',
        group,
        undefined,
        {
            action: 'set',
            ids: ['#0'],
            field: 'rotation',
            part: undefined,
            value: { numerator: '268', denominator: '3', negative: true },
        },
    ],
] as const;

test('a page-tree change pressed while its object is read again is written on it once the reading lands', async () => {
    for (const [id, subject, given, written] of cases) {
        const { context, changes, read, asked, land } = heldReading(
            reading('3', page('1')),
            reading('4', page('2')),
        );
        read.subject = subject;
        const pending = run(id, context, given && { subject, at, ...given });
        const first = await Promise.race([asked.then(() => 'read'), pending]);
        assert.equal(first, 'read', `${id}: it waits for the reading`);
        read.subject = { ...subject };
        read.subject = { ...lead, key: 'other' };
        assert.equal(changes.length, 0, `${id}: nothing is written while it is read`);
        land();
        assert.deepEqual(await pending, { kind: 'ok' }, id);
        assert.deepEqual(changes, [[{ kind: 'page-tree', ...written }, '1', '4']], id);
    }
});

test('a page-tree change is refused when its key may name another object, and writes nothing', async () => {
    // `#N` is kept while the tree keeps its shape: here a frame was written before each. The
    // text frame has no id, so it is `#2`.
    const unnamed = (graph: ReturnType<typeof page>) => ({
        ...graph,
        frames: [{ ...graph.frames[0]!, id: '' }],
        nodes: graph.nodes.map((n, i) => (i === 2 ? { ...n, id: '' } : n)),
    });
    const grown = (graph: ReturnType<typeof unnamed>) => ({
        ...graph,
        nodes: [...graph.nodes, { kind: 'frame', owner: 0, parent: null, id: 'new', values: {} }],
    });
    const frame = { ...lead, key: '#2' };
    for (const [id, subject, given] of [
        ['group.set', group, { field: 'shadow', part: 'effect', value: true }],
        ['object.transform', frame, { field: 'rotation', value: turn('9') }],
        ['object.appearance', frame, { field: 'style', value: 'boxed' }],
        ['object.wrap', decoration, { field: 'wrap', value: 'jump' }],
        ['object-menu.rotate-right', group, undefined],
    ] as const) {
        const { context, changes, read, land, asked } = heldReading(
            reading('3', unnamed(page('1'))),
            reading('4', grown(unnamed(page('1')))),
        );
        read.subject = subject;
        const pending = run(id, context, given && { subject, at, ...given });
        void asked.then(land);
        assert.deepEqual(
            await pending,
            { kind: 'refused', reason: say('canvas.select-again') },
            id,
        );
        assert.equal(changes.length, 0, id);
    }
});

test('a field its object no longer takes is refused', async () => {
    // The group became a picture: a group field has nothing to set.
    const picture = page('1');
    Object.assign(picture.nodes[0]!, { kind: 'image' });
    const { context, changes, read, land, asked } = heldReading(
        reading('3', page('1')),
        reading('4', picture),
    );
    read.subject = group;
    const pending = run('group.set', context, {
        subject: group,
        at,
        field: 'shadow',
        part: 'effect',
        value: true,
    });
    void asked.then(land);
    assert.equal(((await pending) as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 0);
});
