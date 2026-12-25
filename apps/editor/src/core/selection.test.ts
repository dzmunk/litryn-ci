import { test } from 'node:test';
import assert from 'node:assert/strict';
import { type InTextSubject, initialState, type ObjectSubject } from '../state/slices';
import { createStore } from '../state/store';
import { createSelection, objectSubject } from './selection';

const fact = { disabled: false, reason: '', pressed: false };
const ready = {
    state: 'ready',
    caret: false,
    strong: fact,
    emphasis: fact,
    underline: fact,
    strike: fact,
    superscript: fact,
    subscript: fact,
} as const;
const frame = (publication: string, key = 'f1'): ObjectSubject => ({
    kind: 'object',
    key,
    what: 'Text frame',
    page: 1,
    publication,
});

test('the latest choice of text or object is the subject', () => {
    const { store, writers } = createStore(initialState());
    const selection = createSelection(writers.selection);
    const subject = () => store.get().selection.subject;
    assert.deepEqual(subject(), { kind: 'nothing' });
    selection.formats({ state: 'busy' });
    assert.deepEqual(subject(), { kind: 'text', page: false }, 'a text range');
    selection.formats(ready);
    selection.object(frame('p1'));
    assert.deepEqual(subject(), frame('p1'), 'an object chosen after the text');
    selection.formats(ready);
    assert.deepEqual(subject(), frame('p1'), 'the same text state again takes nothing back');
    selection.formats({ state: 'busy' });
    assert.deepEqual(subject(), { kind: 'text', page: false }, 'another text range');
    selection.object(frame('p2'));
    assert.deepEqual(
        subject(),
        { kind: 'text', page: false },
        'the same object read again stays behind',
    );
    selection.object(frame('p2'), true);
    assert.deepEqual(subject(), frame('p2'), 'the same object selected again');
    selection.formats({ state: 'busy' });
    selection.formats({ state: 'none' });
    assert.deepEqual(subject(), frame('p2'), 'without text, the object re-resolved');
    selection.object(null);
    assert.deepEqual(subject(), { kind: 'nothing' }, 'an object no longer there');
});

test('the page Properties shows is written once per change, beside the subject', () => {
    const { store, writers } = createStore(initialState());
    const selection = createSelection(writers.selection);
    let writes = 0;
    store.watch(
        (s) => s.selection,
        () => ++writes,
    );
    selection.page('cover');
    selection.page('cover');
    assert.equal(store.get().selection.page, 'cover');
    assert.equal(writes, 1);
    selection.object(frame('p1'), true);
    assert.equal(store.get().selection.page, 'cover');
    assert.equal(store.get().selection.subject.kind, 'object');
});

test('a caret on the page makes text the subject until an object is chosen', () => {
    const { store, writers } = createStore(initialState());
    const selection = createSelection(writers.selection);
    const subject = () => store.get().selection.subject;
    selection.object(frame('p1'));
    selection.caret(true);
    assert.deepEqual(subject(), { kind: 'text', page: true }, 'a caret on the page');
    selection.object(frame('p1'));
    assert.deepEqual(
        subject(),
        { kind: 'text', page: true },
        'an object read again stays behind the caret',
    );
    selection.object(frame('p1'), true);
    assert.deepEqual(subject(), frame('p1'), 'an object chosen takes the subject');
    selection.caret(true);
    selection.caret(false);
    selection.object(null);
    assert.deepEqual(subject(), { kind: 'nothing' }, 'no caret and no object');
});

test("Source's caret makes text the subject until the page or an object takes it", () => {
    const { store, writers } = createStore(initialState());
    const selection = createSelection(writers.selection);
    const subject = () => store.get().selection.subject;
    selection.object(frame('p1'), true);
    selection.source();
    assert.deepEqual(subject(), { kind: 'text', page: false }, 'a caret in Source');
    selection.object(frame('p1'));
    assert.deepEqual(subject(), { kind: 'text', page: false }, 'an object read again stays behind');
    selection.caret(true);
    selection.caret(false);
    assert.deepEqual(subject(), frame('p1'), 'the page took the text, then let it go');
    selection.source();
    selection.object(frame('p1'), true);
    assert.deepEqual(subject(), frame('p1'), 'an object chosen takes the subject');
});

