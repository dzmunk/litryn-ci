import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import { styleReader } from './style_reading';

/** A session whose readings of a style wait until released, by style. */
function setup() {
    const release: Record<string, (reply: unknown) => void> = {};
    const session = {
        current: { document: '1', revision: '1', source: '', libraryGeneration: 1 },
        pending: [],
        asked: 0,
        queryStyle: (_document: string, _revision: string, style: string) =>
            new Promise((done) => {
                session.asked++;
                release[style] = done;
            }),
        queryLibraries: () => Promise.resolve('{}'),
    };
    const { store, writers } = createStore(initialState());
    const library = { id: 'house.body', base: null, written: {}, external: ['font-size'] };
    const key = { document: '1', revision: '1', libraryGeneration: 1 };
    const read = styleReader({
        session: session as never,
        graph: () => ({ key, graph: { fonts: [], styles: [library] } }) as never,
        model: writers.model,
    });
    const reply = { status: 0, composition: { scopes: [], specified: 0, revealable: 0 } };
    return {
        store,
        read,
        session,
        key,
        library,
        answer: (style: string) => release[style]!(reply),
    };
}

test('a style follows its library, even when the document itself has not changed', async () => {
    const { store, read, session, key, library, answer } = setup();
    const style = library.id;
    const first = read(style);
    answer(style);
    await first;
    assert.deepEqual(store.get().model.style?.external?.[style], ['font-size']);
    await read(style);
    assert.equal(session.asked, 1, 'kept for the same library');
    session.current.libraryGeneration++;
    await read(style);
    assert.equal(session.asked, 1, 'wait for the new graph');
    key.libraryGeneration++;
    library.external = ['leading'];
    const late = read(style);
    assert.equal(session.asked, 2, 'the held reading no longer applies');
    session.current.libraryGeneration++;
    key.libraryGeneration++;
    answer(style);
    await late;
    assert.equal(store.get().model.style?.libraryGeneration, 1, 'late reading ignored');
    library.external = ['tracking'];
    const fresh = read(style);
    answer(style);
    await fresh;
    assert.equal(store.get().model.style?.libraryGeneration, 3);
    assert.deepEqual(store.get().model.style?.external?.[style], ['tracking']);
});

test('the style asked for last is the one shown, whichever is answered last', async () => {
    const { store, read, answer } = setup();
    const caption = read('caption');
    const body = read('body');
    answer('body');
    await body;
    assert.equal(store.get().model.style?.style, 'body');
    answer('caption');
    await caption;
    assert.equal(store.get().model.style?.style, 'body');
    // Shown again, it is read again.
    const again = read('caption');
    answer('caption');
    await again;
    assert.equal(store.get().model.style?.style, 'caption');
});
