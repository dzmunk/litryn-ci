import { createRegistry, type CommandContext } from '../../commands/registry';
import { commandSpecs } from '../../commands/specs';
import { createEvents } from '../../state/events';
import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { whyAt } from '../kit/barred';
import type { UiContext } from './context';
import { createMenuBar } from './menu_bar';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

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
const item = (hook: string, role = 'menuitem') =>
    document.body.querySelector<HTMLButtonElement>(`[role="${role}"][data-test="${hook}"]`);
const why = (hook: string) => whyAt(item(hook)!);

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
    assert.equal(why('menu.table'), 'Open a document first', 'and says what to do');
    // A document, with an object selected: no caret in text.
    writers.session.set({ ...ui.store.get().session, document: '1', revision: '2' });
    writers.selection.set({
        ...ui.store.get().selection,
        subject: { kind: 'object', key: 'r', what: 'Rectangle', page: 1, publication: 'p' },
    });
    open();
    assert.equal(
        why('menu.table'),
        'Put the caret in text to insert a table',
        'Table… names the caret it needs',
    );
    assert.equal(
        why('insert.heading-1'),
        'Put the caret in text to insert a heading',
        'a heading likewise',
    );
    assert.equal(why('insert.code'), 'Put the caret in text to mark code', 'Code likewise');
    // No internal term, and no need for Source.
    for (const word of ['native', 'pending', 'capability', 'Source'])
        for (const hook of ['menu.table', 'insert.code'])
            assert.ok(!why(hook).includes(word), `${hook} says no "${word}"`);
    // The caret on the page: every insert is enabled; nothing pending refuses it.
    writers.selection.set({ ...ui.store.get().selection, subject: { kind: 'text', page: true } });
    writers.session.set({ ...ui.store.get().session, pending: 3, busy: true });
    open();
    for (const hook of ['menu.table', 'insert.heading-1', 'menu.footnote'])
        assert.ok(!item(hook)!.disabled, `${hook} is enabled while typed input lands`);
    const list = item('insert.list', 'menuitemcheckbox')!;
    assert.ok(!list.disabled, 'List is enabled while typed input lands');
    assert.equal(list.getAttribute('aria-checked'), 'false', 'no list read');
    bar.destroy();
});

test("an open Object menu's Text wrap follows the object chosen as it is read", async (root) => {
    const { ui, writers } = setup();
    const bar = createMenuBar(ui);
    root.append(bar.root);
    const key = { document: '1', revision: '2', publication: 'p' };
    writers.session.set({ ...ui.store.get().session, document: '1', revision: '2' });
    writers.publication.set({ id: 'p' });
    writers.selection.set({
        ...ui.store.get().selection,
        subject: { kind: 'object', key: '#0', what: 'Rectangle', page: 1, publication: 'p' },
    });
    await settle();
    trigger(bar.root, 'menu.object').click();
    const wrap = item('object-menu.wrap')!;
    assert.ok(wrap.disabled, 'not read yet');
    const values = { wrap: 'jump', wrapSide: 'both', wrapGap: '', wrapOutline: false };
    const graph = {
        outcome: 0,
        pages: [],
        frames: [],
        images: [],
        graphics: [{ id: '', node: 0 }],
        owners: [{ kind: 'page', id: 'one' }],
        nodes: [{ kind: 'graphic', owner: 0, values, effects: { matrix: null } }],
    };
    writers.model.set({ publishing: { key, graph: graph as never } });
    await settle();
    assert.ok(!wrap.disabled, 'read, it can be chosen from');
    wrap.click();
    const choice = (name: string) =>
        document.body.querySelector<HTMLElement>(`[data-test="object-menu.wrap-${name}"]`)!;
    assert.equal(choice('jump').getAttribute('aria-checked'), 'true', 'the wrap in force ticked');
    const note = choice('outline').querySelector('.kit-menu__note');
    assert.ok(note?.textContent!.includes('only its box'), 'and what cannot be, saying why');
    bar.destroy();
});
