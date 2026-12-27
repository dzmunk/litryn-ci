import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { EditorState, ParagraphReading } from '../state/slices';
import { textSpecs } from './text_specs';

/** The state with the text whose reading is `read` selected. */
function reading(read: object | null, kind = 'text') {
    const paragraph = read && {
        state: {},
        target: ['4', '7', '7'],
        link: null,
        table: null,
        ...read,
    };
    return {
        selection: { subject: { kind } },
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
    const link = { target: 'intro' };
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

test('a place in Source that shows no text leaves the look to the command', () => {
    const all = [...LINKS, ...TABLES, 'table.merge-cells'];
    assert.deepEqual(offered({ state: null, target: ['source', '3', '3'] }), all);
    assert.deepEqual(offered({ state: null }), [], 'text the document makes on the page');
});
