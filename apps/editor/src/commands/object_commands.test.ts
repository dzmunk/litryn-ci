import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import { initialState, type EditorState } from '../state/slices';
import { menuBar } from './menus';
import { objectSpecs, pageMenuSpecs } from './object_commands';
import { commandSpecs } from './specs';

const spec = (id: string) => [...objectSpecs, ...pageMenuSpecs].find((s) => s.id === id)!;
const withSelection = (selection: Partial<EditorState['selection']>): EditorState => {
    const state = initialState();
    return { ...state, selection: { ...state.selection, ...selection } };
};

test('the Object and Page menus list only registered commands', () => {
    const ids = new Set(commandSpecs.map((s) => s.id));
    for (const label of ['Object', 'Page'])
        for (const item of menuBar.find((m) => m.label === label)!.items)
            for (const id of typeof item === 'string' ? [item] : [item.id, ...item.items])
                assert.equal(id === '-' || ids.has(id), true, `${label} › ${id}`);
});

test('an object verb needs an object; a page verb a page', () => {
    const nothing = initialState();
    const object = withSelection({
        subject: { kind: 'object', key: 'a', what: 'Rectangle', page: 0, publication: 'p' },
        page: 'p1',
    });
    assert.match(String(spec('object-menu.front').enabled!(nothing)), /Select an object/);
    assert.equal(spec('object-menu.front').enabled!(object), true);
    assert.match(String(spec('page-menu.later').enabled!(nothing)), /pages/);
    assert.equal(spec('page-menu.later').enabled!(object), true);
    assert.match(String(spec('page-menu.delete').enabled!(nothing)), /pages/);
    assert.equal(spec('page-menu.delete').enabled!(object), true);
});

test('Page names the page to delete and the page or text flow to set or move', () => {
    const graph = {
        pages: [
            { id: 'cover', flow: null, written: null },
            { id: '@guide/1', flow: 0, written: null },
            { id: 'plate', flow: null, written: 0 },
            { id: '@@paginate2/1', flow: 1, written: null },
            { id: '@page3', flow: null, written: null, opening: 'blank' },
        ],
        flows: [{ id: 'guide' }, { id: '@paginate2' }],
    } as unknown as PublishingState;
    const at = (page: string) => {
        const state = withSelection({ page });
        state.model.publishing = { graph, key: { document: '1', revision: '1', publication: '1' } };
        return state;
    };
    const earlier = spec('page-menu.earlier').title!;
    const settings = spec('page-menu.settings').title!;
    const remove = spec('page-menu.delete');
    assert.equal(earlier(at('cover')), 'Move Page Earlier · 1');
    assert.equal(settings(at('cover')), 'Page Settings · 1');
    assert.equal(earlier(at('@guide/1')), 'Move Text Flow Earlier · guide');
    assert.equal(earlier(at('plate')), 'Move Text Flow Earlier · guide');
    assert.equal(settings(at('@@paginate2/1')), 'Text Flow Settings · 2');
    assert.equal(remove.title!(at('plate')), 'Delete Page · 3');
    assert.equal(remove.enabled!(at('plate')), true);
    assert.match(String(remove.enabled!(at('@guide/1'))), /flow/);
    assert.match(String(remove.enabled!(at('@page3'))), /blank/);
});
