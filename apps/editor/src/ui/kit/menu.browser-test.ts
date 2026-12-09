import { assert, test } from '../../testing/browser_harness';
import { contextMenu, menuButton } from './menu';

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
            { label: 'Group', disabled: true, onSelect: () => chosen.push('group') },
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
