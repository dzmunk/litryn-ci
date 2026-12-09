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
        disconnected: false,
        waitSlot: async () => {},
        changePublishing: async (intent: unknown, document: string, revision: string) => {
            if (refuse) throw new ChangeRefused('refused');
            changes.push([intent, document, revision]);
        },
    };
    const context = {
        state: () => ({ model: { publishing: { key: { document: '1', revision: '3' }, graph } } }),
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
