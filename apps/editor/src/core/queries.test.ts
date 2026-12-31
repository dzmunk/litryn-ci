import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import { createQueriesService, lazyParagraph } from './queries';

const settings = { outcome: 0, alignment: 1 };

/** A session whose composition readings wait until released, one per call. */
function setup() {
    const asked: { revision: string; release: (reply: unknown) => void }[] = [];
    const session = {
        current: { document: '1', revision: '1', artifact: { publication: 'p1' } },
        pending: [] as unknown[],
        queryPublishing: async () => ({}),
        queryComposition: (_document: string, revision: string) =>
            new Promise((release) => asked.push({ revision, release })),
        objectsAsked: 0,
        queryTextObjects() {
            this.objectsAsked++;
            return Promise.resolve({ status: 0, objects: '{"objects":[]}' });
        },
    };
    const { store, writers } = createStore(initialState());
    const queries = createQueriesService({
        session: session as never,
        page: {
            target: () => null,
            idle: () => true,
            typedAt: () => 0,
            caret: () => null,
            keep() {},
            story: () => null,
        },
        model: writers.model,
        chosen: { key: () => null, follow: () => {} },
    });
    return { session, store, queries, asked };
}

test('a composition reading is the slice’s only while its revision is current', async () => {
    const { session, store, queries, asked } = setup();
    const late = queries.composition();
    session.current = { ...session.current, revision: '2' };
    asked[0]!.release({ status: 0, composition: settings });
    assert.equal(await late, null, 'a reading of a revision since replaced');
    assert.equal(store.get().model.composition, null);
    const current = queries.composition();
    asked[1]!.release({ status: 0, composition: settings });
    assert.deepEqual(await current, settings);
    assert.equal(store.get().model.composition?.revision, '2');
});

test('a publishing graph read before a letter landed is never the slice’s', async () => {
    const { session, store, queries } = setup();
    const graph = { outcome: 0, styles: [] };
    let answer = (_: object) => {};
    session.queryPublishing = () => new Promise<object>((resolve) => (answer = resolve));
    const late = queries.publishing();
    // A letter lands while the answer is on its way: its reply makes revision 2 current.
    session.current = { ...session.current, revision: '2' };
    answer({ document: '1', revision: '1', status: 0, publishing: graph });
    await late;
    assert.equal(store.get().model.publishing, null, 'nothing shown from revision 1');
    session.queryPublishing = async () => ({
        document: '1',
        revision: '2',
        status: 0,
        publishing: graph,
    });
    Object.assign(session.current, { source: '' });
    await queries.publishing();
    assert.equal(store.get().model.publishing?.key.revision, '2', 'the current answer is');
});

test('a library edit invalidates an in-flight graph at the same document revision', async () => {
    const { session, store, queries } = setup();
    Object.assign(session.current, { source: '', libraryGeneration: 1 });
    const reply = { status: 0, publishing: { outcome: 0, styles: [] } };
    let answer = (_: object) => {};
    session.queryPublishing = () => new Promise<object>((resolve) => (answer = resolve));
    const late = queries.publishing();
    Object.assign(session.current, { libraryGeneration: 2 });
    answer(reply);
    await late;
    assert.equal(store.get().model.publishing, null, 'the old library never supplies this graph');
    session.queryPublishing = async () => reply;
    await queries.publishing();
    assert.equal(store.get().model.publishing?.key.libraryGeneration, 2);
});

test('a publication alone keeps the reading; the same revision is read once', async () => {
    const { session, queries, asked } = setup();
    const first = queries.composition();
    const again = queries.composition();
    asked[0]!.release({ status: 0, composition: settings });
    assert.equal(await first, await again);
    session.current = { ...session.current, artifact: { publication: 'p2' } };
    assert.deepEqual(await queries.composition(), settings, 'held for the revision');
    assert.equal(asked.length, 1);
});

test('a library edit refreshes composition and text objects even before the next paint', async () => {
    const { session, queries, asked, store } = setup();
    Object.assign(session.current, { libraryGeneration: 1 });
    await queries.textObjects();
    const old = queries.composition();
    Object.assign(session.current, { libraryGeneration: 2 });
    const fresh = queries.composition();
    assert.equal(asked.length, 2, 'the earlier request does not hold up the new one');
    asked[0]!.release({ status: 0, composition: settings });
    assert.equal(await old, null, 'the late response was for the old library');
    asked[1]!.release({ status: 0, composition: settings });
    assert.deepEqual(await fresh, settings);
    assert.equal(store.get().model.composition?.libraryGeneration, 2);
    await queries.textObjects();
    assert.equal(session.objectsAsked, 2);
    assert.equal(store.get().model.textObjects?.key.libraryGeneration, 2);
});

test('a refused or failed reading says why and is held until the publication changes', async () => {
    const { session, store, queries, asked } = setup();
    const refused = queries.composition();
    asked[0]!.release({ status: 0, composition: { ...settings, outcome: 7 } });
    assert.equal((await refused)?.outcome, 7);
    assert.match(store.get().model.composition!.refused, /could not be read/);
    assert.equal((await queries.composition())?.outcome, 7, 'held');
    assert.equal(asked.length, 1, 'not asked again for the same publication');
    session.current = { ...session.current, artifact: { publication: 'p2' } };
    const failed = queries.composition();
    assert.equal(asked.length, 2, 'asked again for a new publication');
    asked[1]!.release({ status: 3, composition: null });
    assert.equal(await failed, null);
    assert.match(store.get().model.composition!.refused, /could not be read/);
});

test('the objects in text are read once wanted, then again at each paint', async () => {
    const { session, store, queries } = setup();
    await queries.textObjects(true);
    assert.equal(session.objectsAsked, 0, 'a paint before they are wanted reads nothing');
    assert.equal(store.get().model.textObjects, null);
    await queries.textObjects();
    assert.equal(session.objectsAsked, 1, 'wanted: the reader loads and reads');
    session.current = { ...session.current, artifact: { publication: 'p2' } };
    await queries.textObjects(true);
    assert.equal(session.objectsAsked, 2, 'then each paint reads its publication');
    assert.equal(store.get().model.textObjects?.key.publication, 'p2');
});

test('a paragraph reader whose code could not load reads at the next reading wanted', async () => {
    const read = { paragraphs: 1, outcome: 0, scopes: [], mixed: 0, scopeMixed: 0 };
    let loads = 0;
    const reader = lazyParagraph(
        {
            session: {
                current: { document: '1', revision: '1', artifact: { publication: 'p1' } },
                pending: [],
                queryParagraph: async () => ({ status: 0, composition: read }),
            } as never,
            page: {
                target: () => ['a'],
                idle: () => true,
                typedAt: () => 0,
                caret: () => null,
                keep() {},
                story: () => null,
            },
            model: createStore(initialState()).writers.model,
            graph: () => null,
        },
        // A connection dropped at the first fetch of its code, back at the second.
        () =>
            ++loads === 1
                ? Promise.reject(Error('connection dropped'))
                : import('./paragraph_reading'),
    );
    assert.equal(await reader.now(), null, 'nothing read while its code cannot load');
    assert.deepEqual(await reader.now(), read, 'read at the next wish');
    assert.equal(loads, 2);
});
