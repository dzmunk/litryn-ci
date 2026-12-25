// The menu a right click on an object on the page opens (commands/menus.ts objectContextMenu):
// the canvas selects the object and asks for it ('object-menu'); its items come from the registry
// as the menu bar's do. Closed from the keys, it gives the object the keyboard again; a choice
// made with the mouse gives it back to the page (kit RETURN_KEYBOARD).
import { objectContextMenu } from '../../commands/menus';
import { make } from '../kit/dom';
import { contextMenu } from '../kit/menu';
import type { UiContext } from './context';
import { menuItems } from './menu_bar';
import { offered } from './offered_items';

export function mountObjectMenu(ui: UiContext, pane: HTMLElement) {
    // What the menu restores when it closes from the keys: the object it was opened on.
    let back = () => {};
    const anchor = make('span');
    anchor.tabIndex = -1;
    anchor.hidden = true;
    anchor.focus = () => back();
    pane.append(anchor);
    const menu = contextMenu(
        anchor,
        'Object',
        () => offered(menuItems(ui, objectContextMenu, ui.store.get())),
        { test: 'canvas.object-menu' },
    );
    return ui.events.on('object-menu', (asked) => {
        back = asked.back;
        menu.open(asked.x, asked.y);
    });
}
