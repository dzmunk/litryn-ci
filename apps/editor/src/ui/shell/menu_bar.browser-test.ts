import { createRegistry, type CommandContext } from '../../commands/registry';
import { commandSpecs } from '../../commands/specs';
import { createEvents } from '../../state/events';
import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from './context';
import { createMenuBar } from './menu_bar';

/** The shell's menu bar over the real command registry, with nothing behind its commands. */
function setup() {
    const { store, writers } = createStore(initialState());
    const events = createEvents();
    const commands = createRegistry(commandSpecs, {} as CommandContext, store, writers.feedback);
    const ui: UiContext = { store, events, commands };
    return { ui, writers };
}
const trigger = (root: HTMLElement, hook: string) =>
    root.querySelector<HTMLButtonElement>(`[data-test="${hook}"]`)!;
const item = (hook: string) =>
    document.body.querySelector<HTMLButtonElement>(`[role="menuitem"][data-test="${hook}"]`);

test('an insert that cannot apply is disabled before it runs, saying why in plain words', (root) => {
    const { ui, writers } = setup();
    const bar = createMenuBar(ui);
    root.append(bar.root);
    const open = () => {
        if (bar.menus.isOpen) trigger(bar.root, 'menu.insert').click();
        trigger(bar.root, 'menu.insert').click();
    };
    open();
    assert.ok(item('menu.table')?.disabled, 'Table… is disabled with no document');
    assert.equal(item('menu.table')!.title, 'Open a document first', 'and says what to do');
    // A document, with an object selected: no caret in text.
    writers.session.set({ ...ui.store.get().session, document: '1', revision: '2' });
    writers.selection.set({
        ...ui.store.get().selection,
        subject: { kind: 'object', key: 'r', what: 'Rectangle', page: 1, publication: 'p' },
    });
    open();
    assert.equal(
        item('menu.table')!.title,
        'Put the caret in text to insert a table',
        'Table… names the caret it needs',
    );
    assert.equal(
        item('insert.heading-1')!.title,
        'Put the caret in text to insert a heading',
        'a heading likewise',
    );
    assert.equal(item('insert.code')!.title, 'Put the caret in text to mark code', 'Code likewise');
    // No internal term, and no need for Source.
    for (const word of ['native', 'pending', 'capability', 'Source'])
        for (const hook of ['menu.table', 'insert.code'])
            assert.ok(!item(hook)!.title.includes(word), `${hook} says no "${word}"`);
    // The caret on the page: every insert is enabled; nothing pending refuses it.
    writers.selection.set({ ...ui.store.get().selection, subject: { kind: 'text', page: true } });
    writers.session.set({ ...ui.store.get().session, pending: 3, busy: true });
    open();
    for (const hook of ['menu.table', 'insert.heading-1', 'insert.list', 'menu.footnote'])
        assert.ok(!item(hook)!.disabled, `${hook} is enabled while typed input lands`);
    bar.destroy();
});
