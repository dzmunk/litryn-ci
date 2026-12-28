// The gallery's overlays: a modal dialog, a menu button, a context menu and a tooltip.
import * as kit from '../kit';
import { type Say, group } from './frame';

export function dialogGroup(say: Say) {
    // A modal dialog.
    const dialogName = kit.textField({ label: 'Name', value: 'Untitled', test: 'kit.dialog-name' });
    const d = kit.dialog({
        title: 'Rename',
        test: 'kit.dialog',
        closeTest: 'kit.dialog-close',
        body: [dialogName.element],
        actions: [
            kit.button({ label: 'Cancel', test: 'kit.dialog-cancel', onClick: () => d.close() }),
            kit.button({
                label: 'Rename',
                variant: 'primary',
                test: 'kit.dialog-ok',
                onClick: () => {
                    say(`dialog: ${dialogName.control.value}`);
                    d.close();
                },
            }),
        ],
        onClose: () => say(`dialog closed`),
    });
    return group(
        'Dialog',
        kit.button({ label: 'Rename…', test: 'kit.dialog-open', onClick: () => d.open() }),
    );
}

function contextTarget(say: Say) {
    const target = document.createElement('div');
    target.className = 'gallery__target';
    target.tabIndex = 0;
    target.textContent = 'Frame 3';
    target.dataset.test = 'kit.context-target';
    target.setAttribute('aria-label', 'Frame 3');
    kit.contextMenu(
        target,
        'Frame',
        () => [
            {
                label: 'Duplicate',
                test: 'kit.context-duplicate',
                onSelect: () => say('context: duplicate'),
            },
            { label: 'Delete', test: 'kit.context-delete', onSelect: () => say('context: delete') },
        ],
        { test: 'kit.context-menu' },
    );
    return target;
}

export function menusGroup(say: Say) {
    // Menus.
    let snap = true;
    const menu = kit.menuButton({
        label: 'Arrange',
        test: 'kit.menu',
        items: [
            {
                label: 'Bring to front',
                shortcut: 'Ctrl+Shift+↑',
                test: 'kit.menu-front',
                onSelect: () => say('menu: front'),
            },
            {
                label: 'Send to back',
                shortcut: 'Ctrl+Shift+↓',
                test: 'kit.menu-back',
                onSelect: () => say('menu: back'),
            },
            {
                label: 'Group',
                disabled: 'Choose two objects first.',
                test: 'kit.menu-group',
                onSelect: () => say('menu: group'),
            },
            'separator',
            {
                label: 'Snap to guides',
                checked: snap,
                test: 'kit.menu-snap',
                onSelect: () => {
                    snap = !snap;
                    say(`menu: snap ${snap}`);
                },
            },
        ],
    });
    const target = contextTarget(say);
    const hinted = kit.button({
        label: 'Fit',
        title: 'Fit the frame to its text',
        test: 'kit.tooltip-target',
        onClick: () => say('button: Fit'),
    });
    return group('Menus and tooltips', menu, target, hinted);
}
