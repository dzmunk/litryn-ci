import { test } from 'node:test';
import assert from 'node:assert/strict';
import { ChangeRefused } from '../core/session_publishing';
import { objectPropertySpecs } from './object_property_commands';
import type { CommandContext } from './registry';

const run = (id: string, context: CommandContext, arg: unknown) =>
    objectPropertySpecs.find((spec) => spec.id === id)!.run!(context, arg);

const graph = {
    outcome: 0,
    values: [],
    images: [],
    graphics: [],
    frames: [{ generated: false, id: 'lead', node: 2, columns: 1, columnBalance: false }],
};

/** A context reading `graph` for document 1, whose session records each change, refuses as told
 * and reports the fit `fit`. */
function setup(refuse = false, fit?: { outcome: string; added: number }) {
    const changes: unknown[] = [];
    const notes: string[] = [];
    const session = {
        current: { document: '1', revision: '4', fit },
        pending: [],
        busy: false,
        wantedRender: false,
        renderSchedule: { pending: false },
        disconnected: false,
        waitSlot: async () => {},
        changePublishing: async (intent: unknown, document: string, revision: string) => {
            if (refuse) throw new ChangeRefused('refused');
            changes.push([intent, document, revision]);
        },
    };
    const context = {
        state: () => ({
            selection: { subject: null },
            model: { publishing: { key: { document: '1', revision: '3' }, graph } },
        }),
        notify: (text: string) => notes.push(text),
        services: {
            session,
            input: { continuation: { active: false }, interrupt() {} },
            source: { composing: false },
            publication: { frame: {}, upToDate: () => true },
            onPage: () => false,
        },
    } as unknown as CommandContext;
    return { context, changes, notes };
}
const set = (field: string, value: string, document = '1') => ({
    key: 'lead',
    document,
    field,
    value,
});

test("an object's field is one change at the session's revision", async () => {
    const { context, changes } = setup();
    assert.deepEqual(await run('object.set', context, set('fill', 'black')), { kind: 'ok' });
    assert.deepEqual(changes, [
        [{ kind: 'box-edit', box: 'lead', field: 'fill', value: 'black' }, '1', '4'],
    ]);
});

test('an object field cannot follow a new selection or revision while loading', async () => {
    for (const move of ['selection', 'revision']) {
        const { context, changes } = setup();
        const state = context.state;
        let subject = { key: 'lead' };
        Object.assign(context, { state: () => ({ ...state(), selection: { subject } }) });
        const pending = run('object.set', context, set('fill', 'black'));
        if (move === 'selection') subject = { key: 'next' };
        else Object.assign(context.services.session.current!, { revision: '5' });
        assert.equal((await pending)?.kind, 'refused');
        assert.equal(changes.length, 0);
    }
});

