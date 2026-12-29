import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import type { TypedFormat } from '../protocol';
import type { CaretPlace } from '../state/slices';
import { paragraphReader } from './paragraph_reading';
import type { ParagraphAsked } from './session_queries';

// align from the style (3), hyphenate written on the paragraph (4); the second field mixed.
const settings = { paragraphs: 1, outcome: 0, scopes: [3, 4], mixed: 2, scopeMixed: 0 };
const REST = 20;

/** A session whose readings wait until released, one per call, a page holding `target` in
 * `story`, and the story list `listed` holds. */
function setup() {
    const asked: {
        target: readonly string[];
        caret: CaretPlace | null;
        also: ParagraphAsked;
        release: (reply: unknown) => void;
    }[] = [];
    const session = {
        current: { document: '1', revision: '1', artifact: { publication: 'p1' } },
        pending: [] as unknown[],
        queryParagraph: (also: ParagraphAsked) =>
            new Promise((release) =>
                asked.push({ target: also.target, caret: also.caret, also, release }),
            ),
    };
    const page = {
        target: ['a'] as string[] | null,
        idle: true,
        typedAt: 0,
        caret: null as CaretPlace | null,
        story: '',
    };
    const listed = { stories: [] as { id: string }[], styles: [] };
    const { store, writers } = createStore(initialState());
    const reader = paragraphReader(
        {
            session: session as never,
            page: {
                target: () => page.target,
                idle: () => page.idle,
                typedAt: () => page.typedAt,
                caret: () => page.caret,
                keep: (chosen) => void (page.caret = { ...page.caret!, chosen }),
                story: () => page.story || null,
            },
            model: writers.model,
            graph: () => ({ key: { document: '1' }, graph: listed }) as never,
        },
        REST,
    );
    const { now: read, follow, choose } = reader;
    return { session, page, store, read, follow, choose, asked, listed };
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

test('the same selection reads its typography again after a library edit', async () => {
    const { session, store, read, asked } = setup();
    Object.assign(session.current, { libraryGeneration: 0 });
    const first = read();
    asked[0]!.release({ status: 0, composition: settings });
    await first;
    Object.assign(session.current, { libraryGeneration: 1 });
    const fresh = read();
    assert.equal(asked.length, 2);
    asked[1]!.release({ status: 0, composition: settings });
    await fresh;
    assert.equal(store.get().model.paragraph?.libraryGeneration, 1);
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

test('a reading holds the link and the table the caret stands in', async () => {
    const { store, page, read, asked } = setup();
    const link = 'intro';
    const linked = read();
    const table = { header: true };
    asked[0]!.release({ status: 0, composition: settings, link, table });
    await linked;
    const { paragraph } = store.get().model;
    assert.deepEqual([paragraph!.link, paragraph!.table], [link, table]);
    page.target = ['b'];
    const refused = read();
    asked[1]!.release({ status: 3, composition: null });
    await refused;
    const none = store.get().model.paragraph!;
    assert.deepEqual([none.link, none.table, !!none.refused], [null, null, true]);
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

test('typing in one paragraph reads it again once typing rests; another paragraph at once', async ({
    mock,
}) => {
    mock.timers.enable({ apis: ['Date', 'setTimeout'], now: 1000 });
    mock.method(performance, 'now', () => Date.now());
    const { session, page, store, read, follow, asked } = setup();
    page.target = tokens('4', '10', '1');
    const first = read();
    asked[0]!.release({ status: 0, composition: settings });
    await first;
    // Three keys typed: each a revision, the caret in the same target.
    for (const revision of ['2', '3', '4']) {
        mock.timers.tick(5);
        page.typedAt = performance.now();
        session.current = { ...session.current, revision };
        page.target = tokens('4', String(8 + Number(revision)), revision);
        follow();
    }
    assert.equal(asked.length, 1, 'no reading while typing');
    assert.equal(store.get().model.paragraph!.revision, '1', 'the last reading stands');
    mock.timers.tick(REST - 1);
    assert.equal(asked.length, 1, 'the wait starts again with the last key');
    mock.timers.tick(1);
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

test('typing in Source reads its caret’s paragraph once typing rests; a change made elsewhere at once', async ({
    mock,
}) => {
    mock.timers.enable({ apis: ['Date', 'setTimeout'], now: 1000 });
    mock.method(performance, 'now', () => Date.now());
    const { session, page, read, follow, asked } = setup();
    const at = (offset: number) => ['source', String(offset), String(offset)];
    page.target = at(10);
    const first = read();
    asked[0]!.release({ status: 0, composition: settings });
    await first;
    page.typedAt = performance.now();
    session.current = { ...session.current, revision: '2' };
    page.target = at(11);
    follow();
    assert.equal(asked.length, 1, 'no reading while typing');
    mock.timers.tick(REST - 1);
    assert.equal(asked.length, 1, 'the caret is still within its typing interval');
    mock.timers.tick(1);
    assert.deepEqual(asked[1]!.target, at(11), 'read once typing rests');
    asked[1]!.release({ status: 0, composition: settings });
    await read();
    session.current = { ...session.current, revision: '3' };
    follow();
    assert.equal(asked.length, 3, 'the caret stands, the document changed under it');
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

test('a reading asks besides for the story its selection stands in, when the list holds it', () => {
    const { page, read, asked, listed } = setup();
    listed.stories.push({ id: 'notes' }, { id: '@@frame3' });
    page.story = 'notes';
    void read();
    assert.equal(asked[0]!.also.story, 'notes');
    asked[0]!.release({ status: 0, composition: settings });
    // A name no question can give (a frame's own text), one the list lacks, or none: not asked.
    for (const story of ['@@frame3', 'other', '']) {
        page.target = [story];
        page.story = story;
        void read();
        assert.equal(asked[asked.length - 1]!.also.story, undefined, story);
    }
});

test('a reading whose selection moved on is never asked when its turn comes', async () => {
    const { session, page, store, read, asked } = setup();
    const reading = read();
    const { fresh } = asked[0]!.also;
    assert.equal(fresh?.(), true, 'the selection stands');
    page.target = ['b'];
    assert.equal(fresh?.(), false, 'another selection');
    page.target = ['a'];
    session.pending = [{}];
    assert.equal(fresh?.(), false, 'source pending');
    // Never asked: the session answers nothing, and nothing is written.
    asked[0]!.release(null);
    assert.equal(await reading, null);
    assert.equal(store.get().model.paragraph, null);
});

test('a refused reading says why and holds no settings', async () => {
    const { store, read, asked } = setup();
    const reading = read();
    asked[0]!.release({ status: 409 });
    assert.equal(await reading, null);
    assert.match(store.get().model.paragraph!.refused, /could not be read/);
});

const strong: TypedFormat = { wrapper: 0, on: true },
    red: TypedFormat = { bound: { field: 'color', value: 'red' } };
const words = { mixed: [], given: [], effective: {}, caret: true, empty: false, marks: 1 };

/** A caret whose text is read, `chosen` chosen there. */
async function atCaret(chosen: readonly TypedFormat[] = []) {
    const c = setup();
    c.page.caret = { at: 'here', chosen };
    const reading = c.read();
    c.asked[0]!.release({ status: 0, composition: settings, text: { ...words, idle: [] } });
    await reading;
    return c;
}

test('the page’s caret is read with what is chosen there, which stays unless it changes nothing', async () => {
    const { page, store, choose, asked } = await atCaret([strong]);
    assert.deepEqual(asked[0]!.caret, { at: 'here', chosen: [strong] });
    assert.deepEqual(store.get().model.paragraph!.text!.marks, 1);
    const chosen = choose([strong, red]);
    assert.deepEqual(asked[1]!.caret!.chosen, [strong, red]);
    assert.deepEqual(page.caret!.chosen, [strong], 'chosen once it is read');
    asked[1]!.release({ status: 0, composition: settings, text: { ...words, idle: [0] } });
    assert.equal(await chosen, '');
    assert.deepEqual(page.caret!.chosen, [red], 'Strong changes nothing there');
    assert.deepEqual(store.get().model.paragraph!.caret!.chosen, [red]);
});

test('a choice made at a caret is asked while that caret stands, before what it chose is read', async () => {
    const { page, choose, asked } = await atCaret([strong]);
    const chosen = choose([strong, red]);
    const { fresh } = asked[1]!.also;
    assert.equal(fresh?.(), true, 'the caret stands, though what it chose is not yet read there');
    page.caret = { ...page.caret!, at: 'there' };
    assert.equal(fresh?.(), false, 'the caret moved on');
    asked[1]!.release(null);
    assert.equal(await chosen, null, 'never asked once it moved on');
});

test('what cannot be written at a caret is refused in words, and what was chosen stays', async () => {
    const { page, store, choose, asked } = await atCaret([strong]);
    const held = store.get().model.paragraph;
    const chosen = choose([strong, red]);
    asked[1]!.release({
        status: 0,
        composition: settings,
        text: { caret: true, refused: 0, problem: 3035 },
    });
    assert.match((await chosen)!, /does not take this value/);
    assert.deepEqual(page.caret!.chosen, [strong]);
    assert.equal(store.get().model.paragraph, held);
});

test('a caret that has moved on takes nothing, and one whose text takes none drops it', async () => {
    const { page, store, read, choose, asked } = await atCaret();
    const chosen = choose([red]);
    page.target = ['b'];
    asked[1]!.release({ status: 0, composition: settings, text: words });
    assert.equal(await chosen, null);
    page.caret = { at: 'there', chosen: [red] };
    const reading = read();
    const barred = { caret: true, refused: 1, problem: 0 };
    asked[2]!.release({ status: 0, composition: settings, text: barred });
    await new Promise((resolve) => setTimeout(resolve, 0));
    assert.deepEqual(asked[3]!.caret, { at: 'there', chosen: [] });
    asked[3]!.release({ status: 0, composition: settings, text: words });
    assert.deepEqual(await reading, settings);
    assert.deepEqual(store.get().model.paragraph!.caret!.chosen, []);
});

test('Source’s caret has no text typed on the page', async () => {
    const { store, read, asked } = setup();
    const reading = read();
    asked[0]!.release({ status: 0, composition: settings, text: words });
    await reading;
    assert.equal(store.get().model.paragraph!.text, null);
});
