import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState, type Subject } from '../../state/slices';
import { createStore } from '../../state/store';
import type { PublishingState } from '../../protocol';
import { chosenPage, watchInText } from './in_text_outline';

const task = () => new Promise((resolve) => setTimeout(resolve, 0));

const rectangle = { key: 'text 0', what: 'Rectangle', page: 2 };

test('an object in text is chosen anew when its key is, not when it is read again under a new publication', async () => {
    const { store, writers } = createStore(initialState());
    const runs: string[] = [];
    watchInText(store, (anew) => void runs.push(anew ? 'chosen' : 'read again'));
    const shown = async (subject: Subject) => {
        runs.length = 0;
        writers.selection.set({ subject });
        await task();
        return runs.join();
    };
    assert.equal(await shown({ kind: 'in-text', ...rectangle, publication: '1' }), 'chosen');
    assert.equal(await shown({ kind: 'in-text', ...rectangle, publication: '2' }), 'read again');
    assert.equal(
        await shown({
            kind: 'made',
            ...rectangle,
            key: 'text 1',
            source: null,
            file: 'a',
            publication: '2',
        }),
        'chosen',
        'one a call made',
    );
    assert.equal(await shown({ kind: 'nothing' }), '');
    assert.equal(await shown({ kind: 'in-text', ...rectangle, publication: '2' }), 'chosen');
});

test('the page of the object in text chosen is told by the pages read with it alone', () => {
    const { store, writers } = createStore(initialState());
    const graph = { pages: [{ id: 'cover' }, { id: '@page2' }] } as unknown as PublishingState;
    assert.equal(chosenPage(store, graph, '1'), undefined, 'none chosen');
    writers.selection.set({ subject: { kind: 'in-text', ...rectangle, publication: '1' } });
    assert.equal(chosenPage(store, graph, '1'), '@page2');
    assert.equal(chosenPage(store, graph, '2'), undefined, 'pages of another publication');
    assert.equal(chosenPage(store, null, '1'), undefined, 'no pages read');
});
