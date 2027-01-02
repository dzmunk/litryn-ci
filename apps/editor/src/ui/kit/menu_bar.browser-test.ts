import { assert, test } from '../../testing/browser_harness';
import { whyAt } from './barred';
import { menuBar } from './menu_bar';

const key = (target: Element, name: string) =>
    target.dispatchEvent(
        new KeyboardEvent('keydown', { key: name, bubbles: true, cancelable: true }),
    );

test('a menu bar opens a menu, moves between menus and follows the state it shows', (root) => {
    const chosen: string[] = [];
    let undoable = false;
    const bar = menuBar({
        label: 'Application',
        menus: [
            {
                label: 'File',
                items: () => [
                    { label: 'Open…', shortcut: 'Ctrl+O', onSelect: () => chosen.push('open') },
                ],
            },
            {
                label: 'Edit',
                items: () => [
                    {
                        label: 'Undo',
                        disabled: undoable ? '' : 'Nothing to undo',
                        onSelect: () => chosen.push('undo'),
                    },
                    'separator',
                    { label: 'Hidden', hidden: true, onSelect: () => chosen.push('hidden') },
                    { label: 'Grid', checked: undoable, onSelect: () => chosen.push('grid') },
                ],
            },
        ],
    });
    root.append(bar);
    assert.equal(bar.getAttribute('role'), 'menubar', 'a menu bar');
    const [file, edit] = [...bar.querySelectorAll<HTMLButtonElement>('.kit-menu-bar__trigger')];
    file!.click();
    assert.ok(bar.isOpen, 'open');
    assert.equal(file!.getAttribute('aria-expanded'), 'true', 'File expanded');
    assert.equal(document.activeElement?.textContent, 'Open…Ctrl+O', 'first item focused');
    key(document.activeElement!, 'ArrowRight');
    assert.equal(file!.getAttribute('aria-expanded'), 'false', 'Right leaves File');
    assert.equal(edit!.getAttribute('aria-expanded'), 'true', 'and opens Edit');
    const items = [...bar.querySelectorAll<HTMLButtonElement>('[role=menu]:not([hidden]) button')];
    assert.ok(items[0]!.disabled, 'Undo disabled');
    assert.equal(whyAt(items[0]!), 'Nothing to undo', 'its reason');
    assert.ok(items[1]!.hidden, 'a hidden item');
    assert.equal(document.activeElement, items[2], 'focus skips disabled and hidden items');
    undoable = true;
    bar.refresh();
    assert.ok(!items[0]!.disabled, 'refresh enables Undo in place');
    assert.equal(items[2]!.getAttribute('aria-checked'), 'true', 'and ticks Grid');
    assert.equal(document.activeElement, items[2], 'focus stays');
    key(document.activeElement!, 'Escape');
    assert.ok(!bar.isOpen, 'Escape closes');
    assert.equal(document.activeElement, edit, 'focus returns to its button');
    edit!.click();
    items[0]!.click();
    assert.equal(chosen.join(), 'undo', 'an item runs once');
    assert.ok(!bar.isOpen, 'choosing closes');
    edit!.click();
    document.body.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
    assert.ok(!bar.isOpen, 'a press outside closes');
});

test("Right enters an item's own menu before it moves between menus, Left leaves it", (root) => {
    let ticked = false;
    const bar = menuBar({
        label: 'Application',
        menus: [
            {
                label: 'Object',
                items: () => [
                    { label: 'Text wrap', items: [{ label: 'None', checked: ticked }] },
                    { label: 'Group' },
                ],
            },
            { label: 'View', items: () => [{ label: 'Grid' }] },
        ],
    });
    root.append(bar);
    const [object, view] = [...bar.querySelectorAll<HTMLButtonElement>('.kit-menu-bar__trigger')];
    const active = () => document.activeElement!;
    object!.click();
    const item = active();
    key(item, 'ArrowRight');
    assert.equal(active().textContent, 'None', "the item's own menu");
    assert.equal(object!.getAttribute('aria-expanded'), 'true', 'in the same menu');
    ticked = true;
    bar.refresh();
    assert.equal(active().getAttribute('aria-checked'), 'true', 'which follows the state too');
    key(active(), 'ArrowLeft');
    assert.equal(active(), item, 'Left goes back to its item');
    assert.equal(object!.getAttribute('aria-expanded'), 'true', 'still in the menu');
    key(item, 'ArrowDown');
    key(active(), 'ArrowRight');
    assert.equal(view!.getAttribute('aria-expanded'), 'true', 'Right elsewhere opens the next');
    key(active(), 'ArrowLeft');
    key(active(), 'ArrowRight');
    key(active(), 'Escape');
    assert.ok(bar.isOpen, "Escape closes the item's menu first");
    key(active(), 'Escape');
    assert.ok(!bar.isOpen, 'then the menu');
});