test('a field refused before the session, or for another document, changes nothing', async () => {
    const { context, changes } = setup();
    for (const arg of [set('width', '-1in'), set('columns', '0'), set('x', '1in', '2')]) {
        const outcome = await run('object.set', context, arg);
        assert.equal((outcome as { kind: string }).kind, 'refused', JSON.stringify(arg));
    }
    const other = await run('object.set', context, { ...set('x', '1in'), key: 'gone' });
    assert.equal((other as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 0);
});

test("the session's refusal of a box option says what the option takes", async () => {
    const { context } = setup(true);
    const outcome = (await run('object.set', context, set('stroke-width', '2'))) as {
        reason: string;
    };
    assert.match(outcome.reason, /stroke/i);
});

test('Fit Frame and Add Frames say what they did', async () => {
    const fit = setup(false, { outcome: 'unchanged', added: 0 });
    await run('frame.fit', fit.context, { key: 'lead', document: '1' });
    assert.deepEqual(fit.changes, [
        [{ kind: 'frame-fit', frame: 'lead', action: 'fit' }, '1', '4'],
    ]);
    assert.match(fit.notes[0]!, /already/);
    const extend = setup(false, { outcome: 'extended', added: 2 });
    await run('story.extend', extend.context, { key: 'lead', document: '1' });
    assert.match(extend.notes[0]!, /2 pages/);
});

test("a thread's new order is one change of its story", async () => {
    const { context, changes } = setup();
    await run('story.thread', context, { story: 'body', order: ['b', 'a'], document: '1' });
    assert.deepEqual(changes, [
        [{ kind: 'frame-thread', story: 'body', order: ['b', 'a'] }, '1', '4'],
    ]);
});

test("a shape's place is planned on the graph at the session's revision, read again", async () => {
    const shape = {
        id: 'post',
        node: 5,
        page: 0,
        shape: 'rectangle',
        lengths: ['1', '1', '1', '1'].map((n) => ({ numerator: n, denominator: '1' })),
        rgb: [0, 0, 0],
    };
    const held = { outcome: 0, pages: [{ id: 'p' }], graphics: [shape], images: [], values: [] };
    // The source moved on: the shape is 2in wide now.
    const now = {
        ...held,
        graphics: [
            {
                ...shape,
                lengths: shape.lengths.map((q, i) => (i === 2 ? { ...q, numerator: '2' } : q)),
            },
        ],
    };
    const { context, changes } = setup();
    let model = { key: { document: '1', revision: '3' }, graph: held };
    let reads = 0;
    Object.assign(context, {
        state: () => ({ selection: { subject: null }, model: { publishing: model } }),
        events: { emit() {} },
    });
    Object.assign(context.services, {
        queries: {
            publishing: async () => {
                reads++;
                model = { key: { document: '1', revision: '4' }, graph: now };
            },
        },
    });
    const outcome = await run('object.set', context, {
        key: 'post',
        document: '1',
        field: 'x',
        value: '2in',
    });
    assert.deepEqual(outcome, { kind: 'ok' });
    assert.equal(reads, 1);
    const [[intent, , revision]] = changes as [
        [{ lengths: { numerator: string }[] }, string, string],
    ];
    assert.deepEqual(
        intent.lengths.map((q) => q.numerator),
        ['2', '1', '2', '1'],
        'the width the source has now is kept',
    );
    assert.equal(revision, '4');
});

test('one group field names exactly the object selected on the current publication', async () => {
    const { context, changes } = setup();
    const at = { document: '1', revision: '4', publication: '' };
    const subject = {
        kind: 'object',
        group: true,
        key: '#0',
        page: 1,
        publication: '',
        what: 'Group',
    };
    const selection = { subject };
    const publishing = { key: at, graph: { outcome: 0, nodes: [{ kind: 'group' }] } };
    context.state = () => ({ selection, model: { publishing } }) as never;
    const arg = { at, subject, field: 'shadow', part: 'effect', value: true };
    assert.deepEqual(await run('group.set', context, arg), { kind: 'ok' });
    assert.deepEqual(changes, [
        [
            {
                kind: 'page-tree',
                action: 'set',
                ids: ['#0'],
                field: 'shadow',
                part: 'effect',
                value: true,
            },
            '1',
            '4',
        ],
    ]);
    // The ordinal is reused while the command waits for admission.
    const pending = run('group.set', context, arg);
    selection.subject = { ...subject };
    assert.equal(((await pending) as { kind: string }).kind, 'refused');
    selection.subject = subject;
    publishing.key = { ...at, revision: '5' };
    assert.equal(((await run('group.set', context, arg)) as { kind: string }).kind, 'refused');
    publishing.key = at;
    publishing.graph.nodes[0].kind = 'image';
    assert.equal(((await run('group.set', context, arg)) as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 1);
});

test('a transform requires the same authored leaf, publication and field', async () => {
    const { context, changes } = setup();
    const at = { document: '1', revision: '4', publication: '' };
    const subject = { kind: 'object', key: 'lead', page: 1, publication: '', what: 'Frame' };
    const selection = { subject };
    const publishing = {
        key: at,
        graph: {
            ...graph,
            owners: [{ kind: 'page' }],
            nodes: [{}, {}, { kind: 'frame', owner: 0, parent: null }],
        },
    };
    const events: unknown[] = [];
    Object.assign(context, { events: { emit: (...args: unknown[]) => events.push(args) } });
    context.state = () => ({ selection, model: { publishing } }) as never;
    const value = { numerator: '90', denominator: '1', negative: false };
    const transform = (field = 'rotation') =>
        run('object.transform', context, { at, subject, field, value });
    await transform();
    const intent = {
        kind: 'page-tree',
        action: 'transform',
        ids: ['lead'],
        field: 'rotation',
        value,
    };
    assert.deepEqual(changes, [[intent, '1', '4']]);
    assert.deepEqual(events, [['object-change', intent]]);
    await transform('mask');
    selection.subject = { ...subject };
    await transform();
    selection.subject = subject;
    publishing.key = { ...at };
    await transform();
    publishing.key = at;
    publishing.graph.nodes[2].kind = 'instance';
    await transform();
    assert.equal(changes.length, 1);
    assert.equal(events.length, 1);
});

test('style and mask follow one selected leaf on one reading only', async () => {
    const { context, changes } = setup();
    const at = { document: '1', revision: '4', publication: '' };
    const subject = { kind: 'object', key: 'lead', page: 1, publication: '', what: 'Frame' };
    const selection = { subject };
    const publishing = { key: at, graph: { ...graph, nodes: [{}, {}, { kind: 'frame' }] } };
    context.state = () => ({ selection, model: { publishing } }) as never;
    const set = (field: string, value: string | null) =>
        run('object.appearance', context, { at, subject, field, value });
    await set('style', 'boxed');
    await set('mask', 'fade');
    await set('mask', null);
    assert.deepEqual(changes, [
        [
            {
                kind: 'page-tree',
                action: 'set',
                ids: ['lead'],
                field: 'style',
                value: 'boxed',
                part: undefined,
            },
            '1',
            '4',
        ],
        [{ kind: 'page-tree', action: 'mask', ids: ['lead'], name: 'fade' }, '1', '4'],
        [{ kind: 'page-tree', action: 'mask', ids: ['lead'], value: null }, '1', '4'],
    ]);
    const held = set('style', null);
    selection.subject = { ...subject };
    assert.equal(((await held) as { kind: string }).kind, 'refused');
    selection.subject = subject;
    publishing.key = { ...at };
    assert.equal(((await set('mask', null)) as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 3);
});

test('a decoration changes only its entry wrap on the held publication', async () => {
    const { context, changes } = setup();
    const at = { document: '1', revision: '4', publication: '' };
    const subject = {
        kind: 'object',
        key: '',
        decoration: 0,
        page: 1,
        publication: '',
        what: 'Decoration',
    };
    const selection = { subject };
    const node = { kind: 'instance', artwork: 0, use: false, values: { wrap: 'bounds' } };
    const publishing = { key: at, graph: { outcome: 0, nodes: [node] } };
    context.state = () => ({ selection, model: { publishing } }) as never;
    const set = (field: string) =>
        run('object.wrap', context, { subject, at, field, value: 'jump' });
    assert.deepEqual(await set('wrap'), { kind: 'ok' });
    assert.deepEqual(changes, [
        [
            {
                kind: 'page-tree',
                action: 'set',
                ids: ['#0'],
                field: 'wrap',
                value: 'jump',
                part: undefined,
            },
            '1',
            '4',
        ],
    ]);
    assert.equal(((await set('style')) as { kind: string }).kind, 'refused');
    const pending = set('wrap');
    selection.subject = { ...subject };
    assert.equal(((await pending) as { kind: string }).kind, 'refused');
    selection.subject = subject;
    node.use = true;
    assert.equal(((await set('wrap')) as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 1);
});

test('relative turns recheck the selected group after admission and refuse a matrix', async () => {
    const { context, changes } = setup();
    const at = { document: '1', revision: '4', publication: '' };
    const subject = {
        kind: 'object',
        key: '#0',
        group: true,
        page: 1,
        publication: '',
        what: 'Group',
    };
    const selection = { subject };
    const node = {
        kind: 'group',
        effects: { matrix: false },
        values: { rotation: { numerator: '1', denominator: '3', negative: false } },
    };
    const publishing = { key: at, graph: { ...graph, nodes: [node] } };
    context.state = () =>
        ({ session: { document: '1' }, selection, model: { publishing } }) as never;
    const cmd = objectPropertySpecs.find((s) => s.id === 'object-menu.rotate-right')!;
    assert.equal(cmd.enabled!(context.state()), true);
    const pending = cmd.run!(context, undefined);
    selection.subject = { ...subject };
    assert.equal(((await pending) as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 0);
    await cmd.run!(context, undefined);
    assert.deepEqual(changes, [
        [
            {
                kind: 'page-tree',
                action: 'set',
                ids: ['#0'],
                field: 'rotation',
                part: undefined,
                value: { numerator: '269', denominator: '3', negative: true },
            },
            '1',
            '4',
        ],
    ]);
    node.effects.matrix = true;
    assert.notEqual(cmd.enabled!(context.state()), true);
});
