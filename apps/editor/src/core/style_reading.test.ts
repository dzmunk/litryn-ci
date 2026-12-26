import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import { styleReader } from './style_reading';

/** A session whose readings of a style wait until released, by style. */
function setup() {
    const release: Record<string, (reply: unknown) => void> = {};
    const session = {
        current: { document: '1', revision: '1', source: '' },
        pending: [],
        queryStyle: (_document: string, _revision: string, style: string) =>
            new Promise((done) => (release[style] = done)),
        queryLibraries: () => Promise.resolve('{}'),
    };
    const { store, writers } = createStore(initialState());
    const read = styleReader({
        session: session as never,
        graph: () =>
            ({
                key: { document: '1', revision: '1' },
                graph: { fonts: [], styles: [] },
            }) as never,
        model: writers.model,
    });
    const reply = { status: 0, composition: { scopes: [], specified: 0, revealable: 0 } };
    return { store, read, answer: (style: string) => release[style]!(reply) };
}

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
