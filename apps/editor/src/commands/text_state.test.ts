import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { EditorState, Formats, ParagraphReading } from '../state/slices';
import { textSpecs } from './text_specs';

/** The state with the text whose reading is `read` selected. */
function reading(read: object | null, kind = 'text', formats: Formats = { state: 'none' }) {
    const paragraph = read && {
        state: {},
        target: ['4', '7', '7'],
        link: null,
        table: null,
        ...read,
    };
    return {
        session: { document: '1' },
        selection: { subject: { kind }, formats },
        model: { paragraph: paragraph as ParagraphReading | null },
    } as unknown as EditorState;
}
/** Which of a link's and a table's commands can act there. */
function offered(read: object | null, kind = 'text') {
    const state = reading(read, kind);
    return ['link.edit', 'link.remove', 'link.open', 'table.insert-row-below', 'table.delete']
        .concat('table.cell-rotation', 'table.merge-cells')
        .filter((id) => textSpecs.find((spec) => spec.id === id)!.available!(state) === true);
}
const LINKS = ['link.edit', 'link.remove', 'link.open'];
const TABLES = ['table.insert-row-below', 'table.delete', 'table.cell-rotation'];

test('a link’s and a table’s commands act where the reading finds one round the text', () => {
    const link = 'intro';
    assert.deepEqual(offered({}), []);
    assert.deepEqual(offered({ link }), LINKS);
    const table = { header: false };
    assert.deepEqual(offered({ table }), TABLES);
    assert.deepEqual(offered({ table, target: ['4', '7', '9'] }), [...TABLES, 'table.merge-cells']);
    assert.deepEqual(offered({ link, table }, 'object'), [], 'an object is chosen');
    assert.deepEqual(offered(null), [], 'nothing is read');
});

test('Header Row is ticked in a table with header rows', () => {
    const { checked } = textSpecs.find(({ id }) => id === 'table.header-row')!;
    const ticked = (read: object | null, kind?: string) => checked!(reading(read, kind));
    assert.equal(ticked({ table: { header: true } }), true);
    assert.equal(ticked({ table: { header: false } }), false);
    assert.equal(ticked({}), false, 'text in no table');
    assert.equal(ticked({ table: { header: true } }, 'object'), false, 'an object is chosen');
    assert.equal(ticked(null), false, 'nothing is read');
});

test('Keep Table Together is ticked in a table that stands whole', () => {
    const { checked } = textSpecs.find(({ id }) => id === 'table.keep-together')!;
    assert.equal(checked!(reading({ table: { header: false, whole: true } })), true);
    assert.equal(checked!(reading({ table: { header: false, whole: false } })), false);
    assert.equal(checked!(reading({})), false, 'text in no table');
});

test('of the ways a cell’s text can stand the one that all cells selected have is ticked', () => {
    const ways = ['upright', 'left', 'over', 'right'].map((way) => 'cell-rotation.' + way);
    const ticked = (read: object | null, kind?: string) =>
        ways.filter((id) =>
            textSpecs.find((spec) => spec.id === id)!.checked!(reading(read, kind)),
        );
    assert.deepEqual(ticked({ table: { header: false, turn: 0 } }), ['cell-rotation.upright']);
    assert.deepEqual(ticked({ table: { header: false, turn: 270 } }), ['cell-rotation.right']);
    assert.deepEqual(ticked({ table: { header: false, turn: null } }), [], 'they differ');
    assert.deepEqual(ticked({ table: { header: false, turn: 90 } }, 'object'), [], 'an object');
    assert.deepEqual(ticked({}), [], 'text in no table');
});

test('a place in Source that shows no text leaves the look to the command', () => {
    const all = [...LINKS, ...TABLES, 'table.merge-cells'];
    assert.deepEqual(offered({ state: null, target: ['source', '3', '3'] }), all);
    assert.deepEqual(offered({ state: null }), [], 'text the document makes on the page');
});

test('list and quote are switches, headings and Body Text ask which paragraphs can change', () => {
    const ids = [
        'insert.list',
        'insert.numbered-list',
        'insert.quote',
        'insert.heading-2',
        'paragraph.body-text',
    ];
    const specs = ids.map((id) => textSpecs.find((s) => s.id === id)!);
    const enabled = (state: EditorState) =>
        specs.filter((s) => s.available!(state) === true).map((s) => s.id);
    const pressed = (state: EditorState) =>
        specs.filter((s) => s.checked?.(state)).map((s) => s.id);
    const now = ['quote', 'numbered-list'];
    const can = ['quote', 'body'];
    const read = { kinds: { now, can } };
    assert.deepEqual(pressed(reading(read)), ['insert.numbered-list', 'insert.quote']);
    assert.deepEqual(enabled(reading(read)), ['insert.quote', 'paragraph.body-text']);
    assert.deepEqual(pressed(reading({ kinds: { now: [], can } })), [], 'only some in a quote');
    assert.deepEqual(pressed(reading(read, 'object')), [], 'an object was just chosen');
    assert.deepEqual(enabled(reading(read, 'object')), []);
    assert.deepEqual(
        enabled(reading({ state: null, target: ['source', '1', '1'] })),
        ids,
        'an unshown Source place is checked by the command',
    );
    assert.deepEqual(enabled(reading(null)), ids, 'a new reading is pending');
    const body = specs.at(-1)!;
    const named = reading({ kinds: { now: ['heading'], can: ['heading'], named: true } });
    assert.match(String(body.available!(named)), /This heading has a name/);
});

test('each mark reads its own availability, including scripts, only in text', () => {
    const off = { pressed: false, disabled: false, reason: '' };
    const ready: Formats = {
        state: 'ready',
        caret: true,
        strong: { ...off, pressed: true },
        emphasis: off,
        underline: off,
        strike: off,
        superscript: { ...off, disabled: true, reason: 'No script here' },
        subscript: { ...off, pressed: 'mixed' },
    };
    const enabled = (kind: string, formats: Formats) =>
        textSpecs
            .filter(
                (spec) =>
                    spec.id.startsWith('format.') &&
                    spec.available!(reading({}, kind, formats)) === true,
            )
            .map((spec) => spec.id);
    const busy = { state: 'busy' } as const;
    assert.equal(enabled('text', busy).length, 6, 'the commands wait for their own facts');
    assert.deepEqual(enabled('object', busy), [], 'an object has no caret');
    assert.deepEqual(enabled('object', ready), [], 'a reading for the previous subject');
    assert.deepEqual(enabled('text', { state: 'none' }), [], 'no eligible place');
    assert.equal(enabled('text', ready).length, 5);
    const sub = textSpecs.find(({ id }) => id === 'format.subscript')!;
    const sup = textSpecs.find(({ id }) => id === 'format.superscript')!;
    assert.equal(sup.available!(reading({}, 'text', ready)), 'No script here');
    assert.equal(sub.checked!(reading({}, 'text', ready)), 'mixed');
    assert.equal(sub.checked!(reading({}, 'object', ready)), undefined);
});
