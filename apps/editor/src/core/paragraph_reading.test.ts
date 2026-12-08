import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import { paragraphReader } from './paragraph_reading';

// align from the style (3), hyphenate written on the paragraph (4); the second field mixed.
const settings = { paragraphs: 1, outcome: 0, scopes: [3, 4], mixed: 2, scopeMixed: 0 };

/** A session whose readings wait until released, one per call, and a page holding `target`. */
function setup() {
    const asked: { target: readonly string[]; release: (reply: unknown) => void }[] = [];
    const session = {
        current: { document: '1', revision: '1', artifact: { publication: 'p1' } },
        pending: [] as unknown[],
        queryParagraph: (_document: string, _revision: string, target: readonly string[]) =>
            new Promise((release) => asked.push({ target, release })),
    };
    const page = { target: ['a'] as string[] | null, idle: true, typedAt: 0 };
    const { store, writers } = createStore(initialState());
    const reader = paragraphReader(
        {
            session: session as never,
            page: {
                target: () => page.target,
                idle: () => page.idle,
                typedAt: () => page.typedAt,
            },
            model: writers.model,
            graph: () => null,
        },
        20,
    );
    return { session, page, store, read: reader.now, follow: reader.follow, asked };
}

test('a reading names the selection, revision and publication, with each field’s supplier', async () => {
    const { store, read, asked } = setup();
    const reading = read();
    assert.deepEqual(asked[0]!.target, ['a']);
    asked[0]!.release({ status: 0, composition: settings });
    assert.deepEqual(await reading, settings);
    const held = store.get().model.paragraph!;
    assert.deepEqual(
        [held.document, held.revision, held.publication, held.target],
        ['1', '1', 'p1', ['a']],
    );
    assert.deepEqual(held.fields.align, { supplier: 3, mixed: false, mixedSupplier: false });
    assert.deepEqual(held.fields.hyphenate, { supplier: 4, mixed: true, mixedSupplier: false });
    assert.deepEqual(await read(), settings, 'held for the same selection');
    assert.equal(asked.length, 1);
});

test('the last reading stands while another selection is read; a moved one is never written', async () => {
    const { store, page, read, asked } = setup();
    const first = read();
    asked[0]!.release({ status: 0, composition: settings });
    await first;
    const shown = store.get().model.paragraph;
    page.target = ['b'];
    const second = read();
    assert.equal(store.get().model.paragraph, shown, 'the last reading stands meanwhile');
    page.target = ['c'];
    asked[1]!.release({ status: 0, composition: settings });
    assert.equal(await second, null, 'the selection moved on');
    assert.equal(store.get().model.paragraph, shown);
});

/** A page selection's tokens with the native target and the caret's stop. */
const tokens = (target: string, stop: string, revision: string) => [
    '7',
    '1',
    revision,
    '1',
    'p1',
    '1',
    '0',
    target,
    stop,
    stop,
];

test('typing in one paragraph reads it again once typing rests; another paragraph at once', async () => {
    const { session, page, store, read, follow, asked } = setup();
    page.target = tokens('4', '10', '1');
    const first = read();
    asked[0]!.release({ status: 0, composition: settings });
    await first;
    // Three keys typed: each a revision, the caret in the same target.
    for (const revision of ['2', '3', '4']) {
        page.typedAt = performance.now();
        session.current = { ...session.current, revision };
        page.target = tokens('4', String(8 + Number(revision)), revision);
        follow();
    }
    assert.equal(asked.length, 1, 'no reading while typing');
    assert.equal(store.get().model.paragraph!.revision, '1', 'the last reading stands');
    await new Promise((resolve) => setTimeout(resolve, 40));
    assert.equal(asked.length, 2, 'one reading once typing rests');
    assert.deepEqual(asked[1]!.target, tokens('4', '12', '4'));
    asked[1]!.release({ status: 0, composition: settings });
    await read();
    assert.equal(store.get().model.paragraph!.revision, '4');
    // The caret moved to another paragraph: read at once.
    page.target = tokens('5', '0', '4');
    follow();
    assert.equal(asked.length, 3);
    assert.deepEqual(asked[2]!.target, tokens('5', '0', '4'));
    asked[2]!.release({ status: 0, composition: settings });
    await read();
    // An edit that was not typed (a Properties field) is read at once in the same paragraph.
    page.typedAt = performance.now() - 1000;
    session.current = { ...session.current, revision: '5' };
    page.target = tokens('5', '0', '5');
    follow();
    assert.equal(asked.length, 4);
});

test('no page selection, unfinished input or pending source asks nothing', async () => {
    const { session, page, read, asked } = setup();
    page.target = null;
    assert.equal(await read(), null);
    page.target = ['a'];
    page.idle = false;
    assert.equal(await read(), null);
    page.idle = true;
    session.pending = [{}];
    assert.equal(await read(), null);
    assert.equal(asked.length, 0);
});

test('a refused reading says why and holds no settings', async () => {
    const { store, read, asked } = setup();
    const reading = read();
    asked[0]!.release({ status: 409 });
    assert.equal(await reading, null);
    assert.match(store.get().model.paragraph!.refused, /could not be read/);
});
