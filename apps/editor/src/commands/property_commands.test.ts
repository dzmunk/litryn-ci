import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createQueriesService } from '../core/queries';
import { ChangeRefused } from '../core/session_publishing';
import { Refusal } from '../messages/say';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import { currentGraph, propertySpecs } from './property_commands';
import type { CommandContext } from './registry';

const run = (id: string, context: CommandContext, arg: unknown) =>
    propertySpecs.find((spec) => spec.id === id)!.run!(context, arg);

/** A context whose session records each change and refuses when told to. */
function setup(refuse: string | null = null) {
    const changes: unknown[] = [];
    const context = {
        services: {
            session: {
                current: { document: '1', revision: '4' },
                pending: [],
                busy: false,
                wantedRender: false,
                renderSchedule: { pending: false },
                disconnected: false,
                waitSlot: async () => {},
                changePublishing: async (intent: unknown, document: string, revision: string) => {
                    if (refuse)
                        throw refuse === 'no' ? new ChangeRefused(refuse) : new Refusal(refuse);
                    changes.push([intent, document, revision]);
                },
            },
            input: { continuation: { active: false }, interrupt() {} },
            source: { composing: false },
            publication: { frame: {}, upToDate: () => true },
            onPage: () => false,
        },
    } as unknown as CommandContext;
    return { context, changes };
}

test('a document field is one change at the revision it runs on', async () => {
    const { context, changes } = setup();
    const outcome = await run('document.set-property', context, { field: 'title', value: 'A' });
    assert.deepEqual(outcome, { kind: 'ok' });
    assert.deepEqual(changes, [
        [{ kind: 'document-identity', field: 'title', value: 'A' }, '1', '4'],
    ]);
});

test('a grid is points, with or without pt; anything else is refused before the session', async () => {
    const { context, changes } = setup();
    await run('document.set-property', context, { field: 'baseline-grid', value: '24pt' });
    await run('document.set-property', context, { field: 'baseline-grid-start', value: ' 6.5 ' });
    assert.deepEqual(
        changes.map((c) => (c as [{ value: string }])[0].value),
        ['24', '6.5'],
    );
    const outcome = await run('document.set-property', context, {
        field: 'baseline-grid',
        value: '2mm',
    });
    assert.equal((outcome as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 2);
});

test('a refusal names the field kind; a book says where its settings are', async () => {
    const plain = await run('document.set-property', setup('no').context, {
        field: 'author',
        value: 'x',
    });
    assert.match((plain as { reason: string }).reason, /256 characters/);
    const book = await run('document.set-property', setup('In a book, open book.litryn').context, {
        field: 'author',
        value: 'x',
    });
    assert.equal((book as { reason: string }).reason, 'In a book, open book.litryn');
});

test('a change needs a graph for the current revision and library', async () => {
    const { store, writers } = createStore(initialState());
    const session = {
        current: {
            document: '1',
            revision: '1',
            libraryGeneration: 3,
            source: '',
            artifact: { publication: '9' },
        },
        pending: [] as unknown[],
        waitSlot: async () => {},
        queryPublishing: async () => {
            session.current = next ?? session.current;
            return { status: 0, publishing: { outcome: 0, styles: [] } };
        },
    };
    let next: typeof session.current | null = null;
    const queries = createQueriesService({
        session: session as never,
        page: {
            target: () => null,
            idle: () => true,
            typedAt: () => 0,
            caret: () => null,
            keep() {},
            story: () => null,
        },
        model: writers.model,
        chosen: { key: () => null, follow: () => {} },
    });
    await queries.publishing();
    assert.deepEqual(store.get().model.publishing?.key, {
        document: '1',
        revision: '1',
        libraryGeneration: 3,
        publication: '9',
    });
    const graph = store.get().model.publishing!.graph;
    session.current.libraryGeneration++;
    const context = {
        services: { session, queries },
        state: store.get,
    } as unknown as CommandContext;
    assert.notEqual(await currentGraph(context, '1'), graph, 'a library edit requires a new graph');
    assert.equal(store.get().model.publishing?.key.libraryGeneration, 4);
    next = { ...session.current, revision: '2' };
    writers.model.set({ publishing: null });
    await queries.publishing();
    assert.equal(store.get().model.publishing, null, 'a newer revision drops the reading');
});