test('a page chosen in Pages is the subject: the text and the object let go', () => {
    const { store, writers } = createStore(initialState());
    const selection = createSelection(writers.selection);
    selection.formats({ state: 'busy' });
    selection.caret(true);
    selection.page('cover', true);
    assert.deepEqual(store.get().selection.subject, { kind: 'nothing' });
    assert.equal(store.get().selection.page, 'cover');
    selection.object(frame('p1'), true);
    selection.page('cover', true);
    assert.deepEqual(store.get().selection.subject, { kind: 'nothing' }, 'the same page again');
});

test("Source's caret placed while the page shows one makes Source's text the subject", () => {
    const { store, writers } = createStore(initialState());
    const selection = createSelection(writers.selection);
    const subject = () => store.get().selection.subject;
    selection.caret(true);
    assert.deepEqual(subject(), { kind: 'text', page: true }, 'the page’s caret');
    selection.source();
    assert.deepEqual(subject(), { kind: 'text', page: false }, 'then Source’s, the page’s kept');
    selection.caret(true);
    assert.deepEqual(subject(), { kind: 'text', page: true }, 'the page takes it back');
});

test('a format state read for the range standing takes nothing from a subject chosen since', () => {
    const { store, writers } = createStore(initialState());
    const selection = createSelection(writers.selection);
    const subject = () => store.get().selection.subject;
    // Undo selects the restored text in Source; the person then opens Document Settings.
    selection.page('cover', true);
    // The range's state, read once the session is free (or Source's focus given back).
    selection.formats({ state: 'busy' }, false);
    selection.formats(ready, false);
    assert.deepEqual(subject(), { kind: 'nothing' }, 'the document stays the subject');
    selection.formats({ state: 'none' }, false);
    selection.formats({ state: 'busy' });
    assert.deepEqual(subject(), { kind: 'text', page: false }, 'a range the person chose');
});

test('an object in text chosen is the subject until text or another object is chosen', () => {
    const { store, writers } = createStore(initialState());
    const selection = createSelection(writers.selection);
    const subject = () => store.get().selection.subject;
    const inText = (publication: string, key = 'body 0'): InTextSubject => ({
        kind: 'in-text',
        key,
        what: 'Rectangle',
        page: 1,
        publication,
    });
    selection.object(frame('p1'), true);
    selection.inText(inText('p1'), true);
    assert.deepEqual(subject(), inText('p1'), 'chosen over the frame');
    selection.object(frame('p1'));
    selection.object(null);
    assert.deepEqual(subject(), inText('p1'), "the canvas's re-reads take nothing back");
    selection.inText(inText('p2', 'body 1'));
    assert.deepEqual(subject(), inText('p1'), 'a re-read of another object changes nothing');
    selection.inText(inText('p2'));
    assert.deepEqual(subject(), inText('p2'), 'the same one read under a new publication');
    selection.formats({ state: 'busy' });
    assert.deepEqual(subject(), { kind: 'text', page: false }, 'a text range');
    selection.inText(inText('p2'), true);
    assert.deepEqual(subject(), inText('p2'), 'chosen again over the text');
    selection.object(frame('p2'), true);
    assert.deepEqual(subject(), frame('p2'), 'a frame chosen');
    selection.inText(inText('p2'), true);
    selection.inText(null);
    assert.deepEqual(subject(), frame('p2'), 'gone from the reading: the frame stays');
    selection.inText(inText('p2'), true);
    selection.page('cover', true);
    assert.deepEqual(subject(), { kind: 'nothing' }, 'a page chosen');
});

test('Layers offers style on a placed artwork use on its page only', () => {
    const graph = {
        outcome: 0,
        pages: [{ id: 'here' }, { id: 'there' }],
        nodes: [{ kind: 'instance', use: true, artwork: 0 }],
        layers: [{ node: 0, page: 0 }],
        owners: [{ id: 'badge' }],
        frames: [],
        graphics: [],
        images: [],
    };
    const selected = (page: string) => objectSubject(graph as never, '#0', 'p', page);
    assert.equal(selected('here')?.artworkUse, true);
    assert.equal(selected('there'), null);
    graph.owners[0].id = '@spread1';
    assert.equal(selected('here'), null);
    graph.nodes[0].use = false;
    assert.equal(selected('here'), null);
});
