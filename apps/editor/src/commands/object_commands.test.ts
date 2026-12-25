import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createEvents } from '../state/events';
import { initialState, type EditorState } from '../state/slices';
import { menuBar } from './menus';
import { objectSpecs, pageMenuSpecs } from './object_commands';
import type { CommandContext } from './registry';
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

test('a verb goes to its owner, and what the owner says is the outcome and the notice', async () => {
    const events = createEvents();
    const notices: string[] = [];
    const context = {
        events,
        notify: (text: string) => notices.push(text),
    } as never as CommandContext;
    assert.deepEqual(await spec('page-menu.add').run!(context), {
        kind: 'refused',
        reason: 'Open a document first.',
    });
    const heard: string[] = [];
    events.on('page-action', ({ action, done }) => {
        heard.push(action);
        done(action === 'earlier' ? 'Page has no neighbor there.' : '');
    });
    assert.deepEqual(await spec('page-menu.later').run!(context), { kind: 'ok' });
    const refused = (await spec('page-menu.earlier').run!(context)) as { reason: string };
    assert.equal(refused.reason, 'Page has no neighbor there.');
    assert.deepEqual(heard, ['later', 'earlier']);
    assert.deepEqual(notices, ['Open a document first.', 'Page has no neighbor there.']);
});
