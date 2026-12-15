// The menu bar: the brand, the menus from the registry, the document's name, and
// the view switches: source pane, workspace and theme. Menus follow the state their commands show,
// so an open Edit menu enables Undo as soon as the session can take it.
import './menu_bar.css';
import { menuBar as menuLayout } from '../../commands/menus';
import type { EditorState, ThemeChoice, WorkspaceName } from '../../state/slices';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { prependIcon } from '../kit/icons';
import type { MenuItem } from '../kit/menu';
import { menuBar, type KitMenuBar } from '../kit/menu_bar';
import { segmented } from '../kit/segmented';
import { type UiContext, runCommand } from './context';

interface MenuBarComponent {
    readonly root: HTMLElement;
    /** The document name, renamed in place (the file service owns its value). */
    readonly name: HTMLInputElement;
    readonly menus: KitMenuBar;
    destroy(): void;
}

function menuItems(ui: UiContext, ids: readonly string[], state: EditorState): MenuItem[] {
    return ids.map((id) => {
        if (id === '-') return 'separator';
        const shown = ui.commands.present(id, state);
        const spec = ui.commands.spec(id);
        return {
            label: shown.label,
            shortcut: shown.shortcut,
            disabled: !!shown.disabled,
            reason: shown.disabled,
            hidden: shown.hidden,
            ...(shown.checked === undefined ? {} : { checked: shown.checked }),
            test: spec?.menuTest,
            command: id,
            onSelect: () => runCommand(ui, id),
        };
    });
}

function nameField() {
    const input = make('input', 'menu-bar__name');
    input.dataset.test = 'file.name';
    input.setAttribute('aria-label', 'Document filename');
    input.spellcheck = false;
    input.autocomplete = 'off';
    input.value = 'Untitled.litryn';
    return input;
}

function workspaceSwitch(ui: UiContext) {
    return segmented({
        label: 'Workspace',
        choices: [
            { value: 'write', label: 'Write', test: 'view.workspace-write' },
            { value: 'design', label: 'Design', test: 'view.workspace-design' },
            { value: 'review', label: 'Review', test: 'view.workspace-review' },
        ],
        value: ui.store.get().workspace.workspace,
        onChange: (value) => runCommand(ui, `view.workspace-${value as WorkspaceName}`),
    });
}

// The source pane beside the page: pressed while it is open.
function sourceToggle(ui: UiContext) {
    const toggle = button({
        label: 'Source Pane',
        icon: 'code-xml',
        iconOnly: true,
        variant: 'quiet',
        test: 'view.source-pane',
        title: ui.commands.title('view.source-pane'),
        onClick: () => runCommand(ui, 'view.source-pane'),
    });
    toggle.setAttribute('aria-pressed', 'false');
    return toggle;
}

const THEME_ICONS: Record<ThemeChoice, string> = {
    system: 'monitor',
    light: 'sun',
    dark: 'moon',
};

export function createMenuBar(ui: UiContext): MenuBarComponent {
    const root = make('div', 'menu-bar');
    root.setAttribute('role', 'banner');
    const brand = make('a', 'menu-bar__brand', 'Litryn');
    brand.dataset.test = 'app.home';
    brand.href = './';
    brand.setAttribute('aria-label', 'Litryn Editor');
    const menus = menuBar({
        label: 'Application',
        menus: menuLayout.map((menu) => ({
            label: menu.label,
            test: menu.test,
            items: () => menuItems(ui, menu.items, ui.store.get()),
        })),
    });
    const name = nameField();
    const views = make('div', 'menu-bar__views');
    const work = workspaceSwitch(ui);
    const source = sourceToggle(ui);
    const theme = button({
        label: 'Theme',
        icon: THEME_ICONS[ui.store.get().workspace.theme],
        iconOnly: true,
        variant: 'quiet',
        test: 'view.theme',
        onClick: () => runCommand(ui, 'view.theme'),
    });
    views.append(source, work, theme);
    root.append(brand, menus, name, views);
    const unwatch = [
        // The facts the commands' states read: not the publication, which changes most often.
        ui.store.watch(
            (s) => [s.session, s.selection, s.workspace] as const,
            () => menus.refresh(),
            (a, b) => a.every((part, k) => part === b[k]),
        ),
        ui.store.watch(
            (s) => s.workspace.workspace,
            (value) => (work.value = value),
        ),
        ui.store.watch(
            (s) => s.workspace.sourcePane,
            (open) => source.setAttribute('aria-pressed', String(open)),
        ),
        ui.store.watch(
            (s) => s.workspace.theme,
            (value) => {
                theme.querySelector('svg')?.remove();
                prependIcon(theme, THEME_ICONS[value]);
                theme.dataset.tooltip = `Theme: ${value[0]!.toUpperCase()}${value.slice(1)}`;
            },
        ),
    ];
    return { root, name, menus, destroy: () => unwatch.forEach((stop) => stop()) };
}
