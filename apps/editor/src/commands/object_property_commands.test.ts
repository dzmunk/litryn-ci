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

/** A context reading `graph` for document 1 at the session's revision, whose session records each
 * change, refuses as told and reports the fit `fit`. */
function setup(refuse = false, fit?: { outcome: string; added: number }) {
    const changes: unknown[] = [];
    const read = {
        subject: null as unknown,
        publishing: { key: { document: '1', revision: '4' }, graph } as unknown,
    };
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
            selection: { subject: read.subject },
            model: { publishing: read.publishing },
        }),
        notify: (text: string) => notes.push(text),
        services: {
            session,
            input: { continuation: { active: false }, interrupt() {} },
            source: { composing: false },
            publication: { frame: {}, upToDate: () => true },
            onPage: () => false,
            queries: { publishing: async () => {} },
        },
    } as unknown as CommandContext;
    return { context, changes, notes, read };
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
