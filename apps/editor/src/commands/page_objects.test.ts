import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createEvents } from '../state/events';
import type { PublishingState } from '../protocol';
import { listenToPageObjects } from './page_objects';

test('arranging waits for Layers and never follows a changed object, page, graph or publication', async () => {
    for (const move of ['none', 'object', 'page', 'graph', 'publication']) {
        const events = createEvents();
        let selection = {
            kind: 'object' as const,
            key: 'lead',
            what: 'Text frame',
            page: 1,
            publication: 'p1',
        };
        let page = 'cover',
            graph = {} as PublishingState,
            publication = 'p1';
        const changes: string[] = [];
        listenToPageObjects(events, {
            graph: () => graph,
            subject: () => selection,
            page: () => page,
            publication: () => publication,
            object: () => undefined,
            remove: () => undefined,
            change: async () => false,
            clear: () => {
                throw Error('Arranging cannot delete');
            },
            layers: async () => ({
                perform: async (action, keys) => {
                    changes.push(action, ...keys);
                    return '';
                },
            }),
        });
        const pending = new Promise<string>((done) =>
            events.emit('object-action', { action: 'front', done }),
        );
        if (move === 'object') selection = { ...selection, key: 'other' };
        if (move === 'graph') graph = {} as PublishingState;
        if (move === 'page') page = 'inside';
        if (move === 'publication') publication = 'p2';
        assert.equal((await pending) === '', move === 'none', move);
        assert.deepEqual(changes, move === 'none' ? ['front', 'lead'] : [], move);
    }
});