test('the pointer opens menus without taking focus from the text', (root) => {
    const text = document.createElement('textarea');
    const bar = menuBar({
        label: 'Application',
        menus: [
            { label: 'File', items: () => [{ label: 'New', onSelect: () => {} }] },
            { label: 'Edit', items: () => [{ label: 'Undo', onSelect: () => {} }] },
        ],
    });
    root.append(text, bar);
    text.focus();
    const [file, edit] = [...bar.querySelectorAll<HTMLButtonElement>('.kit-menu-bar__trigger')];
    const press = (target: Element) => {
        const down = new PointerEvent('pointerdown', { bubbles: true, cancelable: true });
        target.dispatchEvent(down);
        assert.ok(down.defaultPrevented, 'a press keeps focus where it is');
        target.dispatchEvent(new MouseEvent('click', { bubbles: true, detail: 1 }));
    };
    press(file!);
    assert.equal(file!.getAttribute('aria-expanded'), 'true', 'a click opens File');
    assert.equal(document.activeElement, text, 'the text keeps focus');
    edit!.dispatchEvent(new PointerEvent('pointerenter'));
    assert.equal(edit!.getAttribute('aria-expanded'), 'true', 'pointing opens Edit');
    press(edit!);
    assert.equal(edit!.getAttribute('aria-expanded'), 'true', 'pressing it keeps Edit open');
    press(bar.querySelector('[role=menu]:not([hidden]) button')!);
    assert.ok(!bar.isOpen, 'choosing closes');
    assert.equal(document.activeElement, text, 'and focus is still in the text');
    press(file!);
    text.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    assert.ok(!bar.isOpen, 'Escape in the text closes the menu');
});

test('a format only has a check mark while the text has a reading', (root) => {
    let checked: boolean | 'mixed' | undefined;
    const bar = menuBar({
        label: 'Application',
        menus: [{ label: 'Type', items: () => [{ label: 'Strong', checked }] }],
    });
    root.append(bar);
    bar.querySelector<HTMLButtonElement>('.kit-menu-bar__trigger')!.click();
    const item = bar.querySelector<HTMLButtonElement>('.kit-menu__item')!;
    assert.equal(item.getAttribute('role'), 'menuitem', 'no reading yet');
    checked = 'mixed';
    bar.refresh();
    assert.equal(item.getAttribute('role'), 'menuitemcheckbox', 'a mark of text');
    assert.equal(item.getAttribute('aria-checked'), 'mixed', 'mixed selection');
    checked = undefined;
    bar.refresh();
    assert.equal(item.getAttribute('role'), 'menuitem', 'a different subject');
    assert.ok(!item.hasAttribute('aria-checked'), 'no stale check mark');
    assert.equal(document.activeElement, item, 'the same item keeps focus');
});

test('a closed menu is left as it is, and brought up to date as it opens', (root) => {
    let disabled = '';
    const bar = menuBar({
        label: 'Application',
        menus: [{ label: 'Edit', items: () => [{ label: 'Undo', disabled }] }],
    });
    root.append(bar);
    const item = bar.querySelector<HTMLButtonElement>('.kit-menu__item')!;
    disabled = 'Nothing to undo';
    bar.refresh();
    assert.ok(!item.disabled, 'closed');
    bar.querySelector<HTMLButtonElement>('.kit-menu-bar__trigger')!.click();
    assert.ok(item.disabled, 'opened');
});
