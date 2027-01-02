import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createEvents } from '../state/events';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import { createRegistry, type CommandContext } from './registry';
import { textMenuSpecs } from './text_menu_commands';

test('the text menu asks for its turn on the page in the task of its right click', () => {
    const { store, writers } = createStore(initialState());
    const asked: unknown[] = [];
    const context = {
        services: {
            input: {
                inTurn: (_run: unknown, options: unknown) => {
                    asked.push(options);
                    return Promise.resolve(null);
                },
                asksCaret() {},
            },
        },
        events: createEvents(),
        state: () => store.get(),
        notify() {},
    } as unknown as CommandContext;
    const registry = createRegistry(textMenuSpecs, context, store, writers.feedback);
    void registry.run('text.context-menu', { x: 1, y: 2, back() {} });
    // Asked before anything is awaited: a key pressed after the right click (Escape) comes after
    // the menu's turn, which it gives up with the press.
    assert.deepEqual(asked, [{ onPage: true }]);
});
