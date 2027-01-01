import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { Snapshot } from '../protocol';
import {
    chosenKey,
    initialState,
    type InTextSubject,
    type MadeSubject,
    type TextObject,
} from '../state/slices';
import { createStore } from '../state/store';
import { currentTextObjects, madeSubject, shownTextObjects } from './text_objects';
import { textObjectsReader } from './text_objects_reading';

const rect: TextObject = {
    story: 'body',
    figure: 0,
    page: 0,
    command: 'rectangle',
    free: true,
    inLine: false,
    align: 'center',
    sized: true,
    outlined: false,
    source: [6, 40],
    options: [['anchor', 'free', 18]],
};

function fixture() {
    const { store, writers } = createStore(initialState());
    const session = {
        current: { document: 'd', revision: 'r1', artifact: { publication: 'p1' } } as {
            document: string;
            revision: string;
            artifact: { publication: string } | null;
        } | null,
        pending: [] as unknown[],
        asked: 0,
        reply: JSON.stringify({ objects: [rect] }),
        queryTextObjects(document: string, revision: string): Promise<Snapshot> {
            this.asked++;
            assert.deepEqual([document, revision], ['d', 'r1']);
            return Promise.resolve({ status: 0, objects: this.reply } as unknown as Snapshot);
        },
    };
    const chosen: (InTextSubject | MadeSubject | null)[] = [];
    const read = textObjectsReader({
        session: session as never,
        model: writers.model,
        chosen: {
            key: () => chosenKey(store.get().selection.subject),
            follow: (o) => chosen.push(o),
        },
    });
    return { store, writers, session, read, chosen };
}

test('a publication painting no object in text is not asked, and has none', async () => {
    const { store, session, read } = fixture();
    await read(false);
    assert.equal(session.asked, 0);
    assert.deepEqual(store.get().model.textObjects?.objects, []);
    await read(true);
    assert.equal(session.asked, 1, 'asked once a page paints one');
    assert.deepEqual(store.get().model.textObjects?.objects, [rect]);
    await read(true);
    await read(false);
    assert.equal(session.asked, 1, 'read once per publication');
});

test('one reading at a time per publication, written only while it is current', async () => {
    const { store, session, read } = fixture();
    await Promise.all([read(), read()]);
    assert.equal(session.asked, 1, 'the reading under way is awaited');
    assert.deepEqual(currentTextObjects(store.get(), session.current), [rect]);
    const otherLibrary = { ...session.current!, libraryGeneration: 1 };
    assert.equal(currentTextObjects(store.get(), otherLibrary), null, 'the library changed');
    session.current = { document: 'd', revision: 'r1', artifact: { publication: 'p2' } };
    const reading = read();
    session.current = { document: 'd', revision: 'r1', artifact: { publication: 'p3' } };
    await reading;
    assert.equal(store.get().model.textObjects?.key.publication, 'p1', 'overtaken: not written');
    session.pending.push({});
    await read();
    assert.equal(session.asked, 2, 'nothing asked while input is pending');
});

test('the store shows the objects read for its document, revision and publication', async () => {
    const { store, writers, read } = fixture();
    await read();
    assert.equal(shownTextObjects(store.get()), null, 'the store not yet mirrored');
    writers.session.set({ document: 'd', revision: 'r1' });
    writers.publication.set({ id: 'p1' });
    assert.deepEqual(shownTextObjects(store.get()), [rect]);
    writers.publication.set({ id: 'p2' });
    assert.equal(shownTextObjects(store.get()), null, 'another publication');
});

test('the object in text selected follows each reading', async () => {
    const { writers, session, read, chosen } = fixture();
    await read();
    assert.deepEqual(chosen, [], 'nothing selected');
    writers.selection.set({
        subject: { kind: 'in-text', key: 'body 0', what: 'Rectangle', page: 1, publication: 'p1' },
    });
    session.current = { document: 'd', revision: 'r1', artifact: { publication: 'p2' } };
    await read();
    assert.deepEqual(chosen.at(-1), {
        kind: 'in-text',
        key: 'body 0',
        what: 'Rectangle',
        page: 1,
        publication: 'p2',
    });
    session.reply = JSON.stringify({ objects: [] });
    session.current = { document: 'd', revision: 'r1', artifact: { publication: 'p3' } };
    await read();
    assert.equal(chosen.at(-1), null, 'no longer there');
});

test('a list and a drawing never inherit the other selection when their indices coincide', async () => {
    const list = { ...rect, command: 'contents' };
    for (const [first, next] of [
        [list, rect],
        [rect, list],
        [list, list],
    ]) {
        const { writers, session, read, chosen } = fixture();
        session.reply = JSON.stringify({ objects: [first] });
        await read();
        writers.selection.set({
            subject: { kind: 'in-text', key: 'body 0', what: 'Object', page: 1, publication: 'p1' },
        });
        session.current = { document: 'd', revision: 'r1', artifact: { publication: 'p2' } };
        session.reply = JSON.stringify({ objects: [next] });
        await read();
        assert.equal(chosen.at(-1), null);
    }
});

test('objects a call made or another file writes are read apart, and followed while chosen', async () => {
    const { store, writers, session, read, chosen } = fixture();
    const plate = { story: 'body', figure: 1, page: 2, generated: true, command: 'plate' };
    session.reply = JSON.stringify({
        objects: [
            rect,
            { ...plate, source: [50, 56] },
            { ...plate, story: 'part', figure: 0, file: 'lib/part.litryn' },
        ],
    });
    await read();
    const reading = store.get().model.textObjects!;
    assert.deepEqual(reading.objects, [rect], 'only the objects written are objects in text');
    assert.deepEqual(reading.made, [
        { story: 'body', figure: 1, page: 2, command: 'plate', source: [50, 56], file: '' },
        {
            story: 'part',
            figure: 0,
            page: 2,
            command: 'plate',
            source: null,
            file: 'lib/part.litryn',
        },
    ]);
    writers.selection.set({ subject: madeSubject(reading.made![0]!, 'p1') });
    session.current = { document: 'd', revision: 'r1', artifact: { publication: 'p2' } };
    await read();
    assert.deepEqual(chosen.at(-1), {
        kind: 'made',
        key: 'body 1',
        what: 'plate',
        source: [50, 56],
        file: '',
        page: 3,
        publication: 'p2',
    });
    session.reply = JSON.stringify({ objects: [rect] });
    session.current = { document: 'd', revision: 'r1', artifact: { publication: 'p3' } };
    await read();
    assert.equal(chosen.at(-1), null, 'no longer drawn');
});
