import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState, type Formats, type FormatFact, type Subject } from './slices';
import { steadyFormats } from './steady_formats';
import { createStore } from './store';

const task = () => new Promise((resolve) => setTimeout(resolve, 0));
const fact = (pressed: boolean): FormatFact => ({ disabled: false, reason: '', pressed });
const onPage: Subject = { kind: 'text', page: true };
const armed: Formats = {
    state: 'ready',
    caret: true,
    strong: fact(true),
    emphasis: fact(false),
    underline: fact(false),
    strike: fact(false),
    superscript: fact(false),
    subscript: fact(false),
};

function setup() {
    const { store, writers } = createStore(initialState());
    writers.publication.set({ current: true });
    writers.selection.set({ formats: armed, subject: onPage });
    const rereads: number[] = [];
    const live = { working: false };
    const show = steadyFormats(
        (next) => writers.selection.set({ formats: next }),
        store,
        () => live.working,
        () => rereads.push(1),
    );
    return { store, writers, show, rereads, live };
}

test('an unknown state read while a typed key lands keeps Strong armed and enabled', async () => {
    const { store, writers, show, rereads } = setup();
    writers.session.set({ pending: 1 });
    await task();
    show({ state: 'none' }, false);
    show({ state: 'busy' }, false);
    assert.equal(store.get().selection.formats, armed, 'the armed state stays shown');
    writers.session.set({ pending: 0 });
    await task();
    assert.equal(rereads.length, 1, 'the selection is read again once the edit has landed');
    show({ state: 'none' }, false);
    assert.deepEqual(store.get().selection.formats, { state: 'none' }, 'a settled state shows');
});

test('a reading or a person’s choice replaces the shown state during an edit', () => {
    const { store, writers, show } = setup();
    writers.session.set({ busy: true });
    const read: Formats = { ...armed, strong: fact(false) };
    show(read, false);
    assert.equal(store.get().selection.formats, read, 'a reading shows at once');
    show({ state: 'busy' }, true);
    assert.deepEqual(store.get().selection.formats, { state: 'busy' }, 'a chosen range shows');
});

test('with nothing in flight an unknown state shows at once', async () => {
    const { store, show, rereads } = setup();
    show({ state: 'none' }, false);
    assert.deepEqual(store.get().selection.formats, { state: 'none' });
    await task();
    assert.equal(rereads.length, 0, 'nothing held, nothing read again');
});

test('work the store has not yet copied holds the state, read again at the next page', async () => {
    const { store, writers, show, rereads, live } = setup();
    live.working = true;
    show({ state: 'none' }, false);
    assert.equal(store.get().selection.formats, armed, 'held while the session works');
    live.working = false;
    writers.publication.set({ id: 'p2' });
    await task();
    assert.equal(rereads.length, 1, 'the new page reads the selection again');
});

test('a selection made after another keeps the states shown until its own are read', () => {
    const { store, writers, show } = setup();
    show({ state: 'busy' }, false);
    assert.equal(store.get().selection.formats, armed, 'no grey between two readings');
    const read: Formats = { ...armed, caret: false, strong: fact(false) };
    show(read, false);
    assert.equal(store.get().selection.formats, read, 'its own reading shows');
    writers.selection.set({ formats: { state: 'none' } });
    show({ state: 'busy' }, false);
    assert.deepEqual(store.get().selection.formats, { state: 'busy' }, 'nothing read yet to keep');
});

test('while work is in flight, a selection still being read stays being read', async () => {
    const { store, writers, show, rereads } = setup();
    writers.selection.set({ formats: { state: 'busy' } });
    writers.session.set({ busy: true });
    await task();
    show({ state: 'none' }, false);
    assert.deepEqual(store.get().selection.formats, { state: 'busy' }, 'none is not known yet');
    show({ state: 'busy' }, false);
    assert.deepEqual(store.get().selection.formats, { state: 'busy' }, 'still being read');
    writers.session.set({ busy: false });
    await task();
    assert.equal(rereads.length, 1, 'read again once the session is free');
    const read: Formats = { ...armed, caret: false };
    show(read, false);
    assert.equal(store.get().selection.formats, read, 'its reading shows');
});

test('while work is in flight a reading shows at once, and none stands where none was', async () => {
    const { store, writers, show } = setup();
    writers.selection.set({ formats: { state: 'busy' } });
    writers.publication.set({ current: false });
    await task();
    const read: Formats = { ...armed, caret: false, strong: fact(false) };
    show(read, false);
    assert.equal(store.get().selection.formats, read, 'a reading is never held');
    writers.selection.set({ formats: { state: 'none' } });
    show({ state: 'none' }, false);
    assert.deepEqual(store.get().selection.formats, { state: 'none' }, 'nothing selected stays so');
});
