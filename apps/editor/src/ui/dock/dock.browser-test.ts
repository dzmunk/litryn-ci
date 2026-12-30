import { createEvents } from '../../state/events';
import { initialState, type Outcome } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import { createDock } from './dock';

/** Equal as JSON: the harness compares with ===. */
const same = (actual: unknown, expected: unknown, message = 'equal') =>
    assert.equal(JSON.stringify(actual), JSON.stringify(expected), message);
const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const styles = [
    { id: 'body', base: null, for: null },
    {
        id: '#2',
        declaration: { start: 34, length: 22 },
        base: null,
        for: { command: 'heading', kind: '', level: 0 },
    },
    { id: 'house.quiet', base: null, for: null },
    {
        id: 'caption',
        base: 0,
        for: null,
        declaration: { start: 60, length: 20 },
        nameReferences: 0,
    },
];

type Ran = { id: string; arg: unknown };
function setup(answer: (ran: Ran) => Outcome = () => ({ kind: 'ok' })) {
    const { store, writers } = createStore(initialState());
    const ran: Ran[] = [];
    const events = createEvents();
    const ui = {
        store,
        events,
        commands: {
            spec: (id: string) =>
                id === 'style.new-from-preset' ? { label: 'New Style from Preset…' } : undefined,
            run: async (id: string, arg?: unknown) => {
                ran.push({ id, arg });
                await settle();
                return answer({ id, arg });
            },
        },
    } as unknown as UiContext;
    const read = (list: object[] = styles) => {
        writers.session.set({ document: '1', revision: '4' });
        writers.model.set({
            publishing: {
                key: { document: '1', revision: '4', publication: 'p' },
                graph: { styles: list } as never,
            },
        });
    };
    return { ui, ran, read, events };
}
const rows = (root: HTMLElement) => [
    ...root.querySelectorAll<HTMLElement>('[data-test="styles.row"]'),
];
/** An item of the open menu, which holds the keyboard. */
const item = (hook: string) =>
    (document.activeElement as HTMLElement)
        .closest('[role=menu]')!
        .querySelector<HTMLButtonElement>(`[data-test="${hook}"]`)!;
function openMenu(row: HTMLElement) {
    const box = row.getBoundingClientRect();
    row.dispatchEvent(
        new MouseEvent('contextmenu', {
            bubbles: true,
            cancelable: true,
            clientX: box.left + 4,
            clientY: box.top + 4,
        }),
    );
}

test('the Styles tab lists No style, the document’s styles, then each library’s', async (root) => {
    const { ui, read } = setup();
    const dock = createDock(ui);
    root.append(dock.root);
    assert.equal(rows(dock.root).length, 0, 'nothing read yet');
    read();
    await settle();
    same(
        rows(dock.root).map((r) => r.dataset.testKey),
        ['', 'body', '#2', 'caption', 'house.quiet'],
    );
    const labels = rows(dock.root).map((r) => r.querySelector('.kit-list__label')!.textContent);
    same(labels, ['No style', 'body', 'for \\heading', 'caption', 'house.quiet']);
    assert.ok(/based on body/.test(rows(dock.root)[3]!.textContent!), 'its base');
    assert.ok(/0 name references/.test(rows(dock.root)[3]!.textContent!), 'known reference count');
    assert.ok(/house library, read-only/.test(rows(dock.root)[4]!.textContent!), 'read-only');
    const count = dock.root.querySelector('[data-test="dock.styles"] .kit-tabs__count')!;
    assert.equal(count.textContent, '4', 'the count');
    dock.destroy();
});

test('the first style can be made from the Styles tab without a row', async (root) => {
    const { ui, read, ran } = setup();
    const dock = createDock(ui);
    root.append(dock.root);
    read([]);
    await settle();
    assert.equal(rows(dock.root).length, 0, 'no declarations');
    const create = dock.root.querySelector<HTMLButtonElement>('[data-test="styles.create"]');
    assert.ok(create && create.getBoundingClientRect().width > 0, 'visible without styles');
    assert.equal(create!.textContent, 'New Style from Preset…', 'the preset command');
    create!.click();
    await settle();
    same(ran, [{ id: 'style.new-from-preset' }]);
    read();
    await settle();
    openMenu(rows(dock.root)[1]!);
    item('styles.new').click();
    await settle();
    same(ran, [{ id: 'style.new-from-preset' }, { id: 'style.new-from-preset' }]);
    dock.destroy();
});

