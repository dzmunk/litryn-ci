import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState, type Subject } from '../../state/slices';
import { createStore } from '../../state/store';
import { onChosenInText } from './in_text_outline';

const task = () => new Promise((resolve) => setTimeout(resolve, 0));

test('an object in text is chosen when its key is, not when it is read again under a new publication', async () => {
    const { store, writers } = createStore(initialState());
    let chosen = 0;
    onChosenInText(store, () => ++chosen);
    const shown = async (subject: Subject) => {
        writers.selection.set({ subject });
        await task();
        return chosen;
    };
    const rectangle = { key: 'text 0', what: 'Rectangle', page: 1 };
    assert.equal(await shown({ kind: 'in-text', ...rectangle, publication: '1' }), 1);
    assert.equal(await shown({ kind: 'in-text', ...rectangle, publication: '2' }), 1, 'read again');
    assert.equal(
        await shown({ kind: 'made', ...rectangle, key: 'text 1', source: null, publication: '2' }),
        2,
        'one a call made',
    );
    assert.equal(await shown({ kind: 'nothing' }), 2);
    assert.equal(await shown({ kind: 'in-text', ...rectangle, publication: '2' }), 3, 'again');
});
