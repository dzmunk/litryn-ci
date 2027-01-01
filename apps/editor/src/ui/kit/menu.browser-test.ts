import { assert, test } from '../../testing/browser_harness';
import { RETURN_KEYBOARD } from './dom';
import { contextMenu, menuButton } from './menu';

const key = (name: string) =>
    document.activeElement!.dispatchEvent(
        new KeyboardEvent('keydown', { key: name, bubbles: true, cancelable: true }),
    );
const press = (target: Element) =>
    target.dispatchEvent(new MouseEvent('click', { bubbles: true, detail: 1 }));

test('a menu opens on its first item, skips disabled items and returns focus', (root) => {
    const chosen: string[] = [];
    const m = menuButton({
        label: 'Arrange',
        items: [
            {
                label: 'Bring to Front',
                shortcut: 'Ctrl+Shift+↑',
                onSelect: () => chosen.push('front'),
            },
            {
                label: 'Group',
                disabled: 'Choose two objects first.',
                onSelect: () => chosen.push('group'),
            },
            'separator',
            { label: 'Snap', checked: true, onSelect: () => chosen.push('snap') },
        ],
    });
    root.append(m);
    m.trigger.click();
    const menu = m.querySelector<HTMLElement>('[role=menu]')!;
    assert.equal(m.trigger.getAttribute('aria-expanded'), 'true', 'open');
    assert.equal(document.activeElement?.textContent, 'Bring to FrontCtrl+Shift+↑', 'first item');
    menu.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowDown', bubbles: true }));
    assert.equal(
        document.activeElement?.getAttribute('role'),
        'menuitemcheckbox',
        'skips disabled',
    );
    menu.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
    assert.equal(chosen.join(), 'snap', 'Enter chooses');
    assert.ok(menu.hidden, 'closed');
    assert.equal(document.activeElement, m.trigger, 'focus returns');
});

test('a context menu opened in a modal dialog stands in it, where it can be used', (root) => {
    const dialog = document.createElement('dialog');
    const target = document.createElement('button');
    dialog.append(target);
    root.append(dialog);
    dialog.showModal();
    const chosen: string[] = [];
    const menu = contextMenu(target, 'Value', () => [
        { label: 'Reset', onSelect: () => chosen.push('reset') },
    ]);
    const r = target.getBoundingClientRect();
    menu.open(r.left, r.bottom);
    const list = dialog.querySelector<HTMLElement>('[role=menu]');
    assert.ok(list, 'in the dialog');
    const item = list!.querySelector<HTMLElement>('button')!;
    const box = item.getBoundingClientRect();
    assert.ok(
        item.contains(document.elementFromPoint(box.x + box.width / 2, box.y + box.height / 2)),
        'reachable by the pointer',
    );
    item.click();
    assert.equal(chosen.join(), 'reset', 'chosen');
    dialog.close();
});

test("a right click menu's mouse choice gives the keyboard back before it runs", (root) => {
    const target = document.createElement('button');
    root.append(target);
    const heard: string[] = [];
    const back = () => heard.push('keyboard');
    document.addEventListener(RETURN_KEYBOARD, back);
    const menu = contextMenu(target, 'Value', () => [
        { label: 'Reset', onSelect: () => heard.push('reset') },
    ]);
    menu.open(0, 0);
    press(document.activeElement!);
    assert.equal(heard.join(), 'keyboard,reset', 'given back, then run');
    menu.open(0, 0);
    key('Enter');
    assert.equal(heard.slice(2).join(), 'reset', 'the keys give it to the target instead');
    assert.equal(document.activeElement, target, 'which has it');
    document.removeEventListener(RETURN_KEYBOARD, back);
});

