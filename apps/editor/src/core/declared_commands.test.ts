import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState, Snapshot } from '../protocol';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import { declaredCommands } from './declared_commands';

test('problems read current declarations from the graph and redraw once when it arrives', async () => {
    const { store, writers } = createStore(initialState());
    const key = { document: 'd', revision: '2', publication: 'p', libraryGeneration: 3 };
    const current = {
        document: key.document,
        revision: key.revision,
        libraryGeneration: key.libraryGeneration,
        artifact: {
            publication: key.publication,
            revision: key.revision,
            generation: '1',
            url: '',
        },
    } as Snapshot;
    const commands = [{ name: 'greet', options: ['who'] }];
    const graph = { commands } as PublishingState;
    const read = declaredCommands({ current, store });
    let count = 0;
    const redraw = () => count++;
    assert.deepEqual(read(redraw), []);
    for (const other of [
        { revision: '1' },
        { publication: 'q' },
        { document: 'e' },
        { libraryGeneration: 2 },
    ]) {
        writers.model.set({ publishing: { key: { ...key, ...other }, graph } });
        await Promise.resolve();
        assert.deepEqual(read(redraw), []);
        assert.equal(count, 0);
    }
    writers.model.set({ publishing: { key, graph } });
    await Promise.resolve();
    assert.equal(count, 1);
    assert.deepEqual(read(redraw), commands);
    writers.model.set({ publishing: { key, graph } });
    await Promise.resolve();
    assert.equal(count, 1);
    current.libraryGeneration = 4;
    assert.deepEqual(read(redraw), []);
    current.libraryGeneration = 5;
    writers.model.set({ publishing: { key: { ...key, libraryGeneration: 5 }, graph } });
    await Promise.resolve();
    assert.equal(count, 1);
    assert.deepEqual(read(redraw), commands);
});
