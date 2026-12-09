import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createEvents } from './events';
import { initialState } from './slices';
import { createStore } from './store';

const task = () => new Promise((resolve) => setTimeout(resolve, 0));

test('a watcher renders now, then once per task whose writes changed its value', async () => {
    const { store, writers } = createStore(initialState());
    const seen: (string | null)[] = [];
    store.watch(
        (s) => s.session.revision,
        (v) => seen.push(v),
    );
    writers.session.set({ revision: '1' });
    writers.session.set({ revision: '2' });
    assert.deepEqual(seen, [null], 'nothing before the task ends');
    await task();
    assert.deepEqual(seen, [null, '2'], 'one render for both writes');
    writers.session.set({ revision: '2' });
    writers.publication.set({ id: 'p' });
    await task();
    assert.deepEqual(seen, [null, '2'], 'unchanged value, no render');
});

test('a write that changes nothing replaces no slice', () => {
    const { store, writers } = createStore(initialState());
    const before = store.get().session;
    writers.session.set({ name: '' });
    assert.equal(store.get().session, before);
    writers.session.set({ name: 'a.litryn' });
    assert.notEqual(store.get().session, before);
});

test('a transaction is seen whole', async () => {
    const { store, writers } = createStore(initialState());
    const seen: string[] = [];
    store.watch(
        (s) => `${s.session.revision}/${s.publication.revision}`,
        (v) => seen.push(v),
    );
    store.transaction(() => {
        writers.session.set({ revision: '3' });
        writers.publication.set({ revision: '3' });
    });
    await task();
    assert.deepEqual(seen, ['null/null', '3/3']);
});

test('an unsubscribed watcher renders no more', async () => {
    const { store, writers } = createStore(initialState());
    let renders = 0;
    const stop = store.watch(
        (s) => s.session.name,
        () => renders++,
    );
    stop();
    writers.session.set({ name: 'b' });
    await task();
    assert.equal(renders, 1);
});

test('events reach their consumers synchronously and report whether any consumed them', () => {
    const events = createEvents();
    const seen: string[] = [];
    assert.equal(events.emit('focus-source'), false);
    const off = events.on('open-dialog', (name) => seen.push(name));
    assert.equal(events.emit('open-dialog', 'about'), true);
    assert.deepEqual(seen, ['about']);
    off();
    assert.equal(events.emit('open-dialog', 'about'), false);
});