/** A menu whose second item opens another beside it, one of whose choices says why not. */
function nested(root: HTMLElement, chosen: string[]) {
    const m = menuButton({
        label: 'Object',
        items: [
            { label: 'Delete', onSelect: () => chosen.push('delete') },
            {
                label: 'Text wrap',
                items: [
                    { label: 'None', checked: true, onSelect: () => chosen.push('none') },
                    {
                        label: 'Around its shape',
                        checked: false,
                        disabled: 'Its outline cannot be followed.',
                        says: true,
                    },
                    {
                        label: 'Above and below',
                        checked: false,
                        onSelect: () => chosen.push('jump'),
                    },
                ],
            },
            { label: 'Group', onSelect: () => chosen.push('group') },
        ],
    });
    root.append(m);
    const named = (label: string) =>
        [...m.querySelectorAll<HTMLButtonElement>('.kit-menu__item')].find(
            (b) => b.querySelector('.kit-menu__label')!.textContent === label,
        )!;
    const [menu, beside] = [...m.querySelectorAll<HTMLElement>('[role=menu]')];
    return { m, menu: menu!, beside: beside!, named };
}

test('Right opens a menu beside its item, Left and Escape close it alone', (root) => {
    const chosen: string[] = [];
    const { m, menu, beside, named } = nested(root, chosen);
    m.trigger.click();
    key('ArrowDown');
    const item = named('Text wrap');
    assert.equal(document.activeElement, item, 'on the item that opens one');
    assert.equal(item.getAttribute('aria-haspopup'), 'menu', 'announced');
    key('ArrowRight');
    assert.ok(!beside.hidden, 'open');
    assert.equal(item.getAttribute('aria-expanded'), 'true', 'expanded');
    assert.equal(document.activeElement, named('None'), 'on its first item');
    const at = item.getBoundingClientRect();
    const box = beside.getBoundingClientRect();
    assert.ok(box.left >= at.right - 1 || box.right <= at.left + 1, 'beside it, not over it');
    key('ArrowDown');
    assert.equal(document.activeElement, named('Above and below'), 'past what cannot be chosen');
    key('ArrowLeft');
    assert.ok(beside.hidden && !menu.hidden, 'Left closes it alone');
    assert.equal(document.activeElement, item, 'back on its item');
    key('Enter');
    assert.equal(document.activeElement, named('None'), 'Enter opens it too');
    key('Escape');
    assert.ok(beside.hidden && !menu.hidden, 'as does Escape');
    key('ArrowRight');
    key('End');
    key('Enter');
    assert.equal(chosen.join(), 'jump', 'its choice runs once');
    assert.ok(menu.hidden && beside.hidden, 'and closes both');
    assert.equal(document.activeElement, m.trigger, 'focus returns');
    m.trigger.click();
    assert.ok(beside.hidden, 'closed when its menu opens again');
});

test('the pointer opens a menu beside its item, crossing others on the way into it', async (root) => {
    const chosen: string[] = [];
    const { m, menu, beside, named } = nested(root, chosen);
    m.trigger.click();
    const point = (target: Element) => target.dispatchEvent(new PointerEvent('pointerenter'));
    const wait = (ms: number) => new Promise((done) => setTimeout(done, ms));
    point(named('Text wrap'));
    assert.ok(!beside.hidden, 'open as the pointer reaches it');
    point(named('Group'));
    point(beside);
    await wait(400);
    assert.ok(!beside.hidden, 'crossing another item into it keeps it');
    point(named('Group'));
    await wait(400);
    assert.ok(beside.hidden && !menu.hidden, 'resting on another closes it alone');
    press(named('Text wrap'));
    assert.ok(!beside.hidden, 'a press opens it');
    press(named('Above and below'));
    assert.equal(chosen.join(), 'jump', 'chosen');
    assert.ok(menu.hidden && beside.hidden, 'both closed');
});

test('an item that says why it cannot be chosen says it under its label, undimmed', (root) => {
    const { m, named } = nested(root, []);
    m.trigger.click();
    key('ArrowDown');
    key('ArrowRight');
    const item = named('Around its shape');
    const note = item.querySelector<HTMLElement>('.kit-menu__note')!;
    assert.equal(note.textContent, 'Its outline cannot be followed.', 'the reason');
    assert.ok(item.hasAttribute('data-says'), 'said once: no tooltip says it again');
    const label = item.querySelector('.kit-menu__label')!.getBoundingClientRect();
    assert.ok(note.getBoundingClientRect().top >= label.bottom - 1, 'under the label');
    assert.equal(getComputedStyle(item).opacity, '1', 'readable');
});
