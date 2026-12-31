// The menu a right click on text opens (EDITOR_APP "Text menu"): Cut, Copy and Paste, the formats,
// Link, the link's own commands and the table's where they can act, the document's paragraph styles
// and Show in Source, each from the registry. Shift with the right click keeps the browser's own menu.
import {
    linkContextMenu,
    type MenuCommand,
    tableContextMenu,
    textContextMenu,
} from '../../commands/menus';
import { make } from '../kit/dom';
import { type MenuItem, contextMenu } from '../kit/menu';
import { type UiContext, runCommand } from './context';
import { menuItems } from './menu_bar';
import { mountObjectMenu } from './object_menu';
import { offered } from './offered_items';
import { listsOf } from './text_fields_shown';

/** The right click's menus over the pages: an object's (ui/shell/object_menu.ts) and text's. */
export function mountPageMenus(ui: UiContext, pane: HTMLElement) {
    mountObjectMenu(ui, pane);
    mountTextMenu(ui, pane);
}

function mountTextMenu(ui: UiContext, pane: HTMLElement) {
    let back = () => {};
    const anchor = make('span');
    anchor.tabIndex = -1;
    anchor.hidden = true;
    anchor.focus = () => back();
    pane.append(anchor);
    const items = (): MenuItem[] => {
        const state = ui.store.get();
        const document = state.session.document ?? '';
        const styles: MenuItem[] = listsOf(state).styles.map((style) => ({
            label: `Paragraph Style: ${style}`,
            onSelect: () => runCommand(ui, 'paragraph.set-style', { style, document }),
        }));
        const listed = (commands: readonly MenuCommand[]) => menuItems(ui, commands, state);
        const parts = [
            [...listed(textContextMenu), ...offered(listed(linkContextMenu))],
            offered(listed(tableContextMenu)),
            styles,
            listed(['selection.show-in-source']),
        ];
        return offered(
            parts.flatMap((part) => ['separator' as const, ...part]),
            true,
        );
    };
    const menu = contextMenu(anchor, 'Text', items, { test: 'canvas.text-menu' });
    return ui.events.on('text-menu', (asked) => {
        back = asked.back;
        menu.open(asked.x, asked.y);
    });
}