test('Enter gives the caret’s paragraph the chosen style', async (root) => {
    const { ui, read, ran } = setup();
    const dock = createDock(ui);
    root.append(dock.root);
    read();
    await settle();
    const list = dock.root.querySelector<HTMLElement>('[data-test="styles.dock"]')!;
    rows(dock.root)[1]!.click();
    list.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
    await settle();
    same(ran, [{ id: 'paragraph.set-style', arg: { style: 'body', document: '1' } }]);
    // A style with no name of its own is not given.
    rows(dock.root)[2]!.click();
    list.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
    await settle();
    assert.equal(ran.length, 1, 'nothing ran');
    dock.destroy();
});

test('the row menu applies its style where asked and shows a refusal', async (root) => {
    const { ui, read, ran } = setup(({ id }) =>
        id === 'text.set-style'
            ? { kind: 'refused', reason: 'Select text first.' }
            : { kind: 'ok' },
    );
    const dock = createDock(ui);
    root.append(dock.root);
    read();
    await settle();
    openMenu(rows(dock.root)[3]!);
    for (const hook of [
        'style.apply-paragraph',
        'style.apply-selection',
        'style.apply-story',
        'style.apply-element',
        'styles.edit-style',
    ])
        assert.ok(!item(hook).disabled, hook);
    item('style.apply-story').click();
    await settle();
    same(ran.at(-1), {
        id: 'story.set-style',
        arg: { style: 'caption', document: '1' },
    });
    openMenu(rows(dock.root)[3]!);
    item('style.apply-selection').click();
    await settle();
    await settle();
    const error = dock.root.querySelector('[data-test="styles.action-error"]')!;
    assert.equal(error.textContent, 'Select text first.', 'the refusal');
    openMenu(rows(dock.root)[3]!);
    item('styles.edit-style').click();
    await settle();
    same(ran.at(-1), { id: 'style.edit', arg: 'caption' });
    assert.equal(error.textContent, '', 'a new command clears the refusal');
    dock.destroy();
});

test('No style takes a story’s or an element’s style away; a for: style is only edited', async (root) => {
    const { ui, read, ran } = setup();
    const dock = createDock(ui);
    root.append(dock.root);
    read();
    await settle();
    openMenu(rows(dock.root)[0]!);
    assert.ok(item('style.apply-paragraph').disabled, 'a paragraph keeps its style');
    assert.ok(item('style.apply-selection').disabled, 'selected text takes a style');
    assert.ok(item('styles.edit-style').disabled, 'No style has no options');
    item('style.apply-element').click();
    await settle();
    same(ran.at(-1), { id: 'element.set-style', arg: { style: '', document: '1' } });
    openMenu(rows(dock.root)[2]!);
    for (const hook of ['style.apply-paragraph', 'style.apply-story', 'style.apply-element'])
        assert.ok(item(hook).disabled, hook);
    assert.ok(!item('styles.edit-style').disabled, 'edited by its key');
    item('styles.edit-style').click();
    await settle();
    same(ran.at(-1), { id: 'style.edit', arg: '#2' });
    dock.destroy();
});

test('Window › Styles shows a hidden Properties column and gives the list the keyboard', async (root) => {
    const { ui, read, events } = setup();
    const column = document.createElement('aside');
    column.hidden = true;
    root.append(column);
    const dock = createDock(ui);
    column.append(dock.root);
    read();
    await settle();
    const toggled: string[] = [];
    events.on('toggle-panel', (name) => {
        toggled.push(name);
        column.hidden = false;
    });
    events.emit('show-dock', 'styles');
    same(toggled, ['properties']);
    assert.equal(
        document.activeElement,
        dock.root.querySelector('[data-test="styles.dock"]'),
        'the list has the keyboard',
    );
    events.emit('show-dock', 'styles');
    same(toggled, ['properties'], 'a shown column stays');
    dock.destroy();
});

test('Show in Source needs a local declaration and carries the reading the menu opened on', async (root) => {
    const { ui, read, ran } = setup();
    const dock = createDock(ui);
    root.append(dock.root);
    read();
    await settle();
    for (const n of [0, 1, 4]) {
        openMenu(rows(dock.root)[n]!);
        assert.equal(item('styles.show-source').disabled, true, 'no declaration');
        assert.equal(item('styles.duplicate').disabled, true, 'no declaration');
        document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    }
    openMenu(rows(dock.root)[2]!);
    assert.equal(item('styles.show-source').disabled, false, 'local declaration');
    assert.equal(item('styles.delete').disabled, true, 'selector');
    item('styles.show-source').click();
    await settle();
    same(ran.at(-1), {
        id: 'style.show-source',
        arg: { style: '#2', key: { document: '1', revision: '4', publication: 'p' } },
    });
    openMenu(rows(dock.root)[3]!);
    assert.equal(item('styles.delete').disabled, false, 'unused');
    item('styles.delete').click();
    await settle();
    same(ran.at(-1), {
        id: 'style.delete',
        arg: { style: 'caption', key: { document: '1', revision: '4', publication: 'p' } },
    });
    dock.destroy();
});
